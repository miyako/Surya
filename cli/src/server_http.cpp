// Loopback HTTP server. No CORS: browsers are not clients of this API.
#include <cerrno>
#include <memory>
#if defined(_WIN32)
#include <io.h>
#else
#include <unistd.h>
#endif
#include <cstdio>

#include <cpp-httplib/httplib.h>

#include "surya/files.hpp"
#include "surya/http_client.hpp"
#include "surya/server.hpp"

namespace surya {
namespace {

int http_status(const std::string& code) {
    if (code == "busy") return 429;
    if (code == "timeout") return 504;
    if (code == "cancelled") return 409;
    if (code == "source_not_found") return 404;
    if (code == "source_too_large") return 413;
    if (code == "source_unreadable" || code == "unsupported_input") return 422;
    if (code == "backend_unavailable") return 502;
    if (code == "invalid_request" || code == "invalid_options" || code == "unsupported_task" || code == "unsupported_format") return 400;
    return 500;
}

bool same(const std::string& a, const std::string& b) {  // constant time for equal lengths
    if (a.size() != b.size()) return false;
    unsigned char diff = 0;
    for (std::size_t i = 0; i < a.size(); ++i) diff = static_cast<unsigned char>(diff | (a[i] ^ b[i]));
    return diff == 0;
}

void reply(httplib::Response& response, int status, const json& body) {
    response.status = status;
    response.set_header("Cache-Control", "no-store");
    response.set_header("X-Content-Type-Options", "nosniff");
    response.set_content(dump(body), "application/json");
}

void reply_error(httplib::Response& response, const Error& error, const json& id = nullptr) {
    const bool unknown = error.details().value("reason", json()) == "unknown_job";
    reply(response, unknown ? 404 : http_status(error.code()), failure(id, error));
}

}  // namespace

ServerConfig parse_listen(const std::string& address) {
    ServerConfig out;
    const auto invalid = [] { return Error("invalid_options", "--http must be host:port", {{"field", "http"}}); };
    const auto colon = address.rfind(':');
    if (colon == std::string::npos || colon == 0) throw invalid();
    out.host = address.substr(0, colon);
    if (out.host.size() > 2 && out.host.front() == '[' && out.host.back() == ']') out.host = out.host.substr(1, out.host.size() - 2);
    const auto port = address.substr(colon + 1);
    if (port.empty() || port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos) throw invalid();
    out.port = std::stoi(port);
    if (out.port > 65535) throw invalid();
    return out;
}

int serve_http(JobManager& jobs, const json& capabilities, const ServerConfig& config, const std::atomic<bool>& interrupted) {
    const bool loopback = config.host == "127.0.0.1" || config.host == "::1" || config.host == "localhost";
    if (!loopback && (!config.allow_remote || config.token.empty()))
        throw Error("invalid_options", "Listening beyond this computer needs --allow-remote and --token-env", {{"field", "http"}});
    httplib::Server server;
    std::atomic<bool> stop{false};
    std::atomic<std::int64_t> grace{config.grace_ms};
    const auto orphaned = std::make_shared<std::atomic<bool>>(false);  // outlives this call
    server.new_task_queue = [] { return new httplib::ThreadPool(24); };  // 16 waiting requests plus control calls
    server.set_payload_max_length(1 << 20);
    server.set_read_timeout(10, 0);
    server.set_keep_alive_max_count(1000);
#if defined(_WIN32)
    // Windows' SO_REUSEADDR would let another process share the port.
    server.set_socket_options([](socket_t s) { const BOOL on = TRUE; setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&on), sizeof(on)); });
#else
    server.set_socket_options([](socket_t s) { const int on = 1; setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &on, sizeof(on)); });
