// Port of surya/inference/compact.py decode(): special-token block headers and
// omitted </td></th></tr> back to canonical div/table HTML.
#include <algorithm>
#include <array>
#include <optional>

#include "surya/dom.hpp"
#include "surya/parser.hpp"

namespace surya {
namespace {

const std::array<const char*, 20> kLabels = {
    "Caption", "Footnote", "Equation-Block", "List-Group", "Page-Header", "Page-Footer", "Image",
    "Section-Header", "Table", "Text", "Complex-Block", "Code-Block", "Form", "Table-Of-Contents",
    "Figure", "Chemical-Block", "Diagram", "Bibliography", "Blank-Page", "Picture"};
const std::array<const char*, 16> kAttrOrder = {
    "type", "checked", "value", "colspan", "rowspan", "data-cs", "data-rs", "data-kind",
    "display", "class", "align", "style", "border", "href", "alt", "text"};

bool space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
bool alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
bool digit(char c) { return c >= '0' && c <= '9'; }
bool compact_void(const std::string& n) { return n == "br" || n == "hr" || n == "img" || n == "input"; }
bool omits_end(const std::string& n) { return n == "td" || n == "th" || n == "tr"; }
std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

// Reads "<|name|>" at pos; returns the name and advances pos.
std::optional<std::string> marker(const std::string& s, std::size_t& pos) {
    if (s.compare(pos, 2, "<|") != 0) return std::nullopt;
    const auto end = s.find("|>", pos + 2);
    if (end == std::string::npos || end - pos > 24) return std::nullopt;
    auto name = s.substr(pos + 2, end - pos - 2);
    pos = end + 2;
    return name;
}

struct Token {
    enum class Kind { Header, Box, Tag } kind = Kind::Tag;
    std::string label, bbox;                    // Header / Box
    bool close = false, self_close = false;     // Tag
    std::string name, attrs, raw;
    std::size_t end = 0;
};

bool read_header(const std::string& s, std::size_t pos, Token& token) {
    std::size_t p = pos;
    const auto label = marker(s, p);
    if (!label) return false;
    const bool box = *label == "box";
    if (!box && std::none_of(kLabels.begin(), kLabels.end(), [&](const char* l) { return *label == l; }))
        return false;
    std::string coords;
    for (int k = 0; k < 4; ++k) {
        const auto value = marker(s, p);
        if (!value || value->empty() || value->size() > 4 || !std::all_of(value->begin(), value->end(), digit))
            return false;
        coords += (k ? " " : "") + std::to_string(std::stoi(*value));
    }
    token.kind = box ? Token::Kind::Box : Token::Kind::Header;
    token.label = *label;
    token.bbox = coords;
    token.end = p;
    return true;
}

// <(/?)([a-zA-Z][a-zA-Z0-9-]*)((?:\s+[^<>]*?)?)\s*(/?)>
bool read_tag(const std::string& s, std::size_t pos, Token& token) {
    std::size_t p = pos + 1;
    token = Token{};
    if (p < s.size() && s[p] == '/') { token.close = true; ++p; }
    if (p >= s.size() || !alpha(s[p])) return false;
    const std::size_t name_start = p;
    while (p < s.size() && (alpha(s[p]) || digit(s[p]) || s[p] == '-')) ++p;
    token.name = lower(s.substr(name_start, p - name_start));
    const auto end = s.find_first_of("<>", p);
    if (end == std::string::npos || s[end] != '>') return false;
    std::string inner = s.substr(p, end - p);
    if (inner == "/") {
        token.self_close = true;
        inner.clear();
    } else if (!inner.empty()) {
        if (!space(inner[0])) return false;
        if (inner.back() == '/') { token.self_close = true; inner.pop_back(); }
        while (!inner.empty() && space(inner.back())) inner.pop_back();
    }
    token.attrs = inner;
    token.raw = s.substr(pos, end + 1 - pos);
    token.end = end + 1;
    return true;
}

struct Attribute { std::string name; std::optional<std::string> value; };

std::vector<Attribute> read_attrs(const std::string& s) {
    std::vector<Attribute> out;
    const auto start = [](char c) { return alpha(c) || c == '_' || c == ':'; };
    const auto body = [&](char c) { return start(c) || digit(c) || c == '-' || c == '.'; };
    for (std::size_t i = 0; i < s.size();) {
        if (!start(s[i])) { ++i; continue; }
        Attribute attribute;
        while (i < s.size() && body(s[i])) attribute.name += s[i++];
        attribute.name = lower(attribute.name);
        std::size_t p = i;
        while (p < s.size() && space(s[p])) ++p;
        if (p < s.size() && s[p] == '=') {
            ++p;
            while (p < s.size() && space(s[p])) ++p;
            if (p < s.size() && (s[p] == '"' || s[p] == '\'')) {
                const auto close = s.find(s[p], p + 1);
                if (close != std::string::npos) {
                    attribute.value = s.substr(p + 1, close - p - 1);
                    i = close + 1;
                }
            } else {
                const auto stop = s.find_first_of(" \t\n\r\f\v\"'=<>`", p);
                const auto last = stop == std::string::npos ? s.size() : stop;
                if (last > p) { attribute.value = s.substr(p, last - p); i = last; }
            }
        }
        out.push_back(std::move(attribute));
    }
    return out;
}

std::string canonical_tag(const std::string& name, const std::string& attrs, bool self_close) {
    auto list = read_attrs(attrs);
    const auto rank = [](const std::string& n) {
        const auto found = std::find_if(kAttrOrder.begin(), kAttrOrder.end(), [&](const char* a) { return n == a; });
        return static_cast<std::size_t>(found - kAttrOrder.begin());
    };
    std::stable_sort(list.begin(), list.end(), [&](const Attribute& a, const Attribute& b) {
        const auto ra = rank(a.name), rb = rank(b.name);
        return ra != rb ? ra < rb : ra == kAttrOrder.size() && a.name < b.name;
    });
    std::string out = "<" + name;
    for (const auto& a : list) {
        out += ' ' + a.name;
        if (a.name == "checked") continue;
        out += "=\"";
        for (char c : a.value.value_or("")) {
            if (c == '"') out += "&quot;";
            else out += c;
        }
        out += '"';
    }
    return out + (compact_void(name) || self_close ? "/>" : ">");
}

}  // namespace

std::string decode_compact(const std::string& text) {
    std::string out;
    std::vector<std::string> stack;
    bool in_block = false;
    std::optional<std::string> pending_box;

    const auto pop_close = [&] { out += "</" + stack.back() + ">"; stack.pop_back(); };
    const auto close_cells = [&](std::initializer_list<const char*> upto) {
        while (!stack.empty() && omits_end(stack.back()) &&
               std::none_of(upto.begin(), upto.end(), [&](const char* u) { return stack.back() == u; }))
            pop_close();
    };
    const auto close_block = [&] {
        if (!in_block) return;
        close_cells({});
        if (!stack.empty() && stack.back() == "div") stack.pop_back();
        out += "</div>";
        in_block = false;
    };

    std::size_t pos = 0;
    for (std::size_t i = 0; i < text.size();) {
        Token token;
        if (text[i] != '<' || !(read_header(text, i, token) || read_tag(text, i, token))) { ++i; continue; }
        out.append(text, pos, i - pos);
        pos = i = token.end;
        if (token.kind == Token::Kind::Box) { pending_box = token.bbox; continue; }
        if (token.kind == Token::Kind::Header) {
            pending_box.reset();
            close_block();
            if (!out.empty() && out.back() != '\n') out += '\n';
            out += "<div data-bbox=\"" + token.bbox + "\" data-label=\"" + token.label + "\">";
            stack.assign(1, "div");
            in_block = true;
            continue;
        }
        const std::string& name = token.name;
        std::string piece = token.raw;
        if (pending_box && !token.close)
            piece = canonical_tag(name, token.attrs + " data-bbox=\"" + *pending_box + "\"", token.self_close);
        pending_box.reset();
        if (!token.close) {
            if (name == "td" || name == "th") {
                if (!stack.empty() && (stack.back() == "td" || stack.back() == "th")) pop_close();
            } else if (name == "tr" || name == "thead" || name == "tbody") {
                close_cells({});
            }
            out += piece;
            if (!compact_void(name) && !token.self_close) stack.push_back(name);
            continue;
        }
        if (name == "table" || name == "thead" || name == "tbody") close_cells({});
        if (name == "div" && in_block && stack.size() == 1 && stack[0] == "div") { close_block(); continue; }
        if (std::find(stack.begin(), stack.end(), name) != stack.end()) {
            while (stack.back() != name) {
                if (omits_end(stack.back())) pop_close();
                else stack.pop_back();
            }
            stack.pop_back();
        }
        out += piece;
    }
    out.append(text, pos, std::string::npos);
    close_block();
    return out;
}

}  // namespace surya
