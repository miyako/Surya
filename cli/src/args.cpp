#include "surya/args.hpp"

#include <algorithm>
#include <functional>
#include <map>
#include <set>

#include "surya/server.hpp"

namespace surya {
namespace {

using Mode = Arguments::Mode;

Error invalid(const std::string& option, const std::string& why) { return Error("invalid_options", option + ": " + why, {{"field", option}}); }

struct Option {
    std::string name, type, help;
    std::function<void(Arguments&, const std::string&)> set;
    bool flag = false;
};

std::int64_t whole(const std::string& name, const std::string& text, std::int64_t low, std::int64_t high) {
    std::int64_t value = 0;
    bool ok = !text.empty() && text.size() < 19;
    if (ok) {
        try {
            std::size_t used = 0;
            value = std::stoll(text, &used);
            ok = used == text.size() && text[0] != '+' && text[0] != ' ';
        } catch (const std::exception&) {
            ok = false;
        }
    }
    if (!ok || value < low || value > high) throw invalid(name, "must be a whole number from " + std::to_string(low) + " to " + std::to_string(high));
    return value;
}

std::vector<Option> make_options() {
    std::vector<Option> all;
    const auto text = [&](const char* name, const char* help, std::function<std::string&(Arguments&)> target) {
        all.push_back({name, "text", help, [name, target](Arguments& a, const std::string& v) {
            if (v.empty()) throw invalid(name, "must not be empty");
            target(a) = v;
        }, false});
    };
    const auto choice = [&](const char* name, std::vector<std::string> values, const char* help, std::function<std::string&(Arguments&)> target) {
        std::string type;
        for (const auto& v : values) type += (type.empty() ? "" : "|") + v;
        all.push_back({name, type, help, [name, values, type, target](Arguments& a, const std::string& v) {
            if (std::find(values.begin(), values.end(), v) == values.end()) throw invalid(name, "must be " + type);
            target(a) = v;
        }, false});
    };
    const auto number = [&](const char* name, std::int64_t low, std::int64_t high, const char* help, std::function<void(Arguments&, std::int64_t)> target) {
        all.push_back({name, std::to_string(low) + ".." + std::to_string(high), help,
                       [name, low, high, target](Arguments& a, const std::string& v) { target(a, whole(name, v, low, high)); }, false});
    };
    const auto flag = [&](const char* name, const char* help, std::function<void(Arguments&)> target) {
        all.push_back({name, "", help, [target](Arguments& a, const std::string&) { target(a); }, true});
    };
    text("--input", "Document file, or - for standard input", [](Arguments& a) -> std::string& { return a.request.source_path; });
    text("--output", "Result file (default: standard output)", [](Arguments& a) -> std::string& { return a.output; });
    flag("--overwrite", "Allow --output to replace a file", [](Arguments& a) { a.request.overwrite = true; });
    all.push_back({"--task", "ocr|layout|block", "Operation (ocr)", [](Arguments& a, const std::string& v) { a.request.options.task = parse_task(v); }, false});
    choice("--format", {"json", "text", "html", "markdown"}, "Result format (json)", [](Arguments& a) -> std::string& { return a.request.format; });
    text("--pages", "Page selection such as 1,3-5 (all)", [](Arguments& a) -> std::string& { return a.request.options.pages; });
    number("--dpi", 36, 1200, "PDF rendering resolution (192)", [](Arguments& a, std::int64_t v) { a.request.options.dpi = static_cast<double>(v); });
    text("--password-env", "Environment variable holding the PDF password", [](Arguments& a) -> std::string& { return a.password_env; });
    number("--timeout-ms", 1, 86400000, "Document deadline (600000)", [](Arguments& a, std::int64_t v) { a.request.timeout_ms = v; });
    number("--max-tokens", 1, 262144, "Generation limit (task default)", [](Arguments& a, std::int64_t v) { a.request.options.max_tokens = static_cast<int>(v); });
    number("--retries", 0, 10, "Recognition retries (3)", [](Arguments& a, std::int64_t v) { a.request.options.retries = static_cast<int>(v); });
    flag("--block-mode", "Recognize layout first, then every block", [](Arguments& a) { a.request.options.block_mode = true; });
    all.push_back({"--region", "x0,y0,x1,y1", "Page pixels for the block task", [](Arguments& a, const std::string& v) {
        double n[4];
        std::size_t at = 0;
        for (int i = 0; i < 4; ++i) {
            const auto end = i < 3 ? v.find(',', at) : v.size();
            if (end == std::string::npos) throw invalid("--region", "must be x0,y0,x1,y1");
            n[i] = static_cast<double>(whole("--region", v.substr(at, end - at), 0, 1000000));
            at = end + 1;
        }
        a.request.options.region = Box{n[0], n[1], n[2], n[3]};
    }, false});
    choice("--backend", {"local", "http", "fake"}, "Inference backend (local)", [](Arguments& a) -> std::string& { return a.backend.backend; });
    text("--model", "Manifest model id or GGUF file (manifest default)", [](Arguments& a) -> std::string& { return a.backend.model; });
    text("--mmproj", "Vision projector for a GGUF file", [](Arguments& a) -> std::string& { return a.backend.mmproj; });
    text("--manifest", "Model manifest (built-in)", [](Arguments& a) -> std::string& { return a.backend.manifest; });
    text("--models-dir", "Models folder (per-user application data)", [](Arguments& a) -> std::string& { return a.backend.models_dir; });
    number("--ctx-size", 4096, 262144, "Context capacity (manifest)", [](Arguments& a, std::int64_t v) { a.backend.ctx_size = static_cast<int>(v); });
    number("--threads", 0, 1024, "CPU threads, 0 = automatic (0)", [](Arguments& a, std::int64_t v) { a.backend.threads = static_cast<int>(v); });
    number("--gpu-layers", -1, 1000, "GPU layers, -1 = all, 0 = CPU only (-1)", [](Arguments& a, std::int64_t v) { a.backend.gpu_layers = static_cast<int>(v); });
    number("--startup-timeout-ms", 1, 3600000, "Model loading deadline (120000)", [](Arguments& a, std::int64_t v) { a.backend.startup_timeout_ms = v; });
    text("--inference-url", "OpenAI-compatible server for the http backend", [](Arguments& a) -> std::string& { return a.backend.inference_url; });
    text("--inference-model", "Model name sent to that server (surya-2.5)", [](Arguments& a) -> std::string& { return a.backend.inference_model; });
    text("--api-key-env", "Environment variable holding the API key", [](Arguments& a) -> std::string& { return a.backend.api_key_env; });
    text("--fixture", "Recorded responses for the fake backend (tests)", [](Arguments& a) -> std::string& { return a.backend.fixture; });
    number("--queue-size", 1, 256, "Outstanding requests in persistent mode (16)", [](Arguments& a, std::int64_t v) { a.queue_size = static_cast<std::size_t>(v); });
    text("--token-env", "Environment variable holding the server's bearer token", [](Arguments& a) -> std::string& { return a.token_env; });
    flag("--allow-remote", "Permit a non-loopback --http address", [](Arguments& a) { a.allow_remote = true; });
    text("--ready-file", "File that receives the listening address", [](Arguments& a) -> std::string& { return a.ready_file; });
    flag("--secrets-stdin", "Read one JSON line {\"token\",\"api_key\"} from standard input first", [](Arguments& a) { a.secrets_stdin = true; });
    flag("--exit-on-stdin-eof", "Stop the HTTP server when standard input closes", [](Arguments& a) { a.exit_on_stdin_eof = true; });
    constexpr std::int64_t terabyte = 1LL << 40;
    number("--max-input-bytes", 1, terabyte, "Document size limit (512 MiB)", [](Arguments& a, std::int64_t v) { a.limits.input_bytes = v; });
    number("--max-pages", 1, 1000000, "Page limit (1000)", [](Arguments& a, std::int64_t v) { a.limits.pdf_pages = v; });
    number("--max-image-side", 1, 65535, "Image width/height limit (10000)", [](Arguments& a, std::int64_t v) { a.limits.image_side = v; });
    number("--max-image-bytes", 1, terabyte, "Decoded image limit (512 MiB)", [](Arguments& a, std::int64_t v) { a.limits.image_bytes = v; });
    number("--max-output-bytes", 1, terabyte, "Result size limit (256 MiB)", [](Arguments& a, std::int64_t v) { a.limits.output_bytes = v; });
    flag("--accept-license", "Accept the model license for `model fetch`", [](Arguments& a) { a.accept_license = true; });
    flag("--replace", "Let `model fetch` replace a different file", [](Arguments& a) { a.replace = true; });
    flag("--verbose", "Write inference logs to standard error", [](Arguments& a) { a.backend.verbose = true; });
    return all;
}

const std::vector<Option>& options() {
    static const auto all = make_options();
    return all;
}

}  // namespace

Arguments parse_arguments(const std::vector<std::string>& args) {
    Arguments out;
    std::set<std::string> seen;
    bool serve = false, stdio = false, chosen = false;
    const auto choose = [&](Mode mode, const std::string& name) {
        if (chosen) throw invalid(name, "cannot be combined with another command");
        chosen = true;
        out.mode = mode;
    };
    for (const auto& text : args) if (!valid_utf8(text)) throw invalid("argument", "is not valid UTF-8");
    for (std::size_t i = 0; i < args.size(); ++i) {
        std::string name = args[i], value;
        if (name == "model" && i == 0) {
            choose(Mode::Model, name);
            if (args.size() < 2) throw invalid("model", "needs list, fetch, verify or inspect");
            out.model_action = args[++i];
            if (out.model_action != "list" && out.model_action != "fetch" && out.model_action != "verify" && out.model_action != "inspect")
                throw invalid("model", "needs list, fetch, verify or inspect");
            if (out.model_action != "list" && i + 1 < args.size() && args[i + 1].rfind("--", 0) != 0) out.model_id = args[++i];
            continue;
        }
        if (name.rfind("--", 0) != 0) throw invalid(name.substr(0, 100), "is not an option");
        bool inline_value = false;
        const auto equal = name.find('=');
        if (equal != std::string::npos) {
            value = name.substr(equal + 1);
            name.resize(equal);
            inline_value = true;
        }
        if (!seen.insert(name).second) throw invalid(name, "is repeated");
        const auto take = [&]() -> std::string {
            if (inline_value) return value;
            if (i + 1 >= args.size()) throw invalid(name, "needs a value");
            return args[++i];
        };
        const auto bare = [&] { if (inline_value) throw invalid(name, "takes no value"); };
        if (name == "--help") { bare(); choose(Mode::Help, name); continue; }
        if (name == "--version") { bare(); choose(Mode::Version, name); continue; }
        if (name == "--capabilities") { bare(); choose(Mode::Capabilities, name); continue; }
        if (name == "--serve") { bare(); serve = true; choose(Mode::ServeStdio, name); continue; }
        if (name == "--stdio") { bare(); stdio = true; continue; }
        if (name == "--http") { out.http = take(); continue; }
        if (name == "--request") { choose(Mode::Request, name); out.request_file = take(); continue; }
        const auto found = std::find_if(options().begin(), options().end(), [&](const Option& o) { return o.name == name; });
        if (found == options().end()) throw invalid(name.substr(0, 100), "is not an option");
        if (name == "--input") choose(Mode::Input, name);
        if (found->flag) { bare(); found->set(out, ""); }
        else found->set(out, take());
    }
    if (serve) {
        if (stdio == !out.http.empty()) throw invalid("--serve", "needs either --stdio or --http host:port");
        if (!out.http.empty()) { out.mode = Mode::ServeHttp; parse_listen(out.http); }
    } else if (stdio || !out.http.empty()) {
        throw invalid(stdio ? "--stdio" : "--http", "is only used with --serve");
    }
    if (!chosen && !args.empty()) throw invalid("--input", "is required");
    // Document options live in the request itself outside --input mode.
    if (out.mode != Mode::Input)
        for (const char* name : {"--output", "--overwrite", "--task", "--format", "--pages", "--dpi", "--password-env", "--timeout-ms", "--max-tokens", "--retries", "--block-mode", "--region"})
            if (seen.count(name)) throw invalid(name, "is only used with --input");
    if (out.mode != Mode::ServeHttp)
        for (const char* name : {"--token-env", "--allow-remote", "--ready-file", "--exit-on-stdin-eof"})
            if (seen.count(name)) throw invalid(name, "is only used with --http");
    if (out.secrets_stdin && out.mode != Mode::ServeHttp && !(out.mode == Mode::Request && out.request_file == "-"))
        throw invalid("--secrets-stdin", "is only used with --request - or --http");
    if (out.mode == Mode::Input) {
        out.request.output_path = out.output;
        validate_request(out.request);
    }
    return out;
}

std::string usage() {
    std::string out =
        "surya-cli - document OCR with Surya 2.5\n\n"
        "  surya-cli --input FILE [options]          recognize one document\n"
        "  surya-cli --request FILE|-                run one protocol 1 request\n"
        "  surya-cli --serve --stdio                 JSON lines on standard input/output\n"
        "  surya-cli --serve --http 127.0.0.1:8765   local HTTP server (port 0 = any)\n"
        "  surya-cli model list|fetch|verify|inspect [ID]\n"
        "  surya-cli --capabilities | --version | --help\n\nOptions:\n";
    for (const auto& o : options()) {
        std::string left = "  " + o.name + (o.type.empty() ? "" : " " + o.type);
        left += left.size() < 38 ? std::string(38 - left.size(), ' ') : "\n" + std::string(38, ' ');
        out += left + o.help + "\n";
    }
    return out + "\nExit codes: 0 success, 2 arguments, 3 input, 4 model, 5 inference, 6 server, 7 timeout, 8 cancelled, 9 internal\n";
}

json option_catalog() {
    json out = json::array();
    for (const auto& o : options()) out.push_back({{"name", o.name}, {"type", o.type.empty() ? "flag" : o.type}, {"description", o.help}});
    return out;
}

}  // namespace surya
