// Local inference with llama.cpp and libmtmd.
#include "surya/engine.hpp"

#ifdef SURYA_LOCAL_BACKEND
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <mutex>
#include <random>
#include <thread>

#include <llama.h>
#include <mtmd-helper.h>
#include <mtmd.h>

#if defined(__APPLE__)
#include <sys/sysctl.h>
#elif defined(_WIN32) && defined(_M_X64)
#include <intrin.h>
#endif

#include "embedded.hpp"
#include "surya/parser.hpp"

namespace surya {
namespace {

struct Log {
    std::mutex mutex;
    std::string last_error;
    bool verbose = false;
};
Log& log_state() {
    static Log log;
    return log;
}

void on_log(ggml_log_level level, const char* text, void*) noexcept {
    try {
        auto& log = log_state();
        const std::lock_guard<std::mutex> lock(log.mutex);
        if (level == GGML_LOG_LEVEL_ERROR && text && *text) {
            log.last_error = text;
            while (!log.last_error.empty() && log.last_error.back() == '\n') log.last_error.pop_back();
        }
        if (log.verbose && text) std::fputs(text, stderr);
    } catch (...) {
    }
}

std::string last_error() {
    auto& log = log_state();
    const std::lock_guard<std::mutex> lock(log.mutex);
    return log.last_error;
}

void initialize() {
    static std::once_flag once;
    std::call_once(once, [] {
        llama_log_set(on_log, nullptr);
        mtmd_log_set(on_log, nullptr);
        mtmd_helper_log_set(on_log, nullptr);
        llama_backend_init();
    });
}

int default_threads() {
#if defined(__APPLE__)
    int cores = 0;
    std::size_t size = sizeof(cores);
    if (sysctlbyname("hw.perflevel0.physicalcpu", &cores, &size, nullptr, 0) == 0 && cores > 0) return cores;
    if (sysctlbyname("hw.physicalcpu", &cores, &size, nullptr, 0) == 0 && cores > 0) return cores;
#endif
    return std::max(1, static_cast<int>(std::thread::hardware_concurrency()) / 2);
}

void require_cpu() {
#if defined(_WIN32) && defined(_M_X64)
    int info[4];
    __cpuid(info, 1);
    const bool fma = (info[2] & (1 << 12)) != 0, osxsave = (info[2] & (1 << 27)) != 0, avx = (info[2] & (1 << 28)) != 0;
    __cpuidex(info, 7, 0);
    const bool avx2 = (info[1] & (1 << 5)) != 0;
    if (!(fma && osxsave && avx && avx2 && (_xgetbv(0) & 6) == 6))
        throw Error("backend_unavailable", "Local inference needs a processor with AVX2", {{"reason", "cpu_features"}});
#elif defined(__APPLE__) && defined(__x86_64__)
    int value = 0;
    std::size_t size = sizeof(value);
    if (sysctlbyname("hw.optional.avx2_0", &value, &size, nullptr, 0) != 0 || !value)
        throw Error("backend_unavailable", "Local inference needs a processor with AVX2", {{"reason", "cpu_features"}});
#endif
}

struct ModelDeleter { void operator()(llama_model* p) const { llama_model_free(p); } };
struct SamplerDeleter { void operator()(llama_sampler* p) const { llama_sampler_free(p); } };
struct ContextDeleter { void operator()(llama_context* p) const { llama_free(p); } };

bool abort_now(void* data) { return static_cast<const CancelToken*>(data)->should_stop(); }
bool load_progress(float, void* data) { return !static_cast<const CancelToken*>(data)->should_stop(); }

class LlamaBackend : public InferenceBackend {
public:
    LlamaBackend(const LocalModel& local, const BackendConfig& config, const CancelToken& cancel) : id_(local.id) {
        require_cpu();
        log_state().verbose = config.verbose;
        initialize();
        auto model_params = llama_model_default_params();
        model_params.n_gpu_layers = config.gpu_layers < 0 ? 999 : config.gpu_layers;
        model_params.progress_callback = load_progress;
        model_params.progress_callback_user_data = const_cast<CancelToken*>(&cancel);
        model_.reset(llama_model_load_from_file(local.model_path.c_str(), model_params));
        cancel.check();
        if (!model_) throw Error("model_mismatch", "The model cannot be loaded", {{"file", local.model_path}, {"reason", last_error()}});
        const int threads = config.threads > 0 ? config.threads : default_threads();
        auto params = llama_context_default_params();
        params.n_ctx = static_cast<std::uint32_t>(config.ctx_size > 0 ? config.ctx_size : local.ctx_size);
        params.n_batch = 2048;
        params.n_ubatch = 512;
        params.n_seq_max = 1;
        params.n_threads = threads;
        params.n_threads_batch = threads;
        params.no_perf = true;
        context_.reset(llama_init_from_model(model_.get(), params));
        if (!context_)
            throw Error("backend_unavailable", "The inference context cannot be created",
                        {{"ctx_size", params.n_ctx}, {"reason", last_error()}});
        auto vision = mtmd_context_params_default();
        vision.use_gpu = config.gpu_layers != 0;
        vision.print_timings = false;
        vision.n_threads = threads;
        vision.warmup = false;
        vision_.reset(mtmd_init_from_file(local.mmproj_path.c_str(), model_.get(), vision));
        if (!vision_ || !mtmd_support_vision(vision_.get()))
            throw Error("model_mismatch", "The vision projector does not match the model", {{"file", local.mmproj_path}, {"reason", last_error()}});
        cancel.check();
        threads_ = threads;
        offload_ = config.gpu_layers;
    }

