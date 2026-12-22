// Model manifest, storage, verification and download.
#pragma once
#include <functional>
#include <string>

#include "surya/engine.hpp"

namespace surya {

class ModelStore {
public:
    ModelStore(const std::string& manifest_path, const std::string& models_dir);

    const std::string& directory() const { return directory_; }
    const std::string& default_id() const { return default_id_; }
    json list() const;
    json inspect(const std::string& id) const;
    // Full SHA-256 check; throws model_missing / model_mismatch.
    json verify(const std::string& id, const CancelToken& cancel) const;
    json fetch(const std::string& id, bool accept_license, bool replace, const CancelToken& cancel,
               const std::function<void(const std::string&, std::int64_t, std::int64_t)>& progress) const;
    // Ready-to-load files. Hashes are checked once and remembered per size and date.
    LocalModel resolve(const BackendConfig& config, const CancelToken& cancel) const;
    bool has(const std::string& id) const;

private:
    const json& entry(const std::string& id) const;
    std::string file_path(const json& model, const json& file) const;
    void check_file(const json& model, const json& file, bool force, const CancelToken& cancel) const;

    json manifest_;
    std::string directory_, default_id_;
};

std::string default_models_dir();
json read_gguf_header(const std::string& path);  // throws model_mismatch

}  // namespace surya
