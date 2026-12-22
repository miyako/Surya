// Protocol 1 requests, responses and execution.
#pragma once
#include <string>

#include "surya/processor.hpp"

namespace surya {

constexpr int kProtocol = 1;

struct Request {
    json id;  // Text or null, echoed unchanged
    std::string source_path;
    ProcessOptions options;
    std::int64_t timeout_ms = 600000;
    std::string format = "json";
    std::string output_path;
    bool overwrite = false;
};

// Rejects unknown fields and wrong types, naming the field.
Request parse_request(const json& body);
Request parse_request_text(const std::string& text);
json request_id(const json& body);  // best effort, for error envelopes
void validate_request(const Request& request);

// Runs one document; the deadline starts here. Returns the envelope value.
json run_request(InferenceBackend& backend, const Request& request, const Limits& limits, CancelToken& cancel, const ProgressCallback& progress = {});

json success(const json& id, json value);
json failure(const json& id, const Error& error);
std::string dump(const json& value);  // compact UTF-8

}  // namespace surya
