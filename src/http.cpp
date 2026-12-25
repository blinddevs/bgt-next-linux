#include "runtime.hpp"
#include <array>
#include <atomic>
#include <mutex>
#include <thread>
#include <windows.h>
#include <winhttp.h>

namespace bgt {
namespace {
struct InternetHandle {
    HINTERNET value = nullptr;
    ~InternetHandle() {
        if (value)
            WinHttpCloseHandle(value);
    }
    operator HINTERNET() const {
        return value;
    }
};
struct Response {
    std::string body, headers, code, message, error;
};
Response transfer(const std::string &url, const std::string &verb, const std::string &body,
                  const std::string &agent, std::stop_token stop = {}) {
    Response response;
    auto uri = wide(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength =
        static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(uri.c_str(), static_cast<DWORD>(uri.size()), 0, &parts) ||
        (parts.nScheme != INTERNET_SCHEME_HTTP && parts.nScheme != INTERNET_SCHEME_HTTPS)) {
        response.error = "Invalid HTTP URL";
        return response;
    }
    InternetHandle session{WinHttpOpen(wide(agent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                       WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0)};
    if (!session.value) {
        response.error = "Cannot initialize HTTP";
        return response;
    }
    WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);
    std::wstring host(parts.lpszHostName, parts.dwHostNameLength),
        path(parts.lpszUrlPath, parts.dwUrlPathLength);
    if (path.empty())
        path = L"/";
    if (parts.dwExtraInfoLength)
        path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    InternetHandle connection{WinHttpConnect(session, host.c_str(), parts.nPort, 0)};
    if (!connection.value) {
        response.error = "Cannot connect HTTP";
        return response;
    }
    InternetHandle request{WinHttpOpenRequest(
        connection, wide(verb).c_str(), path.c_str(), nullptr, WINHTTP_NO_REFERER,
        WINHTTP_DEFAULT_ACCEPT_TYPES, parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)};
    if (!request.value) {
        response.error = "Cannot create HTTP request";
        return response;
    }
    const wchar_t *headers = verb == "POST" ? L"Content-Type: application/x-www-form-urlencoded\r\n"
                                            : WINHTTP_NO_ADDITIONAL_HEADERS;
    if (stop.stop_requested())
        return response;
    if (!WinHttpSendRequest(request, headers, verb == "POST" ? static_cast<DWORD>(-1) : 0,
                            body.empty() ? WINHTTP_NO_REQUEST_DATA : const_cast<char *>(body.data()),
                            static_cast<DWORD>(body.size()), static_cast<DWORD>(body.size()), 0) ||
        !WinHttpReceiveResponse(request, nullptr)) {
        response.error = "HTTP request failed: " + std::to_string(GetLastError());
        return response;
    }
    DWORD code = 0, size = sizeof(code);
    WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &code, &size, WINHTTP_NO_HEADER_INDEX);
    response.code = std::to_string(code);
    size = 0;
    WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size,
                        WINHTTP_NO_HEADER_INDEX);
    if (size) {
        std::wstring text(size / sizeof(wchar_t), L'\0');
        if (WinHttpQueryHeaders(request, WINHTTP_QUERY_RAW_HEADERS_CRLF, WINHTTP_HEADER_NAME_BY_INDEX,
                                text.data(), &size, WINHTTP_NO_HEADER_INDEX)) {
            text.resize(size / sizeof(wchar_t));
            while (!text.empty() && text.back() == 0)
                text.pop_back();
            response.headers = utf8(text);
        }
    }
    std::array<char, 65536> block{};
    DWORD read = 0;
    while (!stop.stop_requested() &&
           WinHttpReadData(request, block.data(), static_cast<DWORD>(block.size()), &read) && read) {
        if (response.body.size() + read > 256 * 1024 * 1024) {
            response.error = "HTTP response exceeds 256 MiB";
            break;
        }
        response.body.append(block.data(), read);
    }
    return response;
}
class Http {
    mutable std::atomic<int> refs{1};
    mutable std::mutex mutex;
    std::jthread worker;
    bool running = false;
    Response response;
    std::string agent = "BGT-Next/0.1";