    std::string model_name() const override { return id_; }

    json info() const override {
        char description[256] = "";
        llama_model_desc(model_.get(), description, sizeof(description));
        return {{"backend", "local"}, {"model", id_}, {"architecture", description}, {"ctx_size", llama_n_ctx(context_.get())},
                {"threads", threads_}, {"gpu_layers", offload_}, {"devices", local_backend_devices()}};
    }

    Result generate(const Image& image, Task task, const GenerationOptions& options, const CancelToken& cancel) override {
        cancel.check();
        auto* context = context_.get();
        const auto* vocab = llama_model_get_vocab(model_.get());
        llama_memory_clear(llama_get_memory(context), true);
        struct AbortScope {
            llama_context* context;
            ~AbortScope() { llama_set_abort_callback(context, nullptr, nullptr); }
        } scope{context};
        llama_set_abort_callback(context, abort_now, const_cast<CancelToken*>(&cancel));

        const std::string prompt = std::string("<|im_start|>user\n") + mtmd_default_marker() + task_prompt(task) +
                                   "<|im_end|>\n<|im_start|>assistant\n";
        mtmd::bitmap bitmap(static_cast<std::uint32_t>(image.width), static_cast<std::uint32_t>(image.height), image.rgb.data());
        const mtmd_bitmap* bitmaps[] = {bitmap.ptr.get()};
        mtmd::input_chunks chunks(mtmd_input_chunks_init());
        const mtmd_input_text text{prompt.c_str(), false, true};
        if (mtmd_tokenize(vision_.get(), chunks.ptr.get(), &text, bitmaps, 1) != 0)
            throw Error("inference_failed", "The image cannot be prepared for the model", {{"reason", last_error()}});
        const auto capacity = static_cast<std::int64_t>(llama_n_ctx(context));
        const auto used = static_cast<std::int64_t>(mtmd_helper_get_n_tokens(chunks.ptr.get()));
        if (used + 64 > capacity)
            throw Error("inference_failed", "The page does not fit in the context", {{"prompt_tokens", used}, {"ctx_size", capacity}});

        llama_pos position = 0;
        for (std::size_t i = 0; i < chunks.size(); ++i) {
            cancel.check();
            const bool last = i + 1 == chunks.size();
            const int status = mtmd_helper_eval_chunk_single(vision_.get(), context, chunks[i], position, 0,
                                                             static_cast<int>(llama_n_batch(context)), last, &position);
            cancel.check();
            if (status != 0) throw Error("inference_failed", "The page image cannot be evaluated", {{"status", status}, {"reason", last_error()}});
        }

        const int limit = static_cast<int>(std::min<std::int64_t>(options.max_tokens, capacity - used - 1));
        const int vocab_size = llama_vocab_n_tokens(vocab);
        std::mt19937_64 random(options.seed);
        Result result;
        result.finish = "length";
        double probability = 0;
        auto batch = llama_batch_init(1, 0, 1);
        struct BatchScope {
            llama_batch& batch;
            ~BatchScope() { llama_batch_free(batch); }
        } batch_scope{batch};
        std::vector<std::pair<float, int>> candidates;
        std::unique_ptr<llama_sampler, SamplerDeleter> grammar;
        if (task == Task::Layout) {
            grammar.reset(llama_sampler_init_grammar(vocab, embedded::layout_grammar, "root"));
            if (!grammar) throw Error("internal", "The layout grammar is not valid", {{"reason", last_error()}});
        }
        while (result.tokens < limit) {
            const float* logits = llama_get_logits_ith(context, -1);
            if (!logits) throw Error("inference_failed", "The model returned no output");
            double chance = 0;
            int token = pick(logits, vocab_size, options, random, candidates, chance);
            if (grammar) {
                if (!allowed(grammar.get(), token)) token = pick(constrain(grammar.get(), logits, vocab_size), vocab_size, options, random, candidates, chance);
                llama_sampler_accept(grammar.get(), token);
            }
            probability += chance;
            ++result.tokens;
            if (llama_vocab_is_eog(vocab, token)) {
                result.finish = "stop";
                break;
            }
            append_piece(vocab, token, result.text);
            if (result.tokens % 128 == 0 && in_repeat_loop(result.text)) {
                result.finish = "repetition";
                break;
            }
            batch.n_tokens = 1;
            batch.token[0] = token;
            batch.pos[0] = position++;
            batch.n_seq_id[0] = 1;
            batch.seq_id[0][0] = 0;
            batch.logits[0] = 1;
            const int status = llama_decode(context, batch);
            cancel.check();
            if (status != 0) throw Error("inference_failed", "The model failed while generating", {{"status", status}, {"reason", last_error()}});
        }
        if (result.tokens > 0) result.confidence = probability / result.tokens;
        result.text = scrub_utf8(strip_end_marker(result.text));
        if (log_state().verbose) std::fprintf(stderr, "\n[%s %s %d tokens]\n%s\n", task_name(task), result.finish.c_str(), result.tokens, result.text.c_str());
        return result;
    }

private:
    static void append_piece(const llama_vocab* vocab, int token, std::string& out) {
        char buffer[256];
        int length = llama_token_to_piece(vocab, token, buffer, sizeof(buffer), 0, true);
        if (length >= 0) {
            out.append(buffer, static_cast<std::size_t>(length));
            return;
        }
        std::string large(static_cast<std::size_t>(-length), '\0');
        length = llama_token_to_piece(vocab, token, &large[0], static_cast<int>(large.size()), 0, true);
        if (length > 0) out.append(large, 0, static_cast<std::size_t>(length));
    }

