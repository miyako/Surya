#include "surya/parser.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>

#include "surya/dom.hpp"
#include "surya/sanitize.hpp"

namespace surya {
namespace {

const char* const kSpace = " \t\r\n\f\v";

bool space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }

std::string trim(const std::string& s) {
    const auto begin = s.find_first_not_of(kSpace);
    if (begin == std::string::npos) return {};
    return s.substr(begin, s.find_last_not_of(kSpace) - begin + 1);
}

std::string strip_fences(const std::string& text) {
    std::string cleaned = trim(text);
    if (cleaned.rfind("```", 0) != 0) return cleaned;
    std::size_t i = 3;
    while (i < cleaned.size() && alpha(cleaned[i])) ++i;
    if (i < cleaned.size() && cleaned[i] == '\n') cleaned.erase(0, i + 1);
    if (cleaned.size() >= 4 && cleaned.compare(cleaned.size() - 4, 4, "\n```") == 0) cleaned.resize(cleaned.size() - 4);
    return cleaned;
}

// Four numbers separated by whitespace; layout JSON may also use commas or <|n|>.
bool read_box(const std::string& text, Box& box, bool separators) {
    std::string cleaned = separators ? "" : text;
    for (std::size_t i = 0; separators && i < text.size();) {
        if (text.compare(i, 2, "<|") == 0) {
            const auto end = text.find("|>", i);
            if (end != std::string::npos && end > i + 2 &&
                std::all_of(text.begin() + static_cast<long>(i) + 2, text.begin() + static_cast<long>(end), digit)) {
                cleaned += ' ' + text.substr(i + 2, end - i - 2) + ' ';
                i = end + 2;
                continue;
            }
        }
        cleaned += text[i] == ',' ? ' ' : text[i];
        ++i;
    }
    double values[4];
    int count = 0;
    std::size_t i = 0;
    for (;;) {
        i = cleaned.find_first_not_of(kSpace, i);
        if (i == std::string::npos) break;
        const auto stop = std::min(cleaned.find_first_of(kSpace, i), cleaned.size());
        const auto part = cleaned.substr(i, stop - i);
        if (count == 4 || part.find_first_not_of("0123456789.-+eE") != std::string::npos) return false;
        try {
            std::size_t used = 0;
            values[count] = std::stod(part, &used);
            if (used != part.size() || !std::isfinite(values[count])) return false;
        } catch (const std::exception&) {
            return false;
        }
        ++count;
        i = stop;
    }
    if (count != 4) return false;
    box = {values[0], values[1], values[2], values[3]};
    return true;
}

bool read_box(const json& value, Box& box) {
    if (value.is_string()) return read_box(value.get<std::string>(), box, true);
    if (!value.is_array() || value.size() != 4) return false;
    double v[4];
    for (std::size_t k = 0; k < 4; ++k) {
        if (!value[k].is_number()) return false;
        v[k] = value[k].get<double>();
    }
    box = {v[0], v[1], v[2], v[3]};
    return true;
}

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

// Occurrences of <tag or </tag in lowercased html, with the upstream boundary rule.
int count_tag(const std::string& html, const std::string& tag, bool close) {
    const std::string needle = (close ? "</" : "<") + tag;
    int total = 0;
    for (std::size_t p = html.find(needle); p != std::string::npos; p = html.find(needle, p + 1)) {
        std::size_t q = p + needle.size();
        if (close) {
            while (q < html.size() && space(html[q])) ++q;
            total += q < html.size() && html[q] == '>';
        } else {
            total += q < html.size() && (space(html[q]) || html[q] == '>' || html[q] == '/');
        }
    }
    return total;
}

// A compact block header cut off at the end of the output.
bool partial_header(const std::string& s) {
    const auto last = s.rfind("<|");
    if (last != std::string::npos && s.find_first_of("<>|", last + 2) == std::string::npos) return true;
    std::size_t end = s.size();
    for (int coords = 0; coords <= 3; ++coords) {
        if (end < 5 || s.compare(end - 2, 2, "|>") != 0) return false;
        const auto open = s.rfind("<|", end - 2);
        if (open == std::string::npos) return false;
        const auto body = s.substr(open + 2, end - open - 4);
        if (body.empty()) return false;
        if (std::all_of(body.begin(), body.end(), [](char c) { return alpha(c) || c == '-'; })) return true;
        if (body.size() > 4 || !std::all_of(body.begin(), body.end(), digit)) return false;
        end = open;
    }
    return false;
}

std::string restore_html(std::string html) {
    const auto low = lower(html);
    int opens = 0, closes = 0;
    for (const char* tag : {"td", "th", "tr"}) {
        opens += count_tag(low, tag, false);
        closes += count_tag(low, tag, true);
    }
    if (html.find("<|") != std::string::npos || opens > closes) html = decode_compact(html);
    if (html.find("data-kind") != std::string::npos) html = convert_merged_cells(html);
    return html;
}

}  // namespace