  public:
    ~Http() {
        if (worker.joinable()) {
            worker.request_stop();
            worker.join();
        }
    }
    void addRef() const {
        ++refs;
    }
    void release() const {
        if (--refs == 0)
            delete this;
    }
    std::string start(const std::string &url, const std::string &method, const std::string &data) {
        if (worker.joinable()) {
            worker.request_stop();
            worker.join();
        }
        {
            std::lock_guard guard(mutex);
            response = {};
            running = true;
        }
        std::string userAgent = agent;
        worker = std::jthread([this, url, method, data, userAgent](std::stop_token stop) {
            Response result;
            try {
                result = transfer(url, method, data, userAgent, stop);
            } catch (const std::exception &e) {
                result.error = e.what();
            }
            std::lock_guard guard(mutex);
            response = std::move(result);
            running = false;
        });
        return {};
    }
    std::string get(const std::string &url) {
        return start(url, "GET", {});
    }
    std::string head(const std::string &url) {
        return start(url, "HEAD", {});
    }
    std::string post(const std::string &url, const std::string &body) {
        return start(url, "POST", body);
    }
    std::string request() {
        std::lock_guard guard(mutex);
        if (!response.error.empty())
            setError(-29, response.error);
        std::string result;
        result.swap(response.body);
        return result;
    }
    bool progress() const {
        std::lock_guard guard(mutex);
        return running || !response.body.empty();
    }
    bool isRunning() const {
        std::lock_guard guard(mutex);
        return running;
    }
    std::string headers() const {
        std::lock_guard guard(mutex);
        return response.headers;
    }
    std::string code() const {
        std::lock_guard guard(mutex);
        return response.code;
    }
    std::string message() const {
        std::lock_guard guard(mutex);
        return response.error;
    }
    std::string userAgent() const {
        return agent;
    }
    void userAgent(const std::string &value) {
        agent = value;
    }
};
Http *factory() {
    return new Http;
}
std::string urlGet(const std::string &url) {
    auto result = transfer(url, "GET", {}, "BGT-Next/0.1");
    if (!result.error.empty())
        setError(-29, result.error);
    return result.body;
}
std::string urlPost(const std::string &url, const std::string &body) {
    auto result = transfer(url, "POST", body, "BGT-Next/0.1");
    if (!result.error.empty())
        setError(-29, result.error);
    return result.body;
}
std::string urlEncode(const std::string &data) {
    static const char digits[] = "0123456789abcdef";
    std::string result;
    for (unsigned char byte : data) {
        if ((byte >= 'a' && byte <= 'z') || (byte >= 'A' && byte <= 'Z') || (byte >= '0' && byte <= '9') ||
            byte == '-' || byte == '_' || byte == '.' || byte == '~')
            result.push_back(byte);
        else if (byte == ' ')
            result.push_back('+');
        else {
            result.push_back('%');
            result.push_back(digits[byte >> 4]);
            result.push_back(digits[byte & 15]);
        }
    }
    return result;
}
std::string urlDecode(const std::string &data) {
    auto digit = [](char c) {
        return c >= '0' && c <= '9'   ? c - '0'
               : c >= 'a' && c <= 'f' ? c - 'a' + 10
               : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                      : -1;
    };
    std::string result;
    for (size_t i = 0; i < data.size(); ++i) {
        if (data[i] == '+')
            result += ' ';
        else if (data[i] == '%' && i + 2 < data.size() && digit(data[i + 1]) >= 0 &&
                 digit(data[i + 2]) >= 0) {
            result.push_back(static_cast<char>(digit(data[i + 1]) * 16 + digit(data[i + 2])));
            i += 2;
        } else
            result += data[i];
    }
    return result;
}
} // namespace
void registerHttp(asIScriptEngine *e) {
    checked(e->RegisterObjectType("http", 0, asOBJ_REF), "http");
    checked(
        e->RegisterObjectBehaviour("http", asBEHAVE_FACTORY, "http@ f()", asFUNCTION(factory), asCALL_CDECL),
        "http factory");
    checked(e->RegisterObjectBehaviour("http", asBEHAVE_ADDREF, "void f()", asMETHOD(Http, addRef),
                                       asCALL_THISCALL),
            "http addref");
    checked(e->RegisterObjectBehaviour("http", asBEHAVE_RELEASE, "void f()", asMETHOD(Http, release),
                                       asCALL_THISCALL),
            "http release");
    auto method = [&](const char *d, asSFuncPtr f) {
        checked(e->RegisterObjectMethod("http", d, f, asCALL_THISCALL), d);
    };
    method("string get(const string &in)", asMETHOD(Http, get));
    method("string get_headers(const string &in)", asMETHOD(Http, head));
    method("string post(const string &in,const string &in)", asMETHOD(Http, post));
    method("string request()", asMETHOD(Http, request));
    method("bool get_progress() const property", asMETHOD(Http, progress));
    method("bool get_running() const property", asMETHOD(Http, isRunning));
    method("string get_headers() const property", asMETHOD(Http, headers));
    method("string get_return_code() const property", asMETHOD(Http, code));
    method("string get_message() const property", asMETHOD(Http, message));
    method("string get_user_agent() const property", asMETHODPR(Http, userAgent, () const, std::string));
    method("void set_user_agent(const string &in) property",
           asMETHODPR(Http, userAgent, (const std::string &), void));
    global(e, "string url_get(const string &in)", urlGet);
    global(e, "string url_post(const string &in,const string &in)", urlPost);
    global(e, "string url_encode(const string &in)", urlEncode);
    global(e, "string url_decode(const string &in)", urlDecode);
}
} // namespace bgt