    static bool allowed(llama_sampler* grammar, int token) {
        llama_token_data one{token, 1.0f, 0.0f};
        llama_token_data_array array{&one, 1, -1, false};
        llama_sampler_apply(grammar, &array);
        return std::isfinite(one.logit);
    }

    // Only reached when the free choice breaks the grammar, which is rare.
    const float* constrain(llama_sampler* grammar, const float* logits, int count) {
        std::vector<llama_token_data> data(static_cast<std::size_t>(count));
        for (int i = 0; i < count; ++i) data[static_cast<std::size_t>(i)] = {i, logits[i], 0.0f};
        llama_token_data_array array{data.data(), data.size(), -1, false};
        llama_sampler_apply(grammar, &array);
        masked_.assign(static_cast<std::size_t>(count), -std::numeric_limits<float>::infinity());
        bool any = false;
        for (const auto& item : data) {
            if (!std::isfinite(item.logit)) continue;
            masked_[static_cast<std::size_t>(item.id)] = item.logit;
            any = true;
        }
        if (!any) throw Error("inference_failed", "The layout output cannot continue");
        return masked_.data();
    }

    // Greedy at temperature 0, otherwise nucleus sampling with a fixed seed.
    // `chance` is the model's own probability of the chosen token.
    static int pick(const float* logits, int count, const GenerationOptions& options, std::mt19937_64& random,
                    std::vector<std::pair<float, int>>& candidates, double& chance) {
        const int best = static_cast<int>(std::max_element(logits, logits + count) - logits);
        const double top = logits[best];
        double total = 0;
        for (int i = 0; i < count; ++i) total += std::exp(static_cast<double>(logits[i]) - top);
        int chosen = best;
        if (options.temperature > 0) {
            candidates.clear();
            for (int i = 0; i < count; ++i)
                if (logits[i] > top - 20 * options.temperature) candidates.emplace_back(logits[i], i);
            std::sort(candidates.begin(), candidates.end(), std::greater<>());
            double sum = 0;
            for (const auto& c : candidates) sum += std::exp((c.first - top) / options.temperature);
            double kept = 0;
            std::size_t end = 0;
            while (end < candidates.size() && kept < options.top_p * sum) kept += std::exp((candidates[end++].first - top) / options.temperature);
            double target = static_cast<double>(random() >> 11) * 0x1.0p-53 * kept;
            for (std::size_t i = 0; i < end; ++i) {
                chosen = candidates[i].second;
                target -= std::exp((candidates[i].first - top) / options.temperature);
                if (target <= 0) break;
            }
        }
        chance = std::exp(static_cast<double>(logits[chosen]) - top) / total;
        return chosen;
    }

