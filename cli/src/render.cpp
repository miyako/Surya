#include "surya/render.hpp"

#include <cstring>
#include <algorithm>

#include "surya/dom.hpp"

namespace surya {
namespace {

using dom::Node;

bool space(char c) { return c == ' ' || (c >= '\t' && c <= '\r'); }

std::string trim(const std::string& s) {
    std::size_t a = 0, b = s.size();
    while (a < b && space(s[a])) ++a;
    while (b > a && space(s[b - 1])) --b;
    return s.substr(a, b - a);
}

std::string collapse(const std::string& s) {
    std::string out;
    for (char c : s) {
        if (!space(c)) out += c;
        else if (out.empty() || out.back() != ' ') out += ' ';
    }
    return out;
}

// Trailing blanks per line and runs of empty lines removed.
std::string tidy(const std::string& s) {
    std::string out;
    int newlines = 0;
    for (char c : s) {
        if (c == '\n') {
            while (!out.empty() && out.back() == ' ') out.pop_back();
            if (++newlines <= 2) out += c;
        } else {
            newlines = 0;
            out += c;
        }
    }
    return trim(out);
}

bool block_tag(const std::string& n) {
    static const char* const names[] = {"p", "div", "h1", "h2", "h3", "h4", "h5", "h6", "ul", "ol", "li",
                                        "table", "caption", "pre", "blockquote", "hr"};
    return std::any_of(std::begin(names), std::end(names), [&](const char* x) { return n == x; });
}

void ensure_break(std::string& out, const char* lines) {
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.empty()) return;
    const std::size_t want = std::char_traits<char>::length(lines);
    std::size_t have = 0;
    while (have < out.size() && out[out.size() - 1 - have] == '\n') ++have;
    for (; have < want; ++have) out += '\n';
}

void append_inline(std::string& out, const std::string& text) {
    std::string piece = collapse(text);
    if (!piece.empty() && piece[0] == ' ' && (out.empty() || space(out.back()))) piece.erase(0, 1);
    out += piece;
}

void collect(Node& node, const char* tag, std::vector<Node*>& found) {
    for (auto& child : node.children) {
        if (child->is(tag)) found.push_back(child.get());
        else if (!child->is("table")) collect(*child, tag, found);
    }
}

void to_text(Node& node, std::string& out, bool keep) {
    for (auto& child : node.children) {
        if (child->kind == Node::Kind::Text) {
            if (keep) out += child->text;
            else append_inline(out, child->text);
        } else if (child->is("br")) {
            ensure_break(out, "\n");
        } else if (child->is("table")) {
            ensure_break(out, "\n");
            std::vector<Node*> rows;
            for (auto& part : child->children)
                if (part->is("caption")) { to_text(*part, out, false); ensure_break(out, "\n"); }
            collect(*child, "tr", rows);
            for (auto* row : rows) {
                std::string line;
                bool first = true;
                for (auto& cell : row->children) {
                    if (!cell->is("td") && !cell->is("th")) continue;
                    std::string content;
                    to_text(*cell, content, false);
                    if (!first) line += '\t';
                    first = false;
                    line += trim(collapse(content));
                }
                out += line + "\n";
            }
        } else if (child->is("input")) {
            const auto* type = child->attr("type");
            if (type && (*type == "checkbox" || *type == "radio")) append_inline(out, child->attr("checked") ? "[x] " : "[ ] ");
            else if (const auto* value = child->attr("value")) append_inline(out, *value);
        } else {
            const bool block = block_tag(child->name);
            if (block) ensure_break(out, "\n");
            to_text(*child, out, keep || child->is("pre"));
            if (block) ensure_break(out, "\n");
        }
    }
}

std::string markdown_escape(const std::string& text) {
    std::string out;
    for (char c : text) {
        if (c == '\\' || c == '*' || c == '_' || c == '`' || c == '[' || c == ']' || c == '<' || c == '|') out += '\\';
        out += c;
    }
    return out;
}

struct Markdown {
    std::string out;

    void inline_wrap(Node& node, const char* mark) {
        Markdown inner;
        inner.children(node, "");
        const auto body = trim(inner.out);
        if (!body.empty()) out += mark + body + mark;
    }

    void table(Node& node) {
        std::vector<Node*> rows;
        collect(node, "tr", rows);
        bool complex = rows.empty();
        dom::walk(node, [&](Node& n) {
            if (n.attr("colspan") || n.attr("rowspan") || n.is("table") || n.is("ul") || n.is("ol") || n.is("pre")) complex = true;
        });
        ensure_break(out, "\n\n");
        if (complex) {  // Markdown has no merged cells: keep the sanitized HTML
            out += dom::serialize(node) + "\n\n";
            return;
        }
        for (auto& part : node.children)
            if (part->is("caption")) { children(*part, ""); ensure_break(out, "\n\n"); }
        std::vector<std::vector<std::string>> grid;
        std::size_t columns = 0;
        for (auto* row : rows) {
            std::vector<std::string> cells;
            for (auto& cell : row->children) {
                if (!cell->is("td") && !cell->is("th")) continue;
                Markdown inner;
                inner.children(*cell, "");
                std::string body;
                for (char c : trim(inner.out)) body += c == '\n' ? std::string("<br>") : std::string(1, c);
                cells.push_back(body);
            }
            columns = std::max(columns, cells.size());
            grid.push_back(std::move(cells));
        }
        for (std::size_t r = 0; r < grid.size(); ++r) {
            grid[r].resize(columns);
            out += '|';
            for (const auto& cell : grid[r]) out += ' ' + cell + " |";
            out += '\n';
            if (r == 0) {
                out += '|';
                for (std::size_t c = 0; c < columns; ++c) out += " --- |";
                out += '\n';
            }
        }
        out += '\n';
    }

