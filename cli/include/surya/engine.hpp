// The inference abstraction. The processor sees only this interface.
#pragma once
#include <memory>
#include <optional>
#include <string>

#include "surya/types.hpp"

namespace surya {

struct GenerationOptions {
    int max_tokens = 0;
    double temperature = 0;
    double top_p = 0.1;
    std::uint32_t seed = 0;
};

struct Result {
    std::string text;
    int tokens = 0;
    std::optional<double> confidence;  // mean token probability when the backend reports it
    std::string finish = "stop";       // stop | length | repetition
};

class InferenceBackend {
public:
    virtual ~InferenceBackend() = default;
    // Failures throw Error; details.transient marks those worth retrying.
    virtual Result generate(const Image& image, Task task, const GenerationOptions& options, const CancelToken& cancel) = 0;
    virtual std::string model_name() const = 0;
    virtual json info() const = 0;
};

// Fixed when the process starts. Requests cannot change it.
struct BackendConfig {
    std::string backend = "local";
    std::string model;       // manifest id or GGUF path
    std::string mmproj;
    std::string manifest;
    std::string models_dir;
    int ctx_size = 0;        // 0 = manifest value
    int threads = 0;         // 0 = automatic
    int gpu_layers = -1;     // -1 = all
    std::int64_t startup_timeout_ms = 120000;
    std::string inference_url;
    std::string inference_model = "surya-2.5";
    std::string api_key_env;
    std::string api_key;  // from --secrets-stdin
    std::string fixture;     // fake backend
    bool verbose = false;
};

struct LocalModel {
    std::string id;
    std::string model_path;
    std::string mmproj_path;
    int ctx_size = 20480;
};

bool local_backend_available();
json local_backend_devices();
std::unique_ptr<InferenceBackend> make_llama_backend(const LocalModel& model, const BackendConfig& config, const CancelToken& cancel);
std::unique_ptr<InferenceBackend> make_http_backend(const BackendConfig& config);
std::unique_ptr<InferenceBackend> make_fake_backend(const BackendConfig& config);
std::unique_ptr<InferenceBackend> make_backend(const BackendConfig& config, const CancelToken& cancel);
void validate_backend_config(const BackendConfig& config);

}  // namespace surya