#endif

    server.set_pre_routing_handler([&](const httplib::Request& request, httplib::Response& response) {
        const auto refuse = [&](int status, const char* why) {
            reply(response, status, failure(nullptr, Error("invalid_request", why)));
            return httplib::Server::HandlerResponse::Handled;
        };
        if (request.has_header("Origin")) return refuse(403, "Browser requests are not accepted");
        if (loopback) {  // a rebound DNS name must not reach the server
            try {
                if (!parse_url("http://" + request.get_header_value("Host") + "/").loopback) return refuse(403, "The Host header is not accepted");
            } catch (const Error&) {
                return refuse(403, "The Host header is not accepted");
            }
        }
        if (!config.token.empty() && !same(request.get_header_value("Authorization"), "Bearer " + config.token)) return refuse(401, "A valid bearer token is required");
        const auto length = request.get_header_value("Content-Length");  // the body is not read yet
        if (request.method == "POST" && ((!length.empty() && length != "0") || request.has_header("Transfer-Encoding")) &&
            request.get_header_value("Content-Type").rfind("application/json", 0) != 0)
            return refuse(415, "The body must be application/json");
        return httplib::Server::HandlerResponse::Unhandled;
    });
    server.set_exception_handler([](const httplib::Request&, httplib::Response& response, std::exception_ptr error) {
        try {
            std::rethrow_exception(error);
        } catch (const Error& e) {
            reply_error(response, e);
        } catch (const std::exception& e) {
            reply_error(response, Error("internal", e.what()));
        } catch (...) {
            reply_error(response, Error("internal", "Unexpected failure"));
        }
    });
    server.set_error_handler([](const httplib::Request&, httplib::Response& response) {
        if (response.body.empty()) reply(response, response.status, failure(nullptr, Error("invalid_request", response.status == 413 ? "The request body is too large" : "Unknown endpoint")));
    });

    server.Get("/health", [&](const httplib::Request&, httplib::Response& response) {
        reply(response, 200, success(nullptr, {{"status", stop.load() ? "stopping" : "ready"}, {"queue", jobs.counts()}}));
    });
    server.Get("/v1/capabilities", [&](const httplib::Request&, httplib::Response& response) { reply(response, 200, success(nullptr, capabilities)); });
    server.Post("/v1/request", [&](const httplib::Request& request, httplib::Response& response) {
        json id;
        try {
            id = request_id(json::parse(request.body, nullptr, false));
            const auto job = jobs.submit(parse_request_text(request.body));
            for (;;) {
                const auto state = jobs.status(job, 200);
                if (state.contains("response")) {
                    const auto& envelope = state["response"];
                    reply(response, envelope["ok"].get<bool>() ? 200 : http_status(envelope["error"]["code"].get<std::string>()), envelope);
                    return;
                }
                if (request.is_connection_closed && request.is_connection_closed()) { jobs.cancel(job); return; }
            }
        } catch (const Error& e) {
            reply_error(response, e, id);
        }
    });
    server.Post("/v1/jobs", [&](const httplib::Request& request, httplib::Response& response) {
        json id;
        try {
            id = request_id(json::parse(request.body, nullptr, false));
            const auto job = jobs.submit(parse_request_text(request.body));
            reply(response, 202, success(id, {{"job", job}, {"status", "queued"}}));
        } catch (const Error& e) {
            reply_error(response, e, id);
        }
    });
    server.Get(R"(/v1/jobs/([0-9a-f]{32}))", [&](const httplib::Request& request, httplib::Response& response) {
        std::int64_t wait = 0;
        if (request.has_param("wait_ms")) {
            const auto text = request.get_param_value("wait_ms");
            if (text.empty() || text.size() > 5 || text.find_first_not_of("0123456789") != std::string::npos)
                throw Error("invalid_request", "wait_ms must be 0-30000", {{"field", "wait_ms"}});
            wait = std::min<std::int64_t>(std::stoll(text), 30000);
        }
        reply(response, 200, success(nullptr, jobs.status(request.matches[1], wait)));
    });
    server.Post(R"(/v1/jobs/([0-9a-f]{32})/cancel)", [&](const httplib::Request& request, httplib::Response& response) {
        const bool cancelled = jobs.cancel(request.matches[1]);
        reply(response, 200, success(nullptr, {{"job", request.matches[1].str()}, {"cancelled", cancelled}}));
    });
    server.Post("/v1/shutdown", [&](const httplib::Request& request, httplib::Response& response) {
        if (!request.body.empty()) {
            const auto body = json::parse(request.body, nullptr, false);
            if (!body.is_object() || body.size() > 1 || (body.size() == 1 && !body.contains("grace_ms")))
                throw Error("invalid_request", "The body may only contain grace_ms", {{"field", "grace_ms"}});
            if (body.contains("grace_ms")) {
                if (!body["grace_ms"].is_number() || body["grace_ms"] < 0 || body["grace_ms"] > 600000)
                    throw Error("invalid_request", "grace_ms must be 0-600000", {{"field", "grace_ms"}});
                grace = static_cast<std::int64_t>(body["grace_ms"].get<double>());
            }
        }
        reply(response, 202, success(nullptr, {{"shutdown", true}}));
        stop = true;
    });

    int port = config.port;
    if (port == 0) port = server.bind_to_any_port(config.host);
    else if (!server.bind_to_port(config.host, port)) port = -1;
    if (port <= 0) throw Error("backend_unavailable", "The server cannot listen on this address", {{"host", config.host}, {"port", config.port}});
    std::thread listener([&] { server.listen_after_bind(); });
    server.wait_until_ready();
    const json ready = {{"protocol", kProtocol}, {"event", "ready"}, {"host", config.host}, {"port", port}};
    const auto line = dump(ready) + "\n";
    std::exception_ptr failed;
    try {
        if (!config.ready_file.empty()) write_atomic(config.ready_file, line, true);
    } catch (...) {
        failed = std::current_exception();
        stop = true;
    }
    if (!failed) {
        std::fwrite(line.data(), 1, line.size(), stdout);
        std::fflush(stdout);
    }
    if (config.exit_on_stdin_eof)
        // The owner is gone: nobody is left to read results. A raw read, because a
        // blocked stdio call would keep the stream locked while the process exits.
        std::thread([orphaned] {
            char buffer[256];
#if defined(_WIN32)
            while (_read(0, buffer, sizeof(buffer)) > 0) {}
#else
            for (;;) {
                const auto size = ::read(0, buffer, sizeof(buffer));
                if (size == 0 || (size < 0 && errno != EINTR)) break;
            }
#endif
            *orphaned = true;
        }).detach();
    while (!stop.load() && !orphaned->load() && !interrupted.load() && server.is_running()) std::this_thread::sleep_for(std::chrono::milliseconds(20));
    if (orphaned->load()) grace = 0;
    const bool unexpected = !stop.load() && !orphaned->load() && !interrupted.load();
    jobs.shutdown(interrupted.load() ? 0 : grace.load());
    std::this_thread::sleep_for(std::chrono::milliseconds(300));  // let long polls deliver the last result
    server.stop();
    listener.join();
    if (failed) std::rethrow_exception(failed);
    if (unexpected) throw Error("backend_unavailable", "The server stopped unexpectedly");
    return 0;
}

}  // namespace surya
