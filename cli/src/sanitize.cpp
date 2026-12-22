#include "surya/sanitize.hpp"

#include <algorithm>
#include <set>

#include "surya/dom.hpp"

namespace surya {
namespace {

const std::set<std::string> kTags = {
    "math", "br", "i", "b", "u", "del", "sup", "sub", "table", "tr", "td", "p", "th", "div", "pre",
    "h1", "h2", "h3", "h4", "h5", "h6", "ul", "ol", "li", "input", "a", "span", "img", "hr", "tbody",
    "tfoot", "small", "caption", "strong", "em", "s", "thead", "big", "code", "chem", "blockquote"};
const std::set<std::string> kRemoved = {
    "script", "style", "iframe", "object", "embed", "applet", "noscript", "template", "svg", "link",
    "meta", "base", "frame", "frameset", "audio", "video", "source", "track", "portal"};
const std::set<std::string> kAttributes = {
    "class", "colspan", "rowspan", "display", "checked", "type", "border", "value", "style", "href",
    "alt", "align"};
const std::set<std::string> kStyles = {
    "text-align", "vertical-align", "font-weight", "font-style", "text-decoration", "width", "height",
    "color", "background-color", "border", "border-collapse", "padding", "white-space"};

std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}

std::string trim(const std::string& s) {
    const auto begin = s.find_first_not_of(" \t\r\n\f");
    if (begin == std::string::npos) return {};
    return s.substr(begin, s.find_last_not_of(" \t\r\n\f") - begin + 1);
}

// Only http(s), mailto and scheme-less references survive. Control characters
// and whitespace are removed first because browsers ignore them in schemes.
bool safe_url(const std::string& value) {
    std::string url;
    for (char c : value)
        if (static_cast<unsigned char>(c) > 0x20 && c != 0x7f) url += c;
    url = lower(url);
    if (url.rfind("//", 0) == 0 || url.find('\\') != std::string::npos) return false;
    const auto colon = url.find(':');
    if (colon == std::string::npos || url.find_first_of("/?#") < colon) return true;
    const auto scheme = url.substr(0, colon);
    return scheme == "http" || scheme == "https" || scheme == "mailto";
}

std::string safe_style(const std::string& value) {
    std::string out;
    std::size_t start = 0;
    while (start <= value.size()) {
        const auto end = std::min(value.find(';', start), value.size());
        const auto declaration = value.substr(start, end - start);
        start = end + 1;
        const auto colon = declaration.find(':');
        if (colon == std::string::npos) continue;
        const auto name = lower(trim(declaration.substr(0, colon)));
        const auto body = trim(declaration.substr(colon + 1));
        const bool plain = !body.empty() && std::all_of(body.begin(), body.end(), [](char c) {
            return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   c == ' ' || c == '#' || c == '%' || c == '.' || c == '-' || c == ',';
        });
        if (kStyles.count(name) && plain) out += (out.empty() ? "" : "; ") + name + ": " + body;
    }
    return out;
}

void clean(dom::Node& parent) {
    std::vector<std::unique_ptr<dom::Node>> kept;
    for (auto& child : parent.children) {
        if (child->kind == dom::Node::Kind::Text) {
            kept.push_back(std::move(child));
            continue;
        }
        if (kRemoved.count(child->name)) continue;
        clean(*child);
        if (!kTags.count(child->name)) {
            for (auto& inner : child->children) kept.push_back(std::move(inner));
            continue;
        }
        std::vector<std::pair<std::string, std::string>> attrs;
        for (auto& [name, value] : child->attrs) {
            if (!kAttributes.count(name)) continue;
            if (name == "href" && !safe_url(value)) continue;
            if (name == "style") {
                value = safe_style(value);
                if (value.empty()) continue;
            }
            if (name == "type" && child->name == "input") {
                const auto type = lower(value);
                if (type != "checkbox" && type != "radio" && type != "text") continue;
            }
            attrs.emplace_back(name, value);
        }
        child->attrs = std::move(attrs);
        kept.push_back(std::move(child));
    }
    parent.children = std::move(kept);
}

}  // namespace

std::string sanitize_html(const std::string& html) {
    auto root = dom::parse(html);
    clean(*root);
    return dom::serialize_children(*root);
}

}  // namespace surya
