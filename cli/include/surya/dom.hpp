// Small tolerant HTML tree with the nesting rules the upstream parser
// (BeautifulSoup + html.parser) applies: no implied end tags, an end tag closes
// up to the nearest open element of that name, unmatched end tags are ignored.
#pragma once
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace surya::dom {

struct Node {
    enum class Kind { Element, Text } kind = Kind::Element;
    std::string name;  // lowercase; empty for the root
    std::string text;  // decoded text for Kind::Text
    std::vector<std::pair<std::string, std::string>> attrs;  // decoded values
    std::vector<std::unique_ptr<Node>> children;

    bool is(const char* tag) const { return kind == Kind::Element && name == tag; }
    const std::string* attr(const std::string& key) const;
    void set_attr(const std::string& key, const std::string& value);
    void remove_attr(const std::string& key);
};

bool is_void(const std::string& name);
std::unique_ptr<Node> parse(const std::string& html);
std::string serialize(const Node& node);           // the node itself
std::string serialize_children(const Node& node);  // its content
// Depth-first, document order, excluding `node` itself.
void walk(Node& node, const std::function<void(Node&)>& visit);
std::string escape_text(const std::string& text);
std::string escape_attribute(const std::string& text);
std::string decode_entities(const std::string& text);

}  // namespace surya::dom