    void list(Node& node, const std::string& indent) {
        const bool ordered = node.is("ol");
        int number = 1;
        ensure_break(out, "\n");
        for (auto& item : node.children) {
            if (!item->is("li")) continue;
            const std::string mark = ordered ? std::to_string(number++) + ". " : "- ";
            Markdown inner;
            inner.children(*item, indent + std::string(mark.size(), ' '));
            ensure_break(out, "\n");
            std::string item_text = trim(inner.out);
            for (const char* bullet : {"•", "・", "●", "▪", "◦"})  // already printed on the page
                if (item_text.rfind(bullet, 0) == 0) { item_text = trim(item_text.substr(std::strlen(bullet))); break; }
            out += indent + mark + item_text + "\n";
        }
        if (indent.empty()) out += '\n';
    }

    void children(Node& node, const std::string& indent) {
        for (auto& child : node.children) {
            Node& n = *child;
            if (n.kind == Node::Kind::Text) append_inline(out, markdown_escape(n.text));
            else if (n.is("br")) out += '\n';
            else if (n.is("hr")) { ensure_break(out, "\n\n"); out += "---\n\n"; }
            else if (n.is("b") || n.is("strong")) inline_wrap(n, "**");
            else if (n.is("i") || n.is("em")) inline_wrap(n, "*");
            else if (n.is("del") || n.is("s")) inline_wrap(n, "~~");
            else if (n.is("table")) table(n);
            else if (n.is("ul") || n.is("ol")) list(n, indent);
            else if (n.is("math")) {
                std::string body;
                to_text(n, body, true);
                const auto* display = n.attr("display");
                if (display && *display == "block") { ensure_break(out, "\n\n"); out += "$$" + trim(body) + "$$\n\n"; }
                else out += "$" + trim(body) + "$";
            } else if (n.is("pre")) {
                std::string body;
                to_text(n, body, true);
                std::string fence = "```";
                while (body.find(fence) != std::string::npos) fence += '`';
                ensure_break(out, "\n\n");
                out += fence + "\n" + body + (body.empty() || body.back() != '\n' ? "\n" : "") + fence + "\n\n";
            } else if (n.is("code")) {
                std::string body;
                to_text(n, body, true);
                const std::string mark = body.find('`') == std::string::npos ? "`" : "``";
                out += mark + body + mark;
            } else if (n.is("a")) {
                Markdown inner;
                inner.children(n, "");
                const auto* href = n.attr("href");
                out += href && href->find_first_of(" ()<>") == std::string::npos
                           ? "[" + trim(inner.out) + "](" + *href + ")" : inner.out;
            } else if (n.is("img")) {
                if (const auto* alt = n.attr("alt")) out += "![" + markdown_escape(collapse(*alt)) + "]()";
            } else if (n.is("input")) {
                Node holder;
                auto copy = std::make_unique<Node>();
                copy->name = n.name;
                copy->attrs = n.attrs;
                holder.children.push_back(std::move(copy));
                to_text(holder, out, false);
            } else if (n.name.size() == 2 && n.name[0] == 'h' && n.name[1] >= '1' && n.name[1] <= '6') {
                Markdown inner;
                inner.children(n, "");
                ensure_break(out, "\n\n");
                out += std::string(static_cast<std::size_t>(n.name[1] - '0'), '#') + ' ' + collapse(trim(inner.out)) + "\n\n";
            } else if (block_tag(n.name)) {
                const char* gap = indent.empty() ? "\n\n" : "\n";
                ensure_break(out, gap);
                children(n, indent);
                ensure_break(out, gap);
            } else if (n.is("sup") || n.is("sub") || n.is("u")) {
                out += "<" + n.name + ">";
                children(n, indent);
                out += "</" + n.name + ">";
            } else {
                children(n, indent);
            }
        }
    }
};

}  // namespace

std::string html_to_text(const std::string& html) {
    auto root = dom::parse(html);
    std::string out;
    to_text(*root, out, false);
    return tidy(out);
}

std::string html_to_markdown(const std::string& html) {
    auto root = dom::parse(html);
    Markdown writer;
    writer.children(*root, "");
    return tidy(writer.out);
}

std::string render_document(const json& document, const std::string& format) {
    if (format == "text") return document.at("text").get<std::string>();
    const bool html = format == "html";
    if (!html && format != "markdown") throw Error("unsupported_format", "Format must be json, text, html or markdown", {{"format", format}});
    std::string out;
    if (html) out = "<!DOCTYPE html>\n<html>\n<head><meta charset=\"utf-8\"><title>Surya</title></head>\n<body>\n";
    for (const auto& page : document.at("pages")) {
        if (html) out += "<section data-page=\"" + std::to_string(page.at("page").get<int>()) + "\">\n";
        for (const auto& block : page.at("blocks")) {
            const auto body = block.at("html").get<std::string>();
            if (html) {
                std::string bbox;
                for (const auto& v : block.at("bbox")) bbox += (bbox.empty() ? "" : " ") + std::to_string(static_cast<long>(v.get<double>() + 0.5));
                out += "<div data-label=\"" + dom::escape_attribute(block.at("label").get<std::string>()) +
                       "\" data-bbox=\"" + bbox + "\">" + body + "</div>\n";
            } else if (!body.empty()) {
                const auto text = html_to_markdown(body);
                if (!text.empty()) out += (out.empty() ? "" : "\n\n") + text;
            }
        }
        if (html) out += "</section>\n";
    }
    if (html) out += "</body>\n</html>\n";
    else if (!out.empty()) out += '\n';
    return out;
}

}  // namespace surya
