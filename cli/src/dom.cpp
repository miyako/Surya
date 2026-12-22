#include "surya/dom.hpp"

#include <algorithm>
#include <cstdint>
#include <unordered_map>

#include "surya/types.hpp"

namespace surya::dom {
namespace {

// Deep nesting is only ever a decoder loop; flattening keeps recursion bounded.
constexpr std::size_t kMaxDepth = 256;

bool space(char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v'; }
bool alpha(char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
char lower(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : c; }

const std::unordered_map<std::string, std::uint32_t>& entities() {
    static const std::unordered_map<std::string, std::uint32_t> table = {
#include "entities.inc"
    };
    return table;
}

struct Tag {
    bool close = false;
    bool self_close = false;
    std::string name;
    std::vector<std::pair<std::string, std::string>> attrs;
    std::size_t end = 0;  // offset after '>'
};

// Parses a tag at html[pos] == '<'. Returns false when it is plain text.
bool read_tag(const std::string& html, std::size_t pos, Tag& tag) {
    std::size_t i = pos + 1;
    const std::size_t n = html.size();
    if (i < n && html[i] == '/') { tag.close = true; ++i; }
    if (i >= n || !alpha(html[i])) return false;
    while (i < n && !space(html[i]) && html[i] != '/' && html[i] != '>') tag.name += lower(html[i++]);
    for (;;) {
        while (i < n && space(html[i])) ++i;
        if (i >= n) return false;  // unterminated: literal text
        if (html[i] == '>') { tag.end = i + 1; return true; }
        if (html[i] == '/') {
            tag.self_close = i + 1 < n && html[i + 1] == '>';
            ++i;
            continue;
        }
        std::string key;
        while (i < n && !space(html[i]) && html[i] != '=' && html[i] != '>' && html[i] != '/')
            key += lower(html[i++]);
        if (key.empty() && i < n && html[i] == '=') { key = "="; ++i; }
        while (i < n && space(html[i])) ++i;
        std::string value;
        if (i < n && html[i] == '=') {
            ++i;
            while (i < n && space(html[i])) ++i;
            if (i < n && (html[i] == '"' || html[i] == '\'')) {
                const char quote = html[i++];
                const auto close = html.find(quote, i);
                if (close == std::string::npos) return false;
                value = html.substr(i, close - i);
                i = close + 1;
            } else {
                while (i < n && !space(html[i]) && html[i] != '>') value += html[i++];
            }
        }
        const auto same = [&](const auto& a) { return a.first == key; };
        value = decode_entities(value);
        const auto found = std::find_if(tag.attrs.begin(), tag.attrs.end(), same);
        if (found == tag.attrs.end()) tag.attrs.emplace_back(key, value);
        else found->second = value;  // the last duplicate wins, as upstream
    }
}

void add_text(Node& parent, const std::string& text) {
    if (text.empty()) return;
    if (!parent.children.empty() && parent.children.back()->kind == Node::Kind::Text) {
        parent.children.back()->text += text;
        return;
    }
    auto node = std::make_unique<Node>();
    node->kind = Node::Kind::Text;
    node->text = text;
    parent.children.push_back(std::move(node));
}

void write(const Node& node, std::string& out) {
    if (node.kind == Node::Kind::Text) {
        out += escape_text(node.text);
        return;
    }
    if (!node.name.empty()) {
        out += '<' + node.name;
        for (const auto& [key, value] : node.attrs) out += ' ' + key + "=\"" + escape_attribute(value) + '"';
        if (is_void(node.name)) { out += "/>"; return; }
        out += '>';
    }
    for (const auto& child : node.children) write(*child, out);
    if (!node.name.empty()) out += "</" + node.name + '>';
}

}  // namespace

const std::string* Node::attr(const std::string& key) const {
    for (const auto& pair : attrs)
        if (pair.first == key) return &pair.second;
    return nullptr;
}

void Node::set_attr(const std::string& key, const std::string& value) {
    for (auto& pair : attrs)
        if (pair.first == key) { pair.second = value; return; }
    attrs.emplace_back(key, value);
}

void Node::remove_attr(const std::string& key) {
    attrs.erase(std::remove_if(attrs.begin(), attrs.end(), [&](const auto& a) { return a.first == key; }),
                attrs.end());
}

bool is_void(const std::string& name) {
    static const char* const names[] = {"area", "base", "br", "col", "embed", "hr", "img",
                                        "input", "link", "meta", "param", "source", "track", "wbr"};
    return std::any_of(std::begin(names), std::end(names), [&](const char* n) { return name == n; });
}

std::unique_ptr<Node> parse(const std::string& html) {
    auto root = std::make_unique<Node>();
    std::vector<Node*> stack{root.get()};
    std::size_t text_start = 0, i = 0;
    const auto flush = [&](std::size_t end) {
        if (end > text_start) add_text(*stack.back(), decode_entities(html.substr(text_start, end - text_start)));
    };
    while (i < html.size()) {
        if (html[i] != '<') { ++i; continue; }
        if (html.compare(i, 2, "<!") == 0 || html.compare(i, 2, "<?") == 0) {
            const bool comment = html.compare(i, 4, "<!--") == 0;
            const auto end = html.find(comment ? "-->" : ">", i + (comment ? 4 : 2));
            flush(i);
            i = text_start = end == std::string::npos ? html.size() : end + (comment ? 3 : 1);
            continue;
        }
        Tag tag;
        if (!read_tag(html, i, tag)) { ++i; continue; }
        flush(i);
        i = text_start = tag.end;
        if (tag.close) {
            for (std::size_t k = stack.size(); k-- > 1;) {
                if (stack[k]->name == tag.name) { stack.resize(k); break; }
            }
            continue;
        }
        if (tag.name == "script" || tag.name == "style") {
            // Raw text: its content is never markup.
            const std::string close = "</" + tag.name;
            std::size_t end = i;
            for (;; ++end) {
                end = html.find("</", end);
                if (end == std::string::npos) { end = html.size(); break; }
                bool match = end + close.size() <= html.size();
                for (std::size_t k = 0; match && k < close.size(); ++k) match = lower(html[end + k]) == close[k];
                if (match) break;
            }
            auto node = std::make_unique<Node>();
            node->name = tag.name;
            add_text(*node, html.substr(i, end - i));
            stack.back()->children.push_back(std::move(node));
            const auto after = html.find('>', end);
            i = text_start = after == std::string::npos ? html.size() : after + 1;
            continue;
        }
        auto node = std::make_unique<Node>();
        node->name = tag.name;
        node->attrs = std::move(tag.attrs);
        Node* raw = node.get();
        stack.back()->children.push_back(std::move(node));
        if (!is_void(raw->name) && !tag.self_close && stack.size() < kMaxDepth) stack.push_back(raw);
    }
    flush(html.size());
    return root;
}

std::string serialize(const Node& node) {
    std::string out;
    write(node, out);
    return out;
}

std::string serialize_children(const Node& node) {
    std::string out;
    for (const auto& child : node.children) write(*child, out);
    return out;
}

void walk(Node& node, const std::function<void(Node&)>& visit) {
    for (auto& child : node.children) {
        visit(*child);
        walk(*child, visit);
    }
}

std::string escape_text(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        if (c == '&') out += "&amp;";
        else if (c == '<') out += "&lt;";
        else if (c == '>') out += "&gt;";
        else out += c;
    }
    return out;
}

std::string escape_attribute(const std::string& text) {
    std::string out;
    for (char c : escape_text(text)) {
        if (c == '"') out += "&quot;";
        else out += c;
    }
    return out;
}

std::string decode_entities(const std::string& text) {
    if (text.find('&') == std::string::npos) return text;
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        if (text[i] != '&') { out += text[i++]; continue; }
        const auto semicolon = text.find(';', i);
        if (semicolon != std::string::npos && semicolon - i <= 12 && semicolon > i + 1) {
            const std::string name = text.substr(i + 1, semicolon - i - 1);
            if (name[0] == '#') {
                const bool hex = name.size() > 2 && (name[1] == 'x' || name[1] == 'X');
                std::uint32_t value = 0;
                bool ok = name.size() > (hex ? 2u : 1u);
                for (std::size_t k = hex ? 2 : 1; ok && k < name.size(); ++k) {
                    const char c = lower(name[k]);
                    int digit = c >= '0' && c <= '9' ? c - '0' : hex && c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
                    if (digit < 0) ok = false;
                    else if (value <= 0x10FFFF) value = value * (hex ? 16 : 10) + static_cast<std::uint32_t>(digit);
                }
                if (ok) { append_utf8(out, value); i = semicolon + 1; continue; }
            } else {
                const auto found = entities().find(name);
                if (found != entities().end()) { append_utf8(out, found->second); i = semicolon + 1; continue; }
            }
        }
        out += text[i++];
    }
    return out;
}

}  // namespace surya::dom