std::string strip_end_marker(const std::string& text) {
    const auto end = text.find_last_not_of(kSpace);
    const std::string stripped = end == std::string::npos ? "" : text.substr(0, end + 1);
    for (const std::string marker : {"<|im_end!>", "<|im_end|>", "<|endoftext|>"}) {
        if (stripped.size() >= marker.size() &&
            stripped.compare(stripped.size() - marker.size(), marker.size(), marker) == 0) {
            const auto body = stripped.substr(0, stripped.size() - marker.size());
            const auto last = body.find_last_not_of(kSpace);
            return last == std::string::npos ? "" : body.substr(0, last + 1);
        }
    }
    return text;
}

std::vector<ParsedLayoutBlock> parse_layout(const std::string& text) {
    const auto cleaned = strip_fences(text);
    const auto begin = cleaned.find('[');
    const auto end = cleaned.rfind(']');
    if (begin == std::string::npos || end == std::string::npos || end < begin)
        throw Error("inference_failed", "The layout response has no JSON array", {{"stage", "layout"}});
    const auto raw = json::parse(cleaned.substr(begin, end - begin + 1), nullptr, false);
    if (!raw.is_array())
        throw Error("inference_failed", "The layout response is not valid JSON", {{"stage", "layout"}});
    std::vector<ParsedLayoutBlock> out;
    for (const auto& item : raw) {
        ParsedLayoutBlock block;
        if (!item.is_object()) throw Error("inference_failed", "The layout response is not a list of blocks", {{"stage", "layout"}});
        if (!item.contains("bbox") || !read_box(item["bbox"], block.bbox)) continue;
        block.label = "block";
        if (item.contains("label"))
            block.label = item["label"].is_string() ? item["label"].get<std::string>() : item["label"].dump();
        if (item.contains("count")) {
            const auto& count = item["count"];
            double value = 0;
            if (count.is_number()) value = count.get<double>();
            else if (count.is_string()) {
                const auto digits = trim(count.get<std::string>());
                if (!digits.empty() && digits.size() < 10 && std::all_of(digits.begin(), digits.end(), digit))
                    value = std::stod(digits);
            }
            block.count = static_cast<int>(std::clamp(value, 0.0, 1e6));
        }
        out.push_back(std::move(block));
    }
    return out;
}

bool html_looks_truncated(const std::string& html) {
    const auto low = lower(html);
    for (const char* tag : {"div", "table", "math", "pre", "code", "p", "h1", "h2", "h3", "h4", "h5", "ul", "ol", "li"})
        if (count_tag(low, tag, false) > count_tag(low, tag, true)) return true;
    const auto open = html.rfind('<');
    if (open != std::string::npos && html.find('>', open) == std::string::npos) return true;
    return partial_header(html);
}

