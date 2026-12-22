// Surya output parsing. Behavioural port of datalab-to/surya v0.24.1
// (surya/inference/{compact,merged_cells,parsers,util}.py, Apache-2.0).
#pragma once
#include <string>
#include <vector>

#include "surya/types.hpp"

namespace surya {

struct ParsedLayoutBlock {
    std::string label;
    Box bbox;  // 0-1000
    int count = 0;
};

struct ParsedPageBlock {
    std::string label;
    Box bbox;          // 0-1000
    std::string html;  // sanitized inner HTML
    bool truncated = false;
};

std::string decode_compact(const std::string& text);           // compact.cpp
std::string convert_merged_cells(const std::string& html);     // merged_cells.cpp
std::string strip_end_marker(const std::string& text);
std::vector<ParsedLayoutBlock> parse_layout(const std::string& text);  // throws inference_failed
std::vector<ParsedPageBlock> parse_full_page(const std::string& text);
std::string clean_block_html(const std::string& raw);
bool html_looks_truncated(const std::string& html);
bool detect_repeat(const std::string& text, std::size_t cut_from_end = 0);
bool in_repeat_loop(const std::string& text);  // strict check used while generating
int block_token_budget(int count, int ceiling);
std::string canonical_label(const std::string& raw);
bool is_text_label(const std::string& canonical);
bool is_skipped_label(const std::string& canonical);

}  // namespace surya
