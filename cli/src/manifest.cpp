#include "surya/manifest.hpp"

#if defined(__APPLE__)
#include <pwd.h>
#include <unistd.h>
#endif
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <set>

#include "embedded.hpp"
#include "surya/files.hpp"
#include "surya/http_client.hpp"
#include "surya/sha256.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace fs = std::filesystem;

namespace surya {
namespace {

std::string environment(const char* name) {
#if defined(_WIN32)
    const std::wstring key(name, name + std::strlen(name));
    const DWORD size = GetEnvironmentVariableW(key.c_str(), nullptr, 0);
    if (!size) return {};
    std::wstring value(size, L'\0');
    value.resize(GetEnvironmentVariableW(key.c_str(), &value[0], size));
    return from_path(fs::path(value));
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

Error bad_manifest(const std::string& why) { return Error("model_mismatch", "The model manifest is not valid: " + why); }

// One portable path component: the manifest can never reach outside the models folder.
bool safe_name(const std::string& s) {
    return !s.empty() && s.size() <= 128 && s[0] != '.' && s.back() != '.' &&
           s.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-") == std::string::npos;
}

std::string text_field(const json& object, const char* key) {
    if (!object.contains(key) || !object[key].is_string() || object[key].get<std::string>().empty())
        throw bad_manifest(std::string(key) + " must be text");
    return object[key].get<std::string>();
}

void validate(const json& m) {
    if (!m.is_object() || m.value("schema", json()) != 1) throw bad_manifest("schema must be 1");
    if (!m.contains("models") || !m["models"].is_array() || m["models"].empty()) throw bad_manifest("models must be a list");
    std::set<std::string> ids;
    for (const auto& model : m["models"]) {
        if (!model.is_object()) throw bad_manifest("every model must be an object");
        const auto id = text_field(model, "id");
        if (!safe_name(id) || !ids.insert(id).second) throw bad_manifest("model ids must be unique simple names");
        const auto repository = text_field(model, "repository");
        const auto slash = repository.find('/');
        if (slash == std::string::npos || !safe_name(repository.substr(0, slash)) || !safe_name(repository.substr(slash + 1)))
            throw bad_manifest("repository must be owner/name");
        const auto revision = text_field(model, "revision");
        if (revision.size() != 40 || revision.find_first_not_of("0123456789abcdef") != std::string::npos)
            throw bad_manifest("revision must be a full commit hash");
        if (!model.contains("ctx_size") || !model["ctx_size"].is_number_integer() || model["ctx_size"] < 4096 || model["ctx_size"] > 262144)
            throw bad_manifest("ctx_size must be 4096-262144");
        if (!model.contains("files") || !model["files"].is_array()) throw bad_manifest("files must be a list");
        int models = 0, projectors = 0;
        for (const auto& file : model["files"]) {
            if (!file.is_object() || !safe_name(text_field(file, "name"))) throw bad_manifest("file names must be simple names");
            const auto role = text_field(file, "role");
            models += role == "model";
            projectors += role == "vision_projector";
            const auto hash = text_field(file, "sha256");
            if (hash.size() != 64 || hash.find_first_not_of("0123456789abcdef") != std::string::npos) throw bad_manifest("sha256 is not a hash");
            if (!file.contains("size") || !file["size"].is_number_integer() || file["size"] <= 0) throw bad_manifest("size must be positive");
        }
        if (models != 1 || projectors != 1 || model["files"].size() != 2) throw bad_manifest("a model needs one model file and one vision projector");
    }
    if (!ids.count(text_field(m, "default"))) throw bad_manifest("default does not name a model");
}

std::string hash_file(const std::string& path, const CancelToken& cancel) {
    std::ifstream in(to_path(path), std::ios::binary);
    if (!in) throw Error("model_missing", "The model file cannot be read", {{"file", path}});
    Sha256 hash;
    std::vector<char> buffer(4 << 20);
    while (in) {
        cancel.check();
        in.read(buffer.data(), static_cast<std::streamsize>(buffer.size()));
        hash.update(buffer.data(), static_cast<std::size_t>(in.gcount()));
    }
    if (in.bad()) throw Error("model_missing", "The model file cannot be read", {{"file", path}});
    return hash.hex();
}

std::int64_t modified(const fs::path& path) {
    std::error_code ec;
    return static_cast<std::int64_t>(fs::last_write_time(path, ec).time_since_epoch().count());
}

}  // namespace

std::string default_models_dir() {
    const auto override = environment("SURYA_MODELS_DIR");
    if (!override.empty()) return override;
#if defined(_WIN32)
    const auto base = environment("LOCALAPPDATA");
    const fs::path tail = "4D/surya-4d/models";
#elif defined(__APPLE__)
    auto base = environment("HOME");
    if (base.empty())
        if (const auto* user = getpwuid(getuid())) base = user->pw_dir;  // started with a bare environment
    const fs::path tail = "Library/Application Support/4D/surya-4d/models";
#else
    const auto base = environment("HOME");
    const fs::path tail = ".local/share/surya-4d/models";
#endif
    if (base.empty()) throw Error("model_missing", "The models folder cannot be located; use --models-dir");
    return from_path((to_path(base) / tail).make_preferred());
}

ModelStore::ModelStore(const std::string& manifest_path, const std::string& models_dir)
    : directory_(models_dir.empty() ? default_models_dir() : models_dir) {
    std::string text = embedded::manifest;
    if (!manifest_path.empty()) {
        try {
            text = read_text(manifest_path, 1 << 20, "manifest");
        } catch (const Error& e) {
            throw Error("model_missing", "The model manifest cannot be read", e.details());
        }
    }
    manifest_ = json::parse(text, nullptr, false);
    if (manifest_.is_discarded()) throw bad_manifest("it is not JSON");
    validate(manifest_);
    default_id_ = manifest_["default"].get<std::string>();
}

bool ModelStore::has(const std::string& id) const {
    for (const auto& model : manifest_["models"]) if (model["id"] == id) return true;
    return false;
}

const json& ModelStore::entry(const std::string& id) const {
    for (const auto& model : manifest_["models"]) if (model["id"] == id) return model;
    json known = json::array();
    for (const auto& model : manifest_["models"]) known.push_back(model["id"]);
    throw Error("model_missing", "The manifest has no model with this id", {{"model", id}, {"available", known}});
}

std::string ModelStore::file_path(const json& model, const json& file) const {
    return from_path((to_path(directory_) / to_path(model["id"].get<std::string>()) / to_path(file["name"].get<std::string>())).make_preferred());
}

json ModelStore::list() const {
    json models = json::array();
    for (const auto& model : manifest_["models"]) {
        json item = model;
        bool installed = true;
        for (auto& file : item["files"]) {
            const auto path = file_path(model, file);
            std::error_code ec;
            const auto size = fs::file_size(to_path(path), ec);
            const bool present = !ec && size == file["size"].get<std::uintmax_t>();
            file["path"] = path;
            file["installed"] = present;
            installed = installed && present;
        }
        item["installed"] = installed;
        item["default"] = model["id"] == default_id_;
        models.push_back(std::move(item));
    }
    return {{"directory", directory_}, {"default", default_id_}, {"models", std::move(models)}};
}

void ModelStore::check_file(const json& model, const json& file, bool force, const CancelToken& cancel) const {
    const auto name = file["name"].get<std::string>();
    const auto path = file_path(model, file);
    const auto where = to_path(path);
    std::error_code ec;
    if (!fs::is_regular_file(where, ec))
        throw Error("model_missing", "Required model file is missing",
                    {{"model", model["id"]}, {"file", name}, {"path", path}, {"hint", "surya-cli model fetch " + model["id"].get<std::string>() + " --accept-license"}});
    const auto size = fs::file_size(where, ec);
    if (ec || size != file["size"].get<std::uintmax_t>())
        throw Error("model_mismatch", "The model file has the wrong size", {{"file", name}, {"path", path}, {"expected", file["size"]}, {"actual", size}});
    // The sidecar remembers a passed check until the file changes.
    auto sidecar = where;
    sidecar += ".verified";
    const json mark = {{"sha256", file["sha256"]}, {"size", size}, {"modified", modified(where)}};
    if (!force) {
        std::ifstream in(sidecar, std::ios::binary);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        if (json::parse(text, nullptr, false) == mark) return;
    }
    const auto actual = hash_file(path, cancel);
    if (actual != file["sha256"].get<std::string>()) {
        fs::remove(sidecar, ec);
        throw Error("model_mismatch", "The model file does not match its published hash", {{"file", name}, {"path", path}, {"expected", file["sha256"]}, {"actual", actual}});
    }
    try { write_atomic(from_path(sidecar), mark.dump(), true); } catch (const Error&) {}  // read-only folders re-verify
}

json ModelStore::verify(const std::string& id, const CancelToken& cancel) const {
    const auto& model = entry(id);
    json files = json::array();
    for (const auto& file : model["files"]) {
        check_file(model, file, true, cancel);
        files.push_back({{"name", file["name"]}, {"role", file["role"]}, {"path", file_path(model, file)}, {"size", file["size"]}, {"sha256", file["sha256"]}});
    }
    return {{"model", id}, {"verified", true}, {"repository", model["repository"]}, {"revision", model["revision"]}, {"files", files}};
}

json ModelStore::inspect(const std::string& id) const {
    json out = entry(id);
    for (auto& file : out["files"]) {
        const auto path = file_path(out, file);
        file["path"] = path;
        std::error_code ec;
        const bool present = fs::is_regular_file(to_path(path), ec);
        file["installed"] = present;
        file["gguf"] = present ? read_gguf_header(path) : json();
    }
    return out;
}

json ModelStore::fetch(const std::string& id, bool accept, bool replace, const CancelToken& cancel,
                       const std::function<void(const std::string&, std::int64_t, std::int64_t)>& progress) const {
    const auto& model = entry(id);
    if (!accept)
        throw Error("invalid_options", "Read the model license, then repeat with --accept-license",
                    {{"field", "accept_license"}, {"license", model.value("license", json::object())}});
    std::error_code ec;
    const auto folder = to_path(directory_) / to_path(id);
    fs::create_directories(folder, ec);
    if (ec) throw Error("model_missing", "The models folder cannot be created", {{"path", from_path(folder)}});
    json files = json::array();
    for (const auto& file : model["files"]) {
        const auto name = file["name"].get<std::string>();
        const auto path = file_path(model, file);
        const auto where = to_path(path);
        const auto expected = file["size"].get<std::int64_t>();
        std::string state = "present";
        bool needed = true;
        if (fs::exists(where, ec)) {
            try {
                check_file(model, file, false, cancel);
                needed = false;
            } catch (const Error& e) {
                if (e.code() != "model_mismatch") throw;
                if (!replace) throw Error("model_mismatch", "A different file is already installed; use --replace to download it again", e.details());
            }
        }
        if (needed) {
            auto partial = where;
            partial += to_path("." + file["sha256"].get<std::string>().substr(0, 12) + ".partial");
            HttpRequest request;
            request.url = "https://huggingface.co/" + model["repository"].get<std::string>() + "/resolve/" + model["revision"].get<std::string>() + "/" + name;
            request.follow_https_redirects = true;
            for (int attempt = 0;; ++attempt) {
                auto have = static_cast<std::int64_t>(fs::exists(partial, ec) ? fs::file_size(partial, ec) : 0);
                if (have > expected) { fs::remove(partial, ec); have = 0; }
                if (have == expected) break;
                request.headers.clear();
                if (have) request.headers.emplace_back("Range", "bytes=" + std::to_string(have) + "-");
                std::ofstream out;
                request.sink = [&](int status, const char* data, std::size_t size) {
                    if (!out.is_open()) {
                        if (status == 200) have = 0;  // the server ignored the range
                        out.open(partial, std::ios::binary | (status == 206 ? std::ios::app : std::ios::trunc));
                    }
                    have += static_cast<std::int64_t>(size);
                    if (have > expected) throw Error("model_mismatch", "The download is larger than the published file", {{"file", name}});
                    if (!out.write(data, static_cast<std::streamsize>(size))) throw Error("internal", "The model file cannot be written", {{"file", name}});
                    if (progress) progress(name, have, expected);
                };
                try {
                    const auto response = http_send(request, cancel);
                    if (response.status != 200 && response.status != 206)
                        throw Error("backend_unavailable", "The model host returned HTTP " + std::to_string(response.status),
                                    {{"status", response.status}, {"transient", response.status >= 500 || response.status == 429}});
                    out.close();
                    if (!out && have) throw Error("internal", "The model file cannot be written", {{"file", name}});
                } catch (const Error& e) {
                    if (attempt >= 4 || !e.details().value("transient", false)) throw;
                    cancel.sleep_ms(1500 * (attempt + 1));
                }
            }
            const auto actual = hash_file(from_path(partial), cancel);
            if (actual != file["sha256"].get<std::string>()) {
                fs::remove(partial, ec);
                throw Error("model_mismatch", "The download does not match its published hash", {{"file", name}, {"expected", file["sha256"]}, {"actual", actual}});
            }
            fs::rename(partial, where, ec);
            if (ec) throw Error("internal", "The model file cannot be moved into place", {{"file", name}, {"path", path}});
            check_file(model, file, false, cancel);
            state = "downloaded";
        }
        files.push_back({{"name", name}, {"path", path}, {"state", state}, {"sha256", file["sha256"]}});
    }
    const json provenance = {{"schema", 1}, {"model", id}, {"repository", model["repository"]}, {"revision", model["revision"]},
                             {"license", model.value("license", json::object())}, {"accepted_license", true}, {"recorded_at", utc_now()}, {"files", files}};
    write_atomic(from_path(folder / "provenance.json"), provenance.dump(2) + "\n", true);
    return {{"model", id}, {"directory", from_path(folder)}, {"files", files}};
}

LocalModel ModelStore::resolve(const BackendConfig& config, const CancelToken& cancel) const {
    const std::string wanted = config.model.empty() ? default_id_ : config.model;
    const bool path = wanted.find('/') != std::string::npos || wanted.find('\\') != std::string::npos ||
                      (wanted.size() > 5 && wanted.compare(wanted.size() - 5, 5, ".gguf") == 0);
    LocalModel out;
    if (path) {
        if (config.mmproj.empty())
            throw Error("invalid_options", "A model file needs its vision projector (--mmproj)", {{"field", "mmproj"}});
        for (const auto& file : {wanted, config.mmproj}) read_gguf_header(file);
        out.id = from_path(to_path(wanted).filename());
        out.model_path = wanted;
        out.mmproj_path = config.mmproj;
        return out;
    }
    if (!config.mmproj.empty()) throw Error("invalid_options", "--mmproj is only used with a model file", {{"field", "mmproj"}});
    const auto& model = entry(wanted);
    out.id = wanted;
    out.ctx_size = model["ctx_size"].get<int>();
    for (const auto& file : model["files"]) {
        check_file(model, file, false, cancel);
        (file["role"] == "model" ? out.model_path : out.mmproj_path) = file_path(model, file);
    }
    return out;
}

json read_gguf_header(const std::string& path) {
    std::ifstream in(to_path(path), std::ios::binary);
    if (!in) throw Error("model_missing", "Required model file is missing", {{"file", from_path(to_path(path).filename())}, {"path", path}});
    const auto bad = [&] { return Error("model_mismatch", "The file is not a readable GGUF model", {{"path", path}}); };
    const auto raw = [&](void* data, std::size_t size) {
        if (!in.read(static_cast<char*>(data), static_cast<std::streamsize>(size))) throw bad();
    };
    const auto u32 = [&] { std::uint32_t v; raw(&v, 4); return v; };
    const auto u64 = [&] { std::uint64_t v; raw(&v, 8); return v; };
    const auto text = [&] {
        const auto size = u64();
        if (size > (16u << 20)) throw bad();
        std::string s(static_cast<std::size_t>(size), '\0');
        if (size) raw(&s[0], static_cast<std::size_t>(size));
        return s;
    };
    char magic[4];
    raw(magic, 4);
    if (std::memcmp(magic, "GGUF", 4) != 0) throw bad();
    json out;
    out["version"] = u32();
    out["tensors"] = u64();
    const auto pairs = u64();
    if (pairs > 100000) throw bad();
    static const int widths[] = {1, 1, 2, 2, 4, 4, 4, 1, -1, -2, 8, 8, 8};
    json metadata = json::object();
    for (std::uint64_t i = 0; i < pairs; ++i) {
        const auto key = text();
        const auto type = u32();
        if (type > 12) throw bad();
        const bool keep = key.rfind("general.", 0) == 0;
        if (type == 8) {
            const auto value = text();
            if (keep && value.size() < 500) metadata[scrub_utf8(key)] = scrub_utf8(value);
        } else if (type == 9) {
            const auto item = u32();
            const auto count = u64();
            if (item > 12 || item == 9 || count > (1u << 26)) throw bad();
            if (item == 8) for (std::uint64_t k = 0; k < count; ++k) text();
            else in.seekg(static_cast<std::streamoff>(count) * widths[item], std::ios::cur);
        } else {
            char value[8] = {};
            raw(value, static_cast<std::size_t>(widths[type]));
            if (keep && (type == 4 || type == 5)) { std::int32_t v; std::memcpy(&v, value, 4); metadata[scrub_utf8(key)] = v; }
        }
        if (!in) throw bad();
    }
    out["metadata"] = metadata;
    return out;
}

}  // namespace surya