std::vector<ParsedPageBlock> parse_full_page(const std::string& text) {
    std::string cleaned = strip_fences(text);
    const bool partial = partial_header(cleaned);
    if (cleaned.find("<|") != std::string::npos) cleaned = decode_compact(cleaned);
    if (cleaned.find("data-kind") != std::string::npos) cleaned = convert_merged_cells(cleaned);
    std::vector<ParsedPageBlock> out;
    const auto root = dom::parse(cleaned);
    for (const auto& div : root->children) {
        if (!div->is("div")) continue;
        const auto* label = div->attr("data-label");
        const auto* bbox = div->attr("data-bbox");
        ParsedPageBlock block;
        if (!label || label->empty() || !bbox || !read_box(*bbox, block.bbox, false)) continue;
        block.label = *label;
        block.html = trim(sanitize_html(dom::serialize_children(*div)));
        out.push_back(std::move(block));
    }
    if (!out.empty() && (partial || html_looks_truncated(cleaned))) out.back().truncated = true;
    return out;
}

std::string clean_block_html(const std::string& raw) {
    std::string html = restore_html(trim(strip_fences(raw)));
    // A block response is one region: unwrap a page-style wrapper if the model adds one.
    return trim(sanitize_html(html));
}

bool detect_repeat(const std::string& full, std::size_t cut_from_end) {
    // Upstream counts characters; work on code points so CJK text behaves the same.
    std::u32string text;
    text.reserve(full.size());
    for (std::size_t i = 0; i < full.size();) {
        const unsigned char c = static_cast<unsigned char>(full[i]);
        const std::size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
        char32_t cp = 0;
        for (std::size_t k = 0; k < n && i + k < full.size(); ++k) cp = (cp << 8) | static_cast<unsigned char>(full[i + k]);
        text += cp;
        i += n;
    }
    if (cut_from_end) text.resize(text.size() > cut_from_end ? text.size() - cut_from_end : 0);
    if (text.empty()) return false;
    for (std::size_t length = 1; length <= 250 && length <= text.size(); ++length) {
        const int limit = static_cast<int>(4 * (1 + 3.0 / static_cast<double>(length)));
        const std::size_t tail = text.size() - length;
        int repeats = 1;
        for (std::size_t end = tail; end >= length; end -= length) {
            if (text.compare(end - length, length, text, tail, length) != 0) break;
            if (++repeats > limit) return true;
        }
    }
    return false;
}

bool in_repeat_loop(const std::string& text) {
    // Early exit while decoding: 3000 bytes of exact periodic output, far beyond
    // what an empty table row or a rule of dots produces.
    constexpr std::size_t window = 3000;
    if (text.size() < window + 600) return false;
    const char* end = text.data() + text.size();
    for (std::size_t period = 1; period <= 600; ++period) {
        const char* start = end - window;
        if (std::equal(start, end, start - period)) return true;
    }
    return false;
}

int block_token_budget(int count, int ceiling) { return std::min(std::max(count + 100, 64), ceiling); }

std::string canonical_label(const std::string& raw) {
    static const std::map<std::string, std::string> labels = {
        {"Equation-Block", "Equation"},   {"List-Group", "ListGroup"},
        {"Page-Header", "PageHeader"},    {"Page-Footer", "PageFooter"},
        {"Image", "Picture"},             {"Section-Header", "SectionHeader"},
        {"Complex-Block", "Figure"},      {"Code-Block", "Code"},
        {"Table-Of-Contents", "TableOfContents"}, {"Chemical-Block", "ChemicalBlock"},
        {"Blank-Page", "BlankPage"}};
    const auto found = labels.find(raw);
    return found == labels.end() ? raw : found->second;
}

bool is_text_label(const std::string& label) {
    static const std::set<std::string> labels = {"Text", "SectionHeader", "PageHeader", "PageFooter",
                                                 "Caption", "Footnote", "Code", "Bibliography"};
    return labels.count(label) != 0;
}

bool is_skipped_label(const std::string& label) {
    // Canonical forms of upstream SKIP_OCR_LABELS {Figure, Image, Diagram, Blank-Page}.
    return label == "Figure" || label == "Picture" || label == "Diagram" || label == "BlankPage";
}

}  // namespace surya
