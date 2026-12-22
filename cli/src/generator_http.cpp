// OpenAI-compatible chat completions backend.
#include <cmath>
#include <cstdlib>

#include "embedded.hpp"
#include "surya/engine.hpp"
#include "surya/http_client.hpp"
#include "surya/image.hpp"
#include "surya/parser.hpp"

namespace surya {
namespace {

std::string endpoint(std::string url) {
    while (!url.empty() && url.back() == '/') url.pop_back();
    const auto ends = [&](const std::string& tail) {
        return url.size() >= tail.size() && url.compare(url.size() - tail.size(), tail.size(), tail) == 0;
    };
    if (ends("/chat/completions")) return url;
    return url + (ends("/v1") ? "/chat/completions" : "/v1/chat/completions");
}

class HttpBackend : public InferenceBackend {
public:
    explicit HttpBackend(const BackendConfig& config) : url_(endpoint(config.inference_url)), model_(config.inference_model) {
        if (!config.api_key.empty()) {
            const auto url = parse_url(config.inference_url);
            if (url.scheme != "https" && !url.loopback)
                throw Error("invalid_options", "An API key is only sent over https or to this computer", {{"field", "inference_url"}});
            key_ = config.api_key;
        } else if (!config.api_key_env.empty()) {
            const char* value = std::getenv(config.api_key_env.c_str());
            if (!value || !*value)
                throw Error("invalid_options", "The API key environment variable is not set", {{"field", "api_key_env"}, {"variable", config.api_key_env}});
            key_ = value;
        }
        for (char c : key_)
            if (static_cast<unsigned char>(c) < 0x21 || c == 0x7F)
                throw Error("invalid_options", "The API key contains characters that cannot be sent", {{"field", "api_key"}});
    }

    std::string model_name() const override { return model_; }
    json info() const override { return {{"backend", "http"}, {"model", model_}, {"url", url_}, {"authenticated", !key_.empty()}}; }

    Result generate(const Image& image, Task task, const GenerationOptions& options, const CancelToken& cancel) override {
        json body = {
            {"model", model_},
            {"messages", json::array({{{"role", "user"},
                                       {"content", json::array({{{"type", "image_url"},
                                                                 {"image_url", {{"url", "data:image/png;base64," + base64(encode_png(image))}}}},
                                                                {{"type", "text"}, {"text", task_prompt(task)}}})}}})},
            {"max_tokens", options.max_tokens},
            {"temperature", options.temperature},
            {"top_p", options.top_p},
            {"logprobs", true},
            {"stream", false}};
        if (options.temperature > 0) body["seed"] = options.seed;
        if (task == Task::Layout)
            body["response_format"] = {{"type", "json_schema"}, {"json_schema", {{"name", "layout"}, {"strict", true}, {"schema", json::parse(embedded::layout_schema)}}}};
        HttpRequest request;
        request.method = "POST";
        request.url = url_;
        request.headers = {{"Content-Type", "application/json"}, {"Accept", "application/json"}};
        if (!key_.empty()) request.headers.emplace_back("Authorization", "Bearer " + key_);
        request.body = body.dump();
        const auto response = http_send(request, cancel);
        const auto reply = json::parse(response.body, nullptr, false);
        if (response.status < 200 || response.status >= 300) {
            std::string reason;
            if (reply.is_object() && reply.contains("error")) {
                const auto& e = reply["error"];
                if (e.is_string()) reason = e.get<std::string>();
                else if (e.is_object() && e.contains("message") && e["message"].is_string()) reason = e["message"].get<std::string>();
            }
            for (std::size_t at = key_.empty() ? std::string::npos : reason.find(key_); at != std::string::npos; at = reason.find(key_))
                reason.replace(at, key_.size(), "[redacted]");
            const int s = response.status;
            throw Error("backend_unavailable", "The inference server returned HTTP " + std::to_string(s),
                        {{"status", s}, {"reason", scrub_utf8(reason.substr(0, 500))}, {"transient", s == 408 || s == 429 || s >= 500}});
        }
        const auto invalid = [] { return Error("inference_failed", "The inference server returned an invalid response", {{"transient", true}}); };
        if (!reply.is_object() || !reply.contains("choices") || !reply["choices"].is_array() || reply["choices"].empty()) throw invalid();
        const auto& choice = reply["choices"][0];
        if (!choice.is_object() || !choice.contains("message") || !choice["message"].is_object()) throw invalid();
        const auto& message = choice["message"];
        Result result;
        if (message.contains("content") && message["content"].is_string()) result.text = strip_end_marker(message["content"].get<std::string>());
        else if (!message.contains("content") || !message["content"].is_null()) throw invalid();
        result.finish = "unknown";
        if (choice.contains("finish_reason") && choice["finish_reason"].is_string()) result.finish = choice["finish_reason"].get<std::string>();
        if (reply.contains("usage") && reply["usage"].is_object() && reply["usage"].contains("completion_tokens") &&
            reply["usage"]["completion_tokens"].is_number_integer())
            result.tokens = reply["usage"]["completion_tokens"].get<int>();
        if (choice.contains("logprobs") && choice["logprobs"].is_object() && choice["logprobs"].contains("content") &&
            choice["logprobs"]["content"].is_array()) {
            double sum = 0;
            int count = 0;
            for (const auto& token : choice["logprobs"]["content"])
                if (token.is_object() && token.contains("logprob") && token["logprob"].is_number()) {
                    sum += std::exp(token["logprob"].get<double>());
                    ++count;
                }
            if (count) result.confidence = sum / count;
        }
        return result;
    }

private:
    std::string url_, model_, key_;
};

}  // namespace

std::unique_ptr<InferenceBackend> make_http_backend(const BackendConfig& config) { return std::make_unique<HttpBackend>(config); }

void validate_backend_config(const BackendConfig& config) {
    if (config.backend == "http") {
        if (config.inference_url.empty())
            throw Error("invalid_options", "The http backend needs --inference-url", {{"field", "inference_url"}});
        const auto url = parse_url(config.inference_url);
        if (!config.api_key_env.empty() && url.scheme != "https" && !url.loopback)
            throw Error("invalid_options", "An API key is only sent over https or to this computer", {{"field", "inference_url"}});
    } else if (config.backend == "fake") {
        if (config.fixture.empty()) throw Error("invalid_options", "The fake backend needs --fixture", {{"field", "fixture"}});
    } else if (config.backend != "local") {
        throw Error("invalid_options", "Backend must be local, http or fake", {{"field", "backend"}, {"value", config.backend}});
    }
}

}  // namespace surya