    std::string id_;
    std::vector<float> masked_;
    // Destruction order matters: the vision context and context precede the model.
    std::unique_ptr<llama_model, ModelDeleter> model_;
    std::unique_ptr<llama_context, ContextDeleter> context_;
    mtmd::context_ptr vision_;
    int threads_ = 0, offload_ = 0;
};

}  // namespace

bool local_backend_available() { return true; }

json local_backend_devices() {
    initialize();  // before the first device query, so that its log is filtered
    json out = json::array();
    for (std::size_t i = 0; i < ggml_backend_dev_count(); ++i) {
        auto* device = ggml_backend_dev_get(i);
        const auto type = ggml_backend_dev_type(device);
        out.push_back({{"name", ggml_backend_dev_name(device)},
                       {"description", ggml_backend_dev_description(device)},
                       {"type", type == GGML_BACKEND_DEVICE_TYPE_CPU ? "cpu" : type == GGML_BACKEND_DEVICE_TYPE_ACCEL ? "accelerator" : "gpu"}});
    }
    return out;
}

std::unique_ptr<InferenceBackend> make_llama_backend(const LocalModel& model, const BackendConfig& config, const CancelToken& cancel) {
    return std::make_unique<LlamaBackend>(model, config, cancel);
}

}  // namespace surya

#else

namespace surya {
bool local_backend_available() { return false; }
json local_backend_devices() { return json::array(); }
std::unique_ptr<InferenceBackend> make_llama_backend(const LocalModel&, const BackendConfig&, const CancelToken&) {
    throw Error("backend_unavailable", "This build has no local inference backend");
}
}  // namespace surya
#endif
