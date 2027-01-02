// surya-cli: Surya 2.5 document recognition for the Surya 4D component.
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>

#include "surya/args.hpp"
#include "surya/files.hpp"
#include "surya/manifest.hpp"
#include "surya/pdf.hpp"
#include "surya/server.hpp"

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <shellapi.h>
#endif

namespace {

constexpr std::string_view kVersion = "21.0.0";

using namespace surya;

std::atomic<bool> interrupted{false};
CancelToken* active = nullptr;

extern "C" void on_signal(int) {
    interrupted.store(true);
    if (active) active->cancel();
}

void write_stdout(const std::string& text) {
    std::fwrite(text.data(), 1, text.size(), stdout);
    std::fflush(stdout);
}

std::string read_stdin(std::int64_t limit) {
    std::string out;
    char buffer[1 << 16];
    while (const auto size = std::fread(buffer, 1, sizeof(buffer), stdin)) {
        out.append(buffer, size);
        if (static_cast<std::int64_t>(out.size()) > limit) throw Error("source_too_large", "Standard input exceeds the configured limit", {{"limit", limit}});
    }
    return out;
}

// Secrets from a parent process: not visible in the process list, on disk or in
// the environment of other processes. Exactly one line, so a request may follow.
void read_secrets(Arguments& args) {
    std::string line;
    for (int c; (c = std::fgetc(stdin)) != EOF && c != '\n';) {
        line.push_back(static_cast<char>(c));
        if (line.size() > 65536) break;
    }
    const auto body = json::parse(line, nullptr, false);
    bool valid = body.is_object();
    if (valid)
        for (const auto& [key, value] : body.items()) {
            if (!value.is_string()) valid = false;
            else if (key == "token") args.token = value.get<std::string>();
            else if (key == "api_key") args.backend.api_key = value.get<std::string>();
            else valid = false;
        }
    if (!valid) throw Error("invalid_options", "--secrets-stdin: the first line must be a JSON object with token or api_key", {{"field", "--secrets-stdin"}});
}

std::string secret(const std::string& variable, const char* option) {
    if (variable.empty()) return {};
    const char* value = std::getenv(variable.c_str());
    if (!value || !*value) throw Error("invalid_options", std::string(option) + ": the environment variable is not set", {{"field", option}, {"variable", variable}});
    return value;
}

json capabilities(const Arguments& args, const json& backend) {
    // Asking the GPU is slow the first time: a running backend already knows.
    const json devices = backend.is_null() ? local_backend_devices() : backend.value("devices", json::array());
    json out = {{"protocol", kProtocol}, {"version", kVersion}, {"engine", "surya-4d"},
                {"tasks", {"ocr", "layout", "block"}}, {"formats", {"json", "text", "html", "markdown"}},
                {"inputs", PdfDocument::available() ? json{"png", "jpeg", "tiff", "bmp", "webp", "pdf"} : json{"png", "jpeg", "bmp"}},
                {"backends", local_backend_available() ? json{"local", "http"} : json{"http"}}, {"servers", {"stdio", "http"}},
                {"queue_size", args.queue_size},
                {"limits", {{"input_bytes", args.limits.input_bytes}, {"pages", args.limits.pdf_pages}, {"image_side", args.limits.image_side},
                            {"image_bytes", args.limits.image_bytes}, {"output_bytes", args.limits.output_bytes}}},
                {"devices", devices}, {"options", option_catalog()}};
    if (!backend.is_null()) out["active_backend"] = backend;
    return out;
}

// Loads the backend under its own deadline, separate from the document's.
std::unique_ptr<InferenceBackend> load(const BackendConfig& config) {
    CancelToken startup;
    startup.set_timeout_ms(config.startup_timeout_ms);
    active = &startup;
    struct Reset { ~Reset() { active = nullptr; } } reset;
    if (interrupted.load()) startup.cancel();
    try {
        return make_backend(config, startup);
    } catch (const Error& e) {
        if (e.code() == "timeout") throw Error("timeout", "The model did not load in time", {{"stage", "startup"}, {"limit_ms", config.startup_timeout_ms}});
        throw;
    }
}

json execute(const Arguments& args, const Request& request) {
    const auto backend = load(args.backend);
    CancelToken cancel;
    active = &cancel;
    struct Reset { ~Reset() { active = nullptr; } } reset;
    if (interrupted.load()) cancel.cancel();
    return run_request(*backend, request, args.limits, cancel);
}

int run_request_file(const Arguments& args) {
    json id;
    try {
        const auto text = args.request_file == "-" ? read_stdin(1 << 20) : read_text(args.request_file, 1 << 20, "request");
        id = request_id(json::parse(text, nullptr, false));
        const auto request = parse_request_text(text);
        write_stdout(dump(success(id, execute(args, request))) + "\n");
        return 0;
    } catch (const Error& e) {
        write_stdout(dump(failure(id, e)) + "\n");
        return e.exit_code();
    } catch (const std::exception& e) {
        write_stdout(dump(failure(id, Error("internal", e.what()))) + "\n");
        return 9;
    }
}

int run_input(Arguments args) {
    args.request.options.password = secret(args.password_env, "--password-env");
    struct Temporary {
        std::string path;
        ~Temporary() { std::error_code ec; if (!path.empty()) std::filesystem::remove(to_path(path), ec); }
    } temporary;
    if (args.request.source_path == "-") {
        const auto data = read_stdin(args.limits.input_bytes);
        temporary.path = from_path(std::filesystem::temp_directory_path() / ("surya-" + random_hex(16)));
        write_atomic(temporary.path, data, false);
        args.request.source_path = temporary.path;
    }
    const auto value = execute(args, args.request);
    if (!args.output.empty() || args.request.format == "json") write_stdout(dump(value) + "\n");
    else write_stdout(value["content"].get<std::string>());
    return 0;
}

int run_model(const Arguments& args) {
    const ModelStore store(args.backend.manifest, args.backend.models_dir);
    const auto id = args.model_id.empty() ? store.default_id() : args.model_id;
    CancelToken cancel;
    active = &cancel;
    json value;
    if (args.model_action == "list") value = store.list();
    else if (args.model_action == "inspect") value = store.inspect(id);
    else if (args.model_action == "verify") value = store.verify(id, cancel);
    else {
        int last = -1;
        value = store.fetch(id, args.accept_license, args.replace, cancel, [&](const std::string& name, std::int64_t done, std::int64_t total) {
            const int percent = static_cast<int>(done * 100 / total);
            if (percent == last) return;
            last = percent;
            std::fprintf(stderr, "%s %d%%\n", name.c_str(), percent);
        });
    }
    active = nullptr;
    write_stdout(dump(value) + "\n");
    return 0;
}

int run_server(const Arguments& args) {
    ServerConfig config;
    if (args.mode == Arguments::Mode::ServeHttp) {
        config = parse_listen(args.http);
        config.token = args.token.empty() ? secret(args.token_env, "--token-env") : args.token;
        config.allow_remote = args.allow_remote;
        config.ready_file = args.ready_file;
        config.exit_on_stdin_eof = args.exit_on_stdin_eof;
    }
    const auto backend = load(args.backend);
    JobManager jobs(*backend, args.limits, args.queue_size);
    const auto described = capabilities(args, backend->info());
    return args.mode == Arguments::Mode::ServeHttp ? serve_http(jobs, described, config, interrupted) : serve_stdio(jobs, described, interrupted);
}

int run(const std::vector<std::string>& arguments) {
    try {
        auto args = parse_arguments(arguments);
        if (args.secrets_stdin) read_secrets(args);
        switch (args.mode) {
            case Arguments::Mode::Help: write_stdout(usage()); return 0;
            case Arguments::Mode::Version: write_stdout(dump({{"protocol", kProtocol}, {"version", kVersion}}) + "\n"); return 0;
            case Arguments::Mode::Capabilities: write_stdout(dump(capabilities(args, nullptr)) + "\n"); return 0;
            case Arguments::Mode::Request: return run_request_file(args);
            case Arguments::Mode::Input: return run_input(args);
            case Arguments::Mode::Model: return run_model(args);
            case Arguments::Mode::ServeStdio:
            case Arguments::Mode::ServeHttp: return run_server(args);
        }
        return 9;
    } catch (const Error& e) {
        const auto text = dump({{"protocol", kProtocol}, {"ok", false}, {"error", e.to_json()}}) + "\n";
        std::fwrite(text.data(), 1, text.size(), stderr);
        return e.exit_code();
    } catch (const std::exception& e) {
        const auto text = dump({{"protocol", kProtocol}, {"ok", false}, {"error", Error("internal", e.what()).to_json()}}) + "\n";
        std::fwrite(text.data(), 1, text.size(), stderr);
        return 9;
    }
}

}  // namespace

int main(int argc, char** argv) {
    std::signal(SIGINT, on_signal);
    std::signal(SIGTERM, on_signal);
    std::vector<std::string> arguments;
#if defined(_WIN32)
    (void)argc;
    (void)argv;
    _setmode(_fileno(stdin), _O_BINARY);
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
    int count = 0;
    if (LPWSTR* wide = CommandLineToArgvW(GetCommandLineW(), &count)) {
        for (int i = 1; i < count; ++i) arguments.push_back(from_path(std::filesystem::path(wide[i])));
        LocalFree(wide);
    }
#else
    std::signal(SIGPIPE, SIG_IGN);
    arguments.assign(argv + 1, argv + argc);
#endif
    const int code = run(arguments);
    // Not fflush(nullptr): it would wait for a reader blocked on standard input.
    std::fflush(stdout);
    std::fflush(stderr);
    // The stdin watcher may still block in read(); skip static teardown.
    std::_Exit(code);
}
