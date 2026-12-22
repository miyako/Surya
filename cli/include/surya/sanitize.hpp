#pragma once
#include <string>

namespace surya {
// Allowlist sanitizer over a parsed tree: executable elements are removed with
// their content, unknown elements are unwrapped, unknown attributes dropped.
std::string sanitize_html(const std::string& html);
}  // namespace surya
