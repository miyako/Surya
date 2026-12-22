#pragma once
#include <atomic>
#include <string>

#include "surya/jobs.hpp"

namespace surya {

struct ServerConfig {
    std::string host = "127.0.0.1";
    int port = 0;
    std::string token;            // empty = none (loopback only)
    bool allow_remote = false;
    std::string ready_file;
    bool exit_on_stdin_eof = false;
    std::int64_t grace_ms = 30000;
};

int serve_stdio(JobManager& jobs, const json& capabilities, const std::atomic<bool>& interrupted);
int serve_http(JobManager& jobs, const json& capabilities, const ServerConfig& config, const std::atomic<bool>& interrupted);
ServerConfig parse_listen(const std::string& address);  // host:port

}  // namespace surya
