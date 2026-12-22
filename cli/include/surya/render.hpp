// Plain text, Markdown and HTML views of the normalized document.
#pragma once
#include <string>

#include "surya/types.hpp"

namespace surya {
std::string html_to_text(const std::string& html);
std::string html_to_markdown(const std::string& html);
// format: text | html | markdown
std::string render_document(const json& document, const std::string& format);
}  // namespace surya
