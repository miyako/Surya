#include "surya/http_client.hpp"

#include <algorithm>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#else
#include <curl/curl.h>
#include <mutex>
#endif

namespace surya {

Url parse_url(const std::string& url) {
    const auto fail = [&](const char* why) { return Error("invalid_options", why, {{"field", "url"}}); };
    for (char c : url)
        if (static_cast<unsigned char>(c) <= 0x20 || c == 0x7F) throw fail("The URL contains whitespace or control characters");
    Url out;
    const auto scheme = url.find("://");
    if (scheme == std::string::npos) throw fail("The URL must start with http:// or https://");
    out.scheme = url.substr(0, scheme);
    for (char& c : out.scheme) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    if (out.scheme != "http" && out.scheme != "https") throw fail("The URL must start with http:// or https://");
    const auto start = scheme + 3;
    const auto end = std::min(url.find_first_of("/?#", start), url.size());
    const auto authority = url.substr(start, end - start);
    if (url.find('#') != std::string::npos) throw fail("The URL must not contain a fragment");
    if (authority.find('@') != std::string::npos) throw fail("The URL must not contain credentials");
    if (authority.find('\\') != std::string::npos) throw fail("The URL host is not valid");
    out.path = url.substr(end);
    if (out.path.empty() || out.path[0] != '/') out.path.insert(0, "/");
    std::string port;
    if (!authority.empty() && authority[0] == '[') {
        const auto close = authority.find(']');
        if (close == std::string::npos) throw fail("The URL host is not valid");
        out.host = authority.substr(1, close - 1);
        if (close + 1 < authority.size()) {
            if (authority[close + 1] != ':') throw fail("The URL host is not valid");
            port = authority.substr(close + 2);
        }
    } else {
        const auto colon = authority.find(':');
        out.host = authority.substr(0, colon);
        if (colon != std::string::npos) port = authority.substr(colon + 1);
    }
    for (char& c : out.host) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
    if (out.host.empty()) throw fail("The URL has no host");
    out.port = out.scheme == "https" ? 443 : 80;
    if (!port.empty()) {
        if (port.size() > 5 || port.find_first_not_of("0123456789") != std::string::npos) throw fail("The URL port is not valid");
        out.port = std::stoi(port);
        if (out.port < 1 || out.port > 65535) throw fail("The URL port is not valid");
    }
    const auto& h = out.host;
    out.loopback = h == "localhost" || h == "::1" ||
                   (h.rfind("127.", 0) == 0 && h.find_first_not_of("0123456789.") == std::string::npos);
    return out;
}

namespace {
Error transport(const std::string& message, const std::string& reason, bool transient) {
    return Error("backend_unavailable", message, {{"reason", reason}, {"transient", transient}});
}
}  // namespace

#if defined(_WIN32)

namespace {
std::wstring wide(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &out[0], n);
    return out;
}

struct Handle {
    HINTERNET value = nullptr;
    explicit Handle(HINTERNET h) : value(h) {}
    ~Handle() { if (value) WinHttpCloseHandle(value); }
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
};

Error winhttp_error(DWORD code) {
    const bool tls = code == ERROR_WINHTTP_SECURE_FAILURE;
    return transport(tls ? "The TLS certificate could not be verified" : "The server cannot be reached",
                     "winhttp " + std::to_string(code), !tls && code != ERROR_WINHTTP_NAME_NOT_RESOLVED);
}
}  // namespace

