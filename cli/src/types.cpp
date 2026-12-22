#include "surya/types.hpp"

#include <algorithm>
#include <map>
#include <thread>

#include "embedded.hpp"

namespace surya {

int Error::exit_code() const {
    static const std::map<std::string, int> codes = {
        {"invalid_request", 2},   {"invalid_options", 2},     {"unsupported_task", 2},
        {"unsupported_format", 2}, {"unsupported_input", 3},  {"source_not_found", 3},
        {"source_unreadable", 3}, {"source_too_large", 3},    {"model_missing", 4},
        {"model_mismatch", 4},    {"inference_failed", 5},    {"backend_unavailable", 6},
        {"busy", 6},              {"timeout", 7},             {"cancelled", 8},
        {"internal", 9},
    };
    const auto found = codes.find(code_);
    return found == codes.end() ? 9 : found->second;
}

json Error::to_json() const {
    return json{{"code", code_}, {"message", scrub_utf8(what())}, {"details", details_}};
}

const char* task_name(Task task) {
    switch (task) {
        case Task::Ocr: return "ocr";
        case Task::Layout: return "layout";
        case Task::Block: return "block";
    }
    return "ocr";
}

Task parse_task(const std::string& name) {
    if (name == "ocr") return Task::Ocr;
    if (name == "layout") return Task::Layout;
    if (name == "block") return Task::Block;
    throw Error("unsupported_task", "Task must be ocr, layout or block", {{"task", name}});
}

const std::string& task_prompt(Task task) {
    static const std::string ocr = embedded::prompt_ocr;
    static const std::string layout = embedded::prompt_layout;
    static const std::string block = embedded::prompt_block;
    return task == Task::Ocr ? ocr : task == Task::Layout ? layout : block;
}

std::int64_t CancelToken::remaining_ms(std::int64_t fallback) const {
    const auto deadline = deadline_.load();
    if (deadline == 0) return fallback;
    const Clock::duration left(deadline - Clock::now().time_since_epoch().count());
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(left).count();
    return ms < 1 ? 1 : static_cast<std::int64_t>(ms);
}

void CancelToken::check() const {
    if (cancelled()) throw Error("cancelled", "The request was cancelled");
    if (expired()) throw Error("timeout", "The document deadline expired");
}

void CancelToken::sleep_ms(std::int64_t ms) const {
    const auto until = Clock::now() + std::chrono::milliseconds(ms);
    for (;;) {
        check();
        const auto now = Clock::now();
        if (now >= until) return;
        std::this_thread::sleep_for(
            std::min<Clock::duration>(until - now, std::chrono::milliseconds(20)));
    }
}

namespace {
// Length of the valid UTF-8 sequence at `i`, or 0.
std::size_t sequence_length(const std::string& s, std::size_t i) {
    const auto byte = [&](std::size_t k) { return static_cast<unsigned char>(s[k]); };
    const unsigned first = byte(i);
    if (first < 0x80) return 1;
    std::size_t length = 0;
    std::uint32_t value = 0, minimum = 0;
    if (first >= 0xC2 && first <= 0xDF) { length = 2; value = first & 0x1F; minimum = 0x80; }
    else if (first >= 0xE0 && first <= 0xEF) { length = 3; value = first & 0x0F; minimum = 0x800; }
    else if (first >= 0xF0 && first <= 0xF4) { length = 4; value = first & 0x07; minimum = 0x10000; }
    else return 0;
    if (i + length > s.size()) return 0;
    for (std::size_t k = 1; k < length; ++k) {
        if ((byte(i + k) & 0xC0) != 0x80) return 0;
        value = (value << 6) | (byte(i + k) & 0x3F);
    }
    if (value < minimum || value > 0x10FFFF || (value >= 0xD800 && value <= 0xDFFF)) return 0;
    return length;
}
}  // namespace

bool valid_utf8(const std::string& text) {
    for (std::size_t i = 0; i < text.size();) {
        const auto length = sequence_length(text, i);
        if (!length) return false;
        i += length;
    }
    return true;
}

std::string scrub_utf8(const std::string& text) {
    if (valid_utf8(text)) return text;
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size();) {
        const auto length = sequence_length(text, i);
        if (length) {
            out.append(text, i, length);
            i += length;
        } else {
            out += "\xEF\xBF\xBD";
            ++i;
        }
    }
    return out;
}

void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) cp = 0xFFFD;
    if (cp < 0x80) {
        out += static_cast<char>(cp);
    } else if (cp < 0x800) {
        out += static_cast<char>(0xC0 | (cp >> 6));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        out += static_cast<char>(0xE0 | (cp >> 12));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        out += static_cast<char>(0xF0 | (cp >> 18));
        out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (cp & 0x3F));
    }
}

}  // namespace surya
