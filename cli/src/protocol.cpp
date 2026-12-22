#include "surya/protocol.hpp"

#include <algorithm>
#include <initializer_list>

#include "surya/files.hpp"
#include "surya/render.hpp"

namespace surya {
namespace {

Error invalid(const std::string& field, const std::string& why) { return Error("invalid_request", why, {{"field", field}}); }

const json& object(const json& parent, const char* key) {
    static const json empty = json::object();
    if (!parent.contains(key)) return empty;
    if (!parent[key].is_object()) throw invalid(key, std::string(key) + " must be an object");
    return parent[key];
}

void only(const json& value, const std::string& prefix, std::initializer_list<const char*> allowed) {
    for (const auto& item : value.items())
        if (std::none_of(allowed.begin(), allowed.end(), [&](const char* name) { return item.key() == name; }))
            throw invalid(prefix + scrub_utf8(item.key()).substr(0, 100), "Unknown field");
}

template <typename Out>
void integer(const json& from, const std::string& prefix, const char* key, std::int64_t low, std::int64_t high, Out& out) {
    if (!from.contains(key)) return;
    const auto& v = from[key];
    // 4D sends every number as a real: accept 192.0 but not 192.5.
    const double number = v.is_number() ? v.get<double>() : 0;
    if (!v.is_number() || number != static_cast<double>(static_cast<std::int64_t>(std::clamp(number, -9e15, 9e15))) ||
        number < static_cast<double>(low) || number > static_cast<double>(high))
        throw invalid(prefix + key, std::string(key) + " must be a whole number from " + std::to_string(low) + " to " + std::to_string(high));
    out = static_cast<Out>(number);
}

void text(const json& from, const std::string& prefix, const char* key, std::string& out, std::size_t limit = 32768) {
    if (!from.contains(key)) return;
    if (!from[key].is_string()) throw invalid(prefix + key, std::string(key) + " must be text");
    out = from[key].get<std::string>();
    if (out.size() > limit) throw invalid(prefix + key, std::string(key) + " is too long");
    if (out.find('\0') != std::string::npos) throw invalid(prefix + key, std::string(key) + " contains a null character");
}

void boolean(const json& from, const std::string& prefix, const char* key, bool& out) {
    if (!from.contains(key)) return;
    if (!from[key].is_boolean()) throw invalid(prefix + key, std::string(key) + " must be true or false");
    out = from[key].get<bool>();
}

}  // namespace

json request_id(const json& body) {
    if (body.is_object() && body.contains("id") && body["id"].is_string() && body["id"].get_ref<const std::string&>().size() <= 256) return body["id"];
    return nullptr;
}

void validate_request(const Request& r) {
    if (r.source_path.empty()) throw invalid("source.path", "A source path is required");
    if (r.format != "json" && r.format != "text" && r.format != "html" && r.format != "markdown")
        throw Error("unsupported_format", "Format must be json, text, html or markdown", {{"field", "output.format"}, {"format", r.format}});
    if (r.options.region && r.options.task != Task::Block) throw invalid("options.region", "A region is only used by the block task");
    if (r.options.block_mode && r.options.task != Task::Ocr) throw invalid("options.block_mode", "Block mode is only used by the ocr task");
    if (r.options.region) {
        const auto& b = *r.options.region;
        if (!(b.x0 >= 0 && b.y0 >= 0 && b.x1 > b.x0 && b.y1 > b.y0 && b.x1 <= 1e6 && b.y1 <= 1e6))
            throw invalid("options.region", "The region must be [x0, y0, x1, y1] in page pixels");
    }
}

Request parse_request(const json& body) {
    if (!body.is_object()) throw invalid("", "The request must be a JSON object");
    only(body, "", {"protocol", "id", "task", "source", "options", "output"});
    Request r;
    if (!body.contains("protocol") || !body["protocol"].is_number() || body["protocol"].get<double>() != kProtocol) throw invalid("protocol", "protocol must be 1");
    if (body.contains("id")) {
        r.id = request_id(body);
        if (r.id.is_null() && !body["id"].is_null()) throw invalid("id", "id must be text of at most 256 bytes");
    }
    std::string task = "ocr";
    text(body, "", "task", task, 100);
    r.options.task = parse_task(task);
    const auto& source = object(body, "source");
    only(source, "source.", {"path"});
    text(source, "source.", "path", r.source_path);
    const auto& o = object(body, "options");
    const std::string p = "options.";
    only(o, p, {"timeout_ms", "pages", "dpi", "password", "max_tokens", "retries", "block_mode", "region"});
    integer(o, p, "timeout_ms", 1, 86400000, r.timeout_ms);
    text(o, p, "pages", r.options.pages);
    integer(o, p, "dpi", 36, 1200, r.options.dpi);
    text(o, p, "password", r.options.password, 1024);
    integer(o, p, "max_tokens", 0, 262144, r.options.max_tokens);
    integer(o, p, "retries", 0, 10, r.options.retries);
    boolean(o, p, "block_mode", r.options.block_mode);
    if (o.contains("region") && !o["region"].is_null()) {
        const auto& v = o["region"];
        if (!v.is_array() || v.size() != 4 || !std::all_of(v.begin(), v.end(), [](const json& n) { return n.is_number(); }))
            throw invalid("options.region", "The region must be [x0, y0, x1, y1] in page pixels");
        r.options.region = Box{v[0].get<double>(), v[1].get<double>(), v[2].get<double>(), v[3].get<double>()};
    }
    const auto& output = object(body, "output");
    only(output, "output.", {"format", "path", "overwrite"});
    text(output, "output.", "format", r.format, 100);
    text(output, "output.", "path", r.output_path);
    boolean(output, "output.", "overwrite", r.overwrite);
    validate_request(r);
    return r;
}

Request parse_request_text(const std::string& text) {
    const auto body = json::parse(text, nullptr, false);
    if (body.is_discarded()) throw invalid("", "The request is not valid UTF-8 JSON");
    return parse_request(body);
}

json run_request(InferenceBackend& backend, const Request& r, const Limits& limits, CancelToken& cancel, const ProgressCallback& progress) {
    cancel.set_timeout_ms(r.timeout_ms);
    cancel.check();
    if (!r.output_path.empty() && !r.overwrite) {  // fail before minutes of work
        std::error_code ec;
        if (std::filesystem::exists(to_path(r.output_path), ec))
            throw Error("invalid_request", "The output file already exists", {{"field", "output.path"}, {"path", r.output_path}, {"reason", "exists"}});
    }
    auto document = process_document(backend, read_source(r.source_path, limits.input_bytes), r.options, limits, cancel, progress);
    if (r.format == "json" && r.output_path.empty()) return document;
    std::string content = r.format == "json" ? document.dump(2) + "\n" : render_document(document, r.format);
    if (static_cast<std::int64_t>(content.size()) > limits.output_bytes)
        throw Error("source_too_large", "The result exceeds the configured output limit", {{"limit", limits.output_bytes}});
    json value = {{"schema", "surya.output"}, {"schema_version", "1.0"}, {"format", r.format}, {"page_count", document["page_count"]},
                  {"complete", document["complete"]}, {"warnings", document["warnings"]}, {"timing_ms", document["timing_ms"]}};
    if (r.output_path.empty()) {
        value["content"] = std::move(content);
    } else {
        cancel.check();
        write_atomic(r.output_path, content, r.overwrite);
        value["path"] = r.output_path;
        value["bytes"] = content.size();
    }
    return value;
}

json success(const json& id, json value) { return {{"protocol", kProtocol}, {"id", id}, {"ok", true}, {"value", std::move(value)}}; }
json failure(const json& id, const Error& error) { return {{"protocol", kProtocol}, {"id", id}, {"ok", false}, {"error", error.to_json()}}; }
std::string dump(const json& value) { return value.dump(-1, ' ', false, json::error_handler_t::replace); }

}  // namespace surya