// A synchronous WinHTTP exchange with short receive slices, so cancellation and
// the document deadline are honoured while the model is still generating.
HttpResponse http_send(const HttpRequest& request, const CancelToken& cancel) {
    cancel.check();
    const auto url = parse_url(request.url);
    Handle session(WinHttpOpen(L"surya-cli", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0));
    if (!session.value) throw winhttp_error(GetLastError());
    const auto remaining = static_cast<int>(std::min<std::int64_t>(cancel.remaining_ms(24LL * 3600 * 1000), 0x7FFFFFFF));
    const int connect = static_cast<int>(std::min<std::int64_t>(request.connect_timeout_ms, remaining));
    WinHttpSetTimeouts(session.value, connect, connect, remaining, remaining);
    Handle connection(WinHttpConnect(session.value, wide(url.host).c_str(), static_cast<INTERNET_PORT>(url.port), 0));
    if (!connection.value) throw winhttp_error(GetLastError());
    HINTERNET raw = WinHttpOpenRequest(connection.value, wide(request.method).c_str(), wide(url.path).c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES, url.scheme == "https" ? WINHTTP_FLAG_SECURE : 0);
    if (!raw) throw winhttp_error(GetLastError());
    DWORD policy = request.follow_https_redirects ? WINHTTP_OPTION_REDIRECT_POLICY_DISALLOW_HTTPS_TO_HTTP : WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(raw, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));

    // Closing the request from another thread is WinHTTP's way to abort a blocking call.
    std::atomic<HINTERNET> live{raw};
    std::atomic<bool> done{false};
    const auto close = [&] { if (HINTERNET h = live.exchange(nullptr)) WinHttpCloseHandle(h); };
    HANDLE finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    struct Watch {
        const CancelToken& cancel;
        decltype(close)& stop;
        HANDLE finished;
    } watch{cancel, close, finished};
    HANDLE thread = CreateThread(nullptr, 0, [](LPVOID data) -> DWORD {
        auto* w = static_cast<Watch*>(data);
        while (WaitForSingleObject(w->finished, 50) == WAIT_TIMEOUT)
            if (w->cancel.should_stop()) { w->stop(); break; }
        return 0;
    }, &watch, 0, nullptr);
    struct Cleanup {
        HANDLE finished, thread;
        decltype(close)& stop;
        ~Cleanup() {
            SetEvent(finished);
            if (thread) { WaitForSingleObject(thread, INFINITE); CloseHandle(thread); }
            CloseHandle(finished);
            stop();
        }
    } cleanup{finished, thread, close};
    const auto require = [&](BOOL ok) {
        if (ok) return;
        const DWORD code = GetLastError();
        cancel.check();
        throw winhttp_error(code);
    };
    std::wstring headers;
    for (const auto& h : request.headers) headers += wide(h.first + ": " + h.second) + L"\r\n";
    require(WinHttpSendRequest(raw, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(), static_cast<DWORD>(-1),
                               request.body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char*>(request.body.data()),
                               static_cast<DWORD>(request.body.size()), static_cast<DWORD>(request.body.size()), 0));
    require(WinHttpReceiveResponse(raw, nullptr));
    HttpResponse response;
    DWORD status = 0, size = sizeof(status);
    require(WinHttpQueryHeaders(raw, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX));
    response.status = static_cast<int>(status);
    std::vector<char> buffer(1 << 16);
    for (;;) {
        DWORD read = 0;
        require(WinHttpReadData(raw, buffer.data(), static_cast<DWORD>(buffer.size()), &read));
        if (read == 0) break;
        if (request.sink && status >= 200 && status < 300) {
            request.sink(response.status, buffer.data(), read);
        } else {
            if (static_cast<std::int64_t>(response.body.size() + read) > request.max_response)
                throw transport("The response is too large", "response_limit", false);
            response.body.append(buffer.data(), read);
        }
        cancel.check();
    }
    return response;
}

#else

namespace {
struct Transfer {
    const HttpRequest& request;
    const CancelToken& cancel;
    CURL* handle = nullptr;
    HttpResponse response;
    std::exception_ptr error;
};

std::size_t on_data(char* data, std::size_t, std::size_t size, void* user) noexcept {
    auto& t = *static_cast<Transfer*>(user);
    try {
        long status = 0;
        curl_easy_getinfo(t.handle, CURLINFO_RESPONSE_CODE, &status);
        if (t.request.sink && status >= 200 && status < 300) {
            t.request.sink(static_cast<int>(status), data, size);
        } else {
            if (static_cast<std::int64_t>(t.response.body.size() + size) > t.request.max_response)
                throw transport("The response is too large", "response_limit", false);
            t.response.body.append(data, size);
        }
        return size;
    } catch (...) {
        t.error = std::current_exception();
        return 0;
    }
}

int on_progress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) noexcept {
    return static_cast<Transfer*>(user)->cancel.should_stop() ? 1 : 0;
}
}  // namespace

HttpResponse http_send(const HttpRequest& request, const CancelToken& cancel) {
    cancel.check();
    const auto url = parse_url(request.url);
    static std::once_flag once;
    std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
    std::unique_ptr<CURL, void (*)(CURL*)> handle(curl_easy_init(), curl_easy_cleanup);
    if (!handle) throw Error("internal", "The HTTP client cannot be created");
    CURL* curl = handle.get();
    Transfer transfer{request, cancel, curl, {}, nullptr};
    curl_slist* list = nullptr;
    for (const auto& h : request.headers) list = curl_slist_append(list, (h.first + ": " + h.second).c_str());
    list = curl_slist_append(list, "Expect:");
    std::unique_ptr<curl_slist, void (*)(curl_slist*)> headers(list, curl_slist_free_all);
    curl_easy_setopt(curl, CURLOPT_URL, request.url.c_str());
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "surya-cli");
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, list);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS, static_cast<long>(url.scheme == "https" ? CURLPROTO_HTTPS : CURLPROTO_HTTP));
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS, static_cast<long>(CURLPROTO_HTTPS));
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, request.follow_https_redirects ? 1L : 0L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT_MS, static_cast<long>(request.connect_timeout_ms));
    if (url.loopback) curl_easy_setopt(curl, CURLOPT_NOPROXY, "*");
    if (request.method != "GET") {
        curl_easy_setopt(curl, CURLOPT_CUSTOMREQUEST, request.method.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(request.body.size()));
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request.body.data());
    }
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, on_data);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &transfer);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, on_progress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &transfer);
    const CURLcode code = curl_easy_perform(curl);
    if (transfer.error) std::rethrow_exception(transfer.error);
    cancel.check();
    if (code != CURLE_OK) {
        const bool tls = code == CURLE_PEER_FAILED_VERIFICATION || code == CURLE_SSL_CACERT_BADFILE;
        throw transport(tls ? "The TLS certificate could not be verified" : "The server cannot be reached", curl_easy_strerror(code),
                        !tls && code != CURLE_COULDNT_RESOLVE_HOST && code != CURLE_UNSUPPORTED_PROTOCOL);
    }
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    transfer.response.status = static_cast<int>(status);
    return std::move(transfer.response);
}

#endif

}  // namespace surya
