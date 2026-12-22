// Minimal HTTPS client over the system TLS stack (libcurl / WinHTTP).
#pragma once
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "surya/types.hpp"

namespace surya {

struct HttpRequest {
    std::string method = "GET";
    std::string url;
    std::vector<std::pair<std::string, std::string>> headers;
    std::string body;
    std::int64_t connect_timeout_ms = 5000;
    std::int64_t max_response = 64LL * 1024 * 1024;
    bool follow_https_redirects = false;
    // Receives the body of 2xx responses instead of HttpResponse::body.
    std::function<void(int status, const char* data, std::size_t size)> sink;
};

struct HttpResponse {
    int status = 0;
    std::string body;
};

struct Url {
    std::string scheme, host, path;  // path includes the query
    int port = 0;
    bool loopback = false;
};

Url parse_url(const std::string& url);  // http(s) only, no credentials; throws invalid_options
// Transport failures throw backend_unavailable with details.transient.
HttpResponse http_send(const HttpRequest& request, const CancelToken& cancel);

}  // namespace surya
