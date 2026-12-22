// Shared value types, structured errors and cancellation.
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include <nlohmann/json.hpp>

namespace surya {

using json = nlohmann::ordered_json;

// Stable error codes (see docs/protocol.md) with the process exit code each maps to.
class Error : public std::runtime_error {
public:
    Error(std::string code, const std::string& message, json details = json::object())
        : std::runtime_error(message), code_(std::move(code)), details_(std::move(details)) {}
    const std::string& code() const { return code_; }
    const json& details() const { return details_; }
    int exit_code() const;
    json to_json() const;

private:
    std::string code_;
    json details_;
};

struct Image {
    int width = 0;
    int height = 0;
    std::vector<std::uint8_t> rgb;  // width * height * 3, row-major

    bool empty() const { return width <= 0 || height <= 0; }
    std::size_t bytes() const { return rgb.size(); }
};

struct Box {
    double x0 = 0, y0 = 0, x1 = 0, y1 = 0;
};

enum class Task { Ocr, Layout, Block };
const char* task_name(Task task);
Task parse_task(const std::string& name);
const std::string& task_prompt(Task task);

// Cancellation flag plus an absolute deadline covering a whole document.
class CancelToken {
public:
    using Clock = std::chrono::steady_clock;

    void cancel() { cancelled_.store(true); }
    bool cancelled() const { return cancelled_.load(); }
    void set_timeout_ms(std::int64_t ms) {
        deadline_.store((Clock::now() + std::chrono::milliseconds(ms)).time_since_epoch().count());
    }
    bool expired() const {
        const auto deadline = deadline_.load();
        return deadline != 0 && Clock::now().time_since_epoch().count() >= deadline;
    }
    // Milliseconds left, at least 1; `fallback` when no deadline is set.
    std::int64_t remaining_ms(std::int64_t fallback) const;
    bool should_stop() const { return cancelled() || expired(); }
    // Throws Error("cancelled") or Error("timeout").
    void check() const;
    // Sleeps in short slices, waking early (by throwing) on cancel or deadline.
    void sleep_ms(std::int64_t ms) const;

private:
    std::atomic<bool> cancelled_{false};
    std::atomic<Clock::rep> deadline_{0};
};

struct Limits {
    std::int64_t input_bytes = 512LL * 1024 * 1024;
    std::int64_t pdf_pages = 1000;
    std::int64_t image_side = 10000;
    std::int64_t image_bytes = 512LL * 1024 * 1024;
    std::int64_t output_bytes = 256LL * 1024 * 1024;
};

bool valid_utf8(const std::string& text);
std::string scrub_utf8(const std::string& text);  // invalid sequences become U+FFFD
void append_utf8(std::string& out, std::uint32_t codepoint);

}  // namespace surya
