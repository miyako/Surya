// UTF-8 JSONL over stdin/stdout. Responses may arrive out of order only for
// control operations; documents finish in submission order.
#include <cstdio>
#include <iostream>

#include "surya/server.hpp"

namespace surya {
namespace {

constexpr std::size_t kLine = 1 << 20;

class Output {
public:
    void write(const json& value) {
        const auto line = dump(value) + "\n";
        const std::lock_guard<std::mutex> lock(mutex_);
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fflush(stdout);
    }

private:
    std::mutex mutex_;
};

// 0 = end of input, 1 = line, 2 = line too long (skipped).
int read_line(std::string& line) {
    line.clear();
    bool overflow = false;
    for (int c = std::getc(stdin); c != EOF; c = std::getc(stdin)) {
        if (c == '\n') return overflow ? 2 : 1;
        if (line.size() < kLine) line += static_cast<char>(c);
        else overflow = true;
    }
    return overflow ? 2 : line.empty() ? 0 : 1;
}

}  // namespace

int serve_stdio(JobManager& jobs, const json& capabilities, const std::atomic<bool>& interrupted) {
    Output output;
    std::string line;
    std::int64_t grace = 30000;
    while (!interrupted.load()) {
        const int state = read_line(line);
        if (state == 0) break;
        if (state == 2) {
            output.write(failure(nullptr, Error("invalid_request", "The request line is longer than 1 MiB")));
            continue;
        }
        if (line.find_first_not_of(" \t\r") == std::string::npos) continue;
        json id;
        try {
            const auto body = json::parse(line, nullptr, false);
            if (body.is_discarded()) throw Error("invalid_request", "The request is not valid UTF-8 JSON", {{"field", ""}});
            id = request_id(body);
            if (body.is_object() && body.contains("op")) {
                const auto op = body["op"].is_string() ? body["op"].get<std::string>() : "";
                if (body.value("protocol", json()) != kProtocol) throw Error("invalid_request", "protocol must be 1", {{"field", "protocol"}});
                if (op == "cancel") {
                    if (!body.contains("target") || !body["target"].is_string()) throw Error("invalid_request", "target must be a request id", {{"field", "target"}});
                    output.write(success(id, {{"cancelled", jobs.cancel_request(body["target"])}}));
                } else if (op == "capabilities") {
                    output.write(success(id, capabilities));
                } else if (op == "status") {
                    output.write(success(id, jobs.counts()));
                } else if (op == "shutdown") {
                    output.write(success(id, {{"shutdown", true}}));
                    break;
                } else {
                    throw Error("invalid_request", "op must be cancel, capabilities, status or shutdown", {{"field", "op"}});
                }
                continue;
            }
            auto request = parse_request(body);
            if (request.id.is_null()) throw Error("invalid_request", "id is required in persistent mode", {{"field", "id"}});
            jobs.submit(std::move(request), [&output](const json& envelope) { output.write(envelope); });
        } catch (const Error& e) {
            output.write(failure(id, e));
        } catch (const std::exception& e) {
            output.write(failure(id, Error("internal", e.what())));
        }
    }
    // End of input lets accepted documents finish, so `printf ... | surya-cli` works.
    if (std::feof(stdin)) {
        for (;;) {
            const auto counts = jobs.counts();
            if (interrupted.load() || (counts["queued"] == 0 && counts["active"] == 0)) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        grace = 0;
    }
    jobs.shutdown(interrupted.load() ? 0 : grace);
    return 0;
}

}  // namespace surya
