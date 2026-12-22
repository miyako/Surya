// Backend selection and the deterministic test backend.
#include <fstream>
#include <mutex>

#include "surya/engine.hpp"
#include "surya/files.hpp"
#include "surya/manifest.hpp"
#include "surya/parser.hpp"

namespace surya {
namespace {

// Replays recorded model outputs: {"responses":[{"task","text","finish","confidence","delay_ms","error"}]}.
// Each task cycles through its own entries.
class FakeBackend : public InferenceBackend {
public:
    explicit FakeBackend(const BackendConfig& config) {
        const auto fixture = json::parse(read_text(config.fixture, 64 << 20, "fixture"), nullptr, false);
        if (!fixture.is_object() || !fixture.contains("responses") || !fixture["responses"].is_array())
            throw Error("invalid_options", "The fixture has no responses list", {{"field", "fixture"}});
        for (const auto& item : fixture["responses"]) {
            if (!item.is_object() || !item.contains("task") || !item["task"].is_string())
                throw Error("invalid_options", "Every fixture response needs a task", {{"field", "fixture"}});
            entries_[static_cast<int>(parse_task(item["task"].get<std::string>()))].push_back(item);
        }
    }
    std::string model_name() const override { return "fake"; }
    json info() const override { return {{"backend", "fake"}, {"model", "fake"}}; }

    Result generate(const Image&, Task task, const GenerationOptions&, const CancelToken& cancel) override {
        const auto k = static_cast<int>(task);
        if (entries_[k].empty()) throw Error("inference_failed", "The fixture has no response for this task", {{"task", task_name(task)}});
        const auto& item = entries_[k][next_[k]++ % entries_[k].size()];
        cancel.sleep_ms(item.value("delay_ms", 0));
        if (item.contains("error"))
            throw Error(item["error"].value("code", "inference_failed"), item["error"].value("message", "Simulated failure"),
                        {{"transient", item["error"].value("transient", false)}});
        Result result;
        result.text = strip_end_marker(item.value("text", ""));
        result.finish = item.value("finish", "stop");
        result.tokens = item.value("tokens", 1);
        if (item.contains("confidence") && item["confidence"].is_number()) result.confidence = item["confidence"].get<double>();
        return result;
    }

private:
    std::vector<json> entries_[3];
    std::size_t next_[3] = {0, 0, 0};
};

}  // namespace

std::unique_ptr<InferenceBackend> make_fake_backend(const BackendConfig& config) { return std::make_unique<FakeBackend>(config); }

std::unique_ptr<InferenceBackend> make_backend(const BackendConfig& config, const CancelToken& cancel) {
    validate_backend_config(config);
    if (config.backend == "http") return make_http_backend(config);
    if (config.backend == "fake") return make_fake_backend(config);
    const ModelStore store(config.manifest, config.models_dir);
    return make_llama_backend(store.resolve(config, cancel), config, cancel);
}

}  // namespace surya
