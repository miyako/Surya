#include "surya/files.hpp"

#include <ctime>
#include <fstream>
#include <random>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <bcrypt.h>
#else
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace surya {

fs::path to_path(const std::string& utf8) { return fs::u8path(utf8); }
std::string from_path(const fs::path& path) { return path.u8string(); }

namespace {
std::string slurp(const std::string& name, std::int64_t limit, const char* field) {
    const auto path = to_path(name);
    std::error_code ec;
    const auto status = fs::status(path, ec);
    if (!fs::exists(status)) throw Error("source_not_found", "The file does not exist", {{"field", field}, {"path", name}});
    if (!fs::is_regular_file(status)) throw Error("source_unreadable", "The path is not a file", {{"field", field}, {"path", name}});
    const auto size = fs::file_size(path, ec);
    if (ec) throw Error("source_unreadable", "The file cannot be read", {{"field", field}, {"path", name}});
    if (size > static_cast<std::uintmax_t>(limit))
        throw Error("source_too_large", "The file exceeds the configured limit", {{"field", field}, {"path", name}, {"bytes", size}, {"limit", limit}});
    std::ifstream in(path, std::ios::binary);
    std::string out(static_cast<std::size_t>(size), '\0');
    if (!in || (size && !in.read(&out[0], static_cast<std::streamsize>(size))))
        throw Error("source_unreadable", "The file cannot be read", {{"field", field}, {"path", name}});
    return out;
}
}  // namespace

Bytes read_source(const std::string& path, std::int64_t limit) {
    const auto text = slurp(path, limit, "source.path");
    return Bytes(text.begin(), text.end());
}

std::string read_text(const std::string& path, std::int64_t limit, const char* field) { return slurp(path, limit, field); }

void write_atomic(const std::string& name, const std::string& content, bool overwrite) {
    const auto path = to_path(name);
    std::error_code ec;
    if (fs::is_directory(path, ec)) throw Error("invalid_request", "The output path is a folder", {{"field", "output.path"}, {"path", name}});
    if (!overwrite && fs::exists(path, ec))
        throw Error("invalid_request", "The output file already exists", {{"field", "output.path"}, {"path", name}, {"reason", "exists"}});
    auto temporary = path;
    temporary += to_path("." + random_hex(6) + ".partial");
    const auto fail = [&](const char* why) {
        std::error_code ignored;
        fs::remove(temporary, ignored);
        return Error("internal", why, {{"field", "output.path"}, {"path", name}});
    };
    {
        std::ofstream out(temporary, std::ios::binary);
        out.write(content.data(), static_cast<std::streamsize>(content.size()));
        out.flush();
        if (!out) throw fail("The output file cannot be written");
    }
    if (!overwrite) {
        // A hard link never replaces an existing file, unlike rename.
        fs::create_hard_link(temporary, path, ec);
        if (!ec) {
            fs::remove(temporary, ec);
            return;
        }
        std::error_code probe;
        if (fs::exists(path, probe)) {
            fs::remove(temporary, ec);
            throw Error("invalid_request", "The output file already exists", {{"field", "output.path"}, {"path", name}, {"reason", "exists"}});
        }
    }
    fs::rename(temporary, path, ec);
    if (ec) throw fail("The output file cannot be written");
}

std::string random_hex(std::size_t bytes) {
    std::vector<unsigned char> data(bytes);
#if defined(_WIN32)
    if (BCryptGenRandom(nullptr, data.data(), static_cast<ULONG>(bytes), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0)
        throw Error("internal", "No random numbers are available");
#else
    std::random_device device;
    for (auto& b : data) b = static_cast<unsigned char>(device());
#endif
    static const char digits[] = "0123456789abcdef";
    std::string out;
    for (auto b : data) { out += digits[b >> 4]; out += digits[b & 15]; }
    return out;
}

std::string utc_now() {
    const std::time_t now = std::time(nullptr);
    std::tm parts{};
#if defined(_WIN32)
    gmtime_s(&parts, &now);
#else
    gmtime_r(&now, &parts);
#endif
    char text[32];
    std::strftime(text, sizeof(text), "%Y-%m-%dT%H:%M:%SZ", &parts);
    return text;
}

}  // namespace surya
