// File helpers with UTF-8 paths and structured errors.
#pragma once
#include <filesystem>
#include <string>

#include "surya/image.hpp"

namespace surya {
std::filesystem::path to_path(const std::string& utf8);
std::string from_path(const std::filesystem::path& path);
Bytes read_source(const std::string& path, std::int64_t limit);
std::string read_text(const std::string& path, std::int64_t limit, const char* field);
// Writes a sibling temporary file and moves it into place.
void write_atomic(const std::string& path, const std::string& content, bool overwrite);
std::string random_hex(std::size_t bytes);
std::string utc_now();
}  // namespace surya
