// Command line parsing.
#pragma once
#include <string>
#include <vector>

#include "surya/protocol.hpp"

namespace surya {

struct Arguments {
    enum class Mode { Help, Version, Capabilities, Request, Input, ServeStdio, ServeHttp, Model } mode = Mode::Help;
    BackendConfig backend;
    Limits limits;
    Request request;           // --input mode
    std::string request_file;  // --request
    std::string output;
    std::string password_env;
    std::string http, token_env, ready_file;
    std::string token;  // from --secrets-stdin
    bool allow_remote = false, exit_on_stdin_eof = false, secrets_stdin = false;
    std::size_t queue_size = 16;
    std::string model_action, model_id;
    bool accept_license = false, replace = false;
};

Arguments parse_arguments(const std::vector<std::string>& args);
std::string usage();
json option_catalog();

}  // namespace surya
