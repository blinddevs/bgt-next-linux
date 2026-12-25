// POSIX implementation of the WinHTTP subset http.cpp uses: a small HTTP/1.1
// client over sockets, with TLS through libssl loaded with dlopen so the binary
// still starts on a machine without OpenSSL.
#include "winhttp.h"

#include <arpa/inet.h>
#include <dlfcn.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

namespace {

struct Session {
    int kind = 1;
    std::string agent;
    int timeouts[4]{60000, 60000, 60000, 60000};
};

struct Connection {
    int kind = 2;
    Session *session = nullptr;
    std::string host;
    int port = 80;
};

struct Request {
    int kind = 3;
    Connection *connection = nullptr;
    std::string verb = "GET";
    std::string path = "/";
    bool secure = false;
    std::string headers;
    std::string body;
    bool sent = false;
    int code = 0;
    std::string rawHeaders;
    std::string responseBody;
    std::size_t readPosition = 0;
};

// ------------------------------------------------------------------ TLS bits
struct Tls {
    bool tried = false;
    bool available = false;
    void *library = nullptr;
    void *(*clientMethod)() = nullptr;
    void *(*contextNew)(const void *) = nullptr;
    void (*contextFree)(void *) = nullptr;
    void *(*newConnection)(void *) = nullptr;
    void (*freeConnection)(void *) = nullptr;
    int (*setFd)(void *, int) = nullptr;
    int (*connect)(void *) = nullptr;
    int (*write)(void *, const void *, int) = nullptr;
    int (*read)(void *, void *, int) = nullptr;
    int (*shutdown)(void *) = nullptr;

    static Tls &instance() {
        static Tls tls;
        if (!tls.tried) {
            tls.tried = true;
            tls.library = dlopen("libssl.so.3", RTLD_NOW);
            if (!tls.library)
                tls.library = dlopen("libssl.so", RTLD_NOW);
            if (tls.library) {
                tls.clientMethod = reinterpret_cast<void *(*)()>(dlsym(tls.library, "TLS_client_method"));
                tls.contextNew = reinterpret_cast<void *(*)(const void *)>(dlsym(tls.library, "SSL_CTX_new"));
                tls.contextFree = reinterpret_cast<void (*)(void *)>(dlsym(tls.library, "SSL_CTX_free"));
                tls.newConnection = reinterpret_cast<void *(*)(void *)>(dlsym(tls.library, "SSL_new"));
                tls.freeConnection = reinterpret_cast<void (*)(void *)>(dlsym(tls.library, "SSL_free"));
                tls.setFd = reinterpret_cast<int (*)(void *, int)>(dlsym(tls.library, "SSL_set_fd"));
                tls.connect = reinterpret_cast<int (*)(void *)>(dlsym(tls.library, "SSL_connect"));
                tls.write = reinterpret_cast<int (*)(void *, const void *, int)>(dlsym(tls.library, "SSL_write"));
                tls.read = reinterpret_cast<int (*)(void *, void *, int)>(dlsym(tls.library, "SSL_read"));
                tls.shutdown = reinterpret_cast<int (*)(void *)>(dlsym(tls.library, "SSL_shutdown"));
                tls.available = tls.clientMethod && tls.contextNew && tls.contextFree && tls.newConnection &&
                                tls.freeConnection && tls.setFd && tls.connect && tls.write && tls.read;
            }
        }
        return tls;
    }
};

// ------------------------------------------------------------- URL cracking
thread_local std::wstring urlStorage;

void assignPart(LPWSTR &target, DWORD &length, std::size_t start, std::size_t count) {
    target = urlStorage.data() + start;
    length = static_cast<DWORD>(count);
}

bool lowerStartsWith(const std::wstring &value, std::size_t at, const wchar_t *prefix) {
    std::size_t index = 0;
    while (prefix[index]) {
        if (at + index >= value.size())
            return false;
        wchar_t left = value[at + index], right = prefix[index];
        if (left >= L'A' && left <= L'Z')
            left = static_cast<wchar_t>(left - L'A' + L'a');
        if (left != right)
            return false;
        ++index;
    }
    return true;
}

std::string narrow(const wchar_t *text, std::size_t length) {
    std::string result;
    result.reserve(length);
    for (std::size_t i = 0; i < length; ++i) {
        wchar_t c = text[i];
        if (c < 0x80)
            result.push_back(static_cast<char>(c));
        else if (c < 0x800) {
            result.push_back(static_cast<char>(0xC0 | (c >> 6)));
            result.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            result.push_back(static_cast<char>(0xE0 | (c >> 12)));
            result.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            result.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    return result;
}

// --------------------------------------------------------------- networking
struct Socket {
    int fd = -1;
    void *context = nullptr;
    void *ssl = nullptr;
    ~Socket() { close(); }
    void close() {
        auto &tls = Tls::instance();
        if (ssl) {
            if (tls.shutdown)
                tls.shutdown(ssl);
            tls.freeConnection(ssl);
            ssl = nullptr;
        }
        if (context) {
            tls.contextFree(context);
            context = nullptr;
        }
        if (fd >= 0) {
            ::close(fd);
            fd = -1;
        }
    }
    bool connectTo(const std::string &host, int port, int timeoutMs) {
        addrinfo hints{};
        hints.ai_family = AF_UNSPEC;
        hints.ai_socktype = SOCK_STREAM;
        addrinfo *found = nullptr;
        if (getaddrinfo(host.c_str(), std::to_string(port).c_str(), &hints, &found) != 0 || !found) {
            SetLastError(ERROR_ACCESS_DENIED);
            return false;
        }
        for (addrinfo *entry = found; entry; entry = entry->ai_next) {
            fd = ::socket(entry->ai_family, entry->ai_socktype, entry->ai_protocol);
            if (fd < 0)
                continue;
            timeval value{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
            setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &value, sizeof(value));
            setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &value, sizeof(value));
            if (::connect(fd, entry->ai_addr, entry->ai_addrlen) == 0)
                break;
            ::close(fd);
            fd = -1;
        }
        freeaddrinfo(found);
        if (fd < 0) {
            SetLastError(ERROR_ACCESS_DENIED);
            return false;
        }
        return true;
    }
    bool startTls(const std::string &host) {
        auto &tls = Tls::instance();
        if (!tls.available) {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return false;
        }
        context = tls.contextNew(tls.clientMethod());
        if (!context)
            return false;
        ssl = tls.newConnection(context);
        if (!ssl)
            return false;
        if (tls.setFd(ssl, fd) != 1)
            return false;
        // SNI is set through the context in modern OpenSSL only when the caller
        // asks for it; a plain TLS handshake to a host is enough for the servers
        // this client talks to.
        (void)host;
        if (tls.connect(ssl) != 1) {
            SetLastError(ERROR_ACCESS_DENIED);
            return false;
        }
        return true;
    }
    bool writeAll(const std::string &data) {
        std::size_t sent = 0;
        while (sent < data.size()) {
            int written = ssl ? Tls::instance().write(ssl, data.data() + sent,
                                                      static_cast<int>(data.size() - sent))
                              : static_cast<int>(::send(fd, data.data() + sent, data.size() - sent, 0));
            if (written <= 0) {
                SetLastError(ERROR_ACCESS_DENIED);
                return false;
            }
            sent += static_cast<std::size_t>(written);
        }
        return true;
    }
    int readSome(char *buffer, int size) {
        if (ssl)
            return Tls::instance().read(ssl, buffer, size);
        return static_cast<int>(::recv(fd, buffer, size, 0));
    }
};

bool perform(Request *request) {
    auto *connection = request->connection;
    Socket socket;
    if (!socket.connectTo(connection->host, connection->port, connection->session->timeouts[1]))
        return false;
    if (request->secure && !socket.startTls(connection->host))
        return false;
    std::string head = request->verb + " " + request->path + " HTTP/1.1\r\nHost: " + connection->host;
    if (!(request->secure ? connection->port == 443 : connection->port == 80))
        head += ":" + std::to_string(connection->port);
    head += "\r\nConnection: close\r\nUser-Agent: " + connection->session->agent + "\r\n";
    if (!request->headers.empty()) {
        head += request->headers;
        if (head.size() < 2 || head.compare(head.size() - 2, 2, "\r\n") != 0)
            head += "\r\n";
    }
    if (!request->body.empty() || request->verb == "POST")
        head += "Content-Length: " + std::to_string(request->body.size()) + "\r\n";
    head += "\r\n";
    if (!socket.writeAll(head + request->body))
        return false;
    std::string raw;
    char buffer[16384];
    while (true) {
        int got = socket.readSome(buffer, sizeof(buffer));
        if (got <= 0)
            break;
        raw.append(buffer, static_cast<std::size_t>(got));
        auto headerEnd = raw.find("\r\n\r\n");
        if (headerEnd != std::string::npos) {
            auto lengthAt = raw.find("content-length:");
            auto lengthAtUpper = raw.find("Content-Length:");
            if (lengthAt == std::string::npos && lengthAtUpper == std::string::npos)
                continue; // no length: read to end of stream
            auto at = lengthAt != std::string::npos ? lengthAt : lengthAtUpper;
            auto lineEnd = raw.find("\r\n", at);
            if (lineEnd == std::string::npos)
                continue;
            auto length = std::strtoul(raw.c_str() + at + 15, nullptr, 10);
            if (raw.size() >= headerEnd + 4 + length)
                break;
        }
    }
    if (raw.empty()) {
        SetLastError(ERROR_ACCESS_DENIED);
        return false;
    }
    auto headerEnd = raw.find("\r\n\r\n");
    std::string headPart = headerEnd == std::string::npos ? raw : raw.substr(0, headerEnd + 4);
    std::string bodyPart = headerEnd == std::string::npos ? std::string{} : raw.substr(headerEnd + 4);
    // de-chunk if the server used chunked transfer coding
    if (headPart.find("chunked") != std::string::npos) {
        std::string decoded;
        std::size_t at = 0;
        while (at < bodyPart.size()) {
            auto lineEnd = bodyPart.find("\r\n", at);
            if (lineEnd == std::string::npos)
                break;
            auto size = std::strtoul(bodyPart.c_str() + at, nullptr, 16);
            at = lineEnd + 2;
            if (size == 0)
                break;
            if (at + size > bodyPart.size())
                size = bodyPart.size() - at;
            decoded.append(bodyPart, at, size);
            at += size + 2;
        }
        bodyPart = decoded;
    }
    request->rawHeaders = headPart;
    request->responseBody = bodyPart;
    auto space = headPart.find(' ');
    if (space != std::string::npos)
        request->code = std::atoi(headPart.c_str() + space + 1);
    request->sent = true;
    request->readPosition = 0;
    return true;
}

std::wstring widen(const std::string &text) {
    std::wstring result;
    result.reserve(text.size());
    for (unsigned char c : text)
        result.push_back(static_cast<wchar_t>(c));
    return result;
}

} // namespace

extern "C" {

HINTERNET WinHttpOpen(LPCWSTR agent, DWORD accessType, LPCWSTR proxy, LPCWSTR bypass, DWORD flags) {
    (void)accessType;
    (void)proxy;
    (void)bypass;
    (void)flags;
    auto *session = new Session;
    if (agent)
        session->agent = narrow(agent, std::wcslen(agent));
    return session;
}

BOOL WinHttpSetTimeouts(HINTERNET session, int resolve, int connect, int send, int receive) {
    auto *value = static_cast<Session *>(session);
    if (!value)
        return FALSE;
    value->timeouts[0] = resolve;
    value->timeouts[1] = connect;
    value->timeouts[2] = send;
    value->timeouts[3] = receive;
    return TRUE;
}

BOOL WinHttpCrackUrl(LPCWSTR url, DWORD length, DWORD flags, URL_COMPONENTS *parts) {
    (void)flags;
    if (!url || !parts)
        return FALSE;
    urlStorage.assign(url, length ? length : std::wcslen(url));
    auto &value = urlStorage;
    std::size_t at = 0;
    bool secure = false;
    if (lowerStartsWith(value, at, L"https://")) {
        secure = true;
        at += 8;
    } else if (lowerStartsWith(value, at, L"http://")) {
        at += 7;
    } else {
        return FALSE;
    }
    std::size_t hostStart = at;
    while (at < value.size() && value[at] != L'/' && value[at] != L'?' && value[at] != L':')
        ++at;
    std::size_t hostEnd = at;
    int port = secure ? 443 : 80;
    if (at < value.size() && value[at] == L':') {
        ++at;
        std::size_t portStart = at;
        while (at < value.size() && value[at] >= L'0' && value[at] <= L'9')
            ++at;
        if (at > portStart)
            port = std::stoi(value.substr(portStart, at - portStart));
    }
    std::size_t pathStart = at;
    std::size_t extraStart = value.size();
    for (std::size_t i = at; i < value.size(); ++i) {
        if (value[i] == L'?' || value[i] == L'#') {
            extraStart = i;
            break;
        }
    }
    std::size_t pathEnd = extraStart;
    parts->nScheme = secure ? INTERNET_SCHEME_HTTPS : INTERNET_SCHEME_HTTP;
    parts->nPort = port;
    assignPart(parts->lpszHostName, parts->dwHostNameLength, hostStart, hostEnd - hostStart);
    assignPart(parts->lpszUrlPath, parts->dwUrlPathLength, pathStart, pathEnd - pathStart);
    if (extraStart < value.size())
        assignPart(parts->lpszExtraInfo, parts->dwExtraInfoLength, extraStart, value.size() - extraStart);
    else {
        parts->lpszExtraInfo = nullptr;
        parts->dwExtraInfoLength = 0;
    }
    return TRUE;
}

HINTERNET WinHttpConnect(HINTERNET session, LPCWSTR host, int port, DWORD reserved) {
    (void)reserved;
    auto *value = static_cast<Session *>(session);
    if (!value || !host)
        return nullptr;
    auto *connection = new Connection;
    connection->session = value;
    connection->host = narrow(host, std::wcslen(host));
    connection->port = port;
    return connection;
}

HINTERNET WinHttpOpenRequest(HINTERNET connection, LPCWSTR verb, LPCWSTR path, LPCWSTR version, LPCWSTR referer,
                             LPCWSTR *acceptTypes, DWORD flags) {
    (void)version;
    (void)referer;
    (void)acceptTypes;
    auto *value = static_cast<Connection *>(connection);
    if (!value)
        return nullptr;
    auto *request = new Request;
    request->connection = value;
    request->verb = verb ? narrow(verb, std::wcslen(verb)) : "GET";
    request->path = path ? narrow(path, std::wcslen(path)) : "/";
    request->secure = (flags & WINHTTP_FLAG_SECURE) != 0;
    return request;
}

BOOL WinHttpSendRequest(HINTERNET request, LPCWSTR headers, DWORD headersLength, LPVOID optional, DWORD optionalLength,
                        DWORD totalLength, ULONG_PTR context) {
    (void)totalLength;
    (void)context;
    auto *value = static_cast<Request *>(request);
    if (!value)
        return FALSE;
    if (headers) {
        auto length = headersLength == static_cast<DWORD>(-1) ? std::wcslen(headers) : headersLength;
        value->headers = narrow(headers, length);
    }
    if (optional && optionalLength)
        value->body.assign(static_cast<const char *>(optional), optionalLength);
    return TRUE;
}

BOOL WinHttpReceiveResponse(HINTERNET request, LPVOID reserved) {
    (void)reserved;
    auto *value = static_cast<Request *>(request);
    if (!value)
        return FALSE;
    return perform(value) ? TRUE : FALSE;
}

BOOL WinHttpQueryHeaders(HINTERNET request, DWORD infoLevel, LPCWSTR name, LPVOID buffer, DWORD *size, DWORD *index) {
    (void)name;
    (void)index;
    auto *value = static_cast<Request *>(request);
    if (!value || !size)
        return FALSE;
    if (infoLevel & WINHTTP_QUERY_FLAG_NUMBER) {
        if (!buffer) {
            *size = sizeof(DWORD);
            return TRUE;
        }
        if (*size < sizeof(DWORD))
            return FALSE;
        *reinterpret_cast<DWORD *>(buffer) = static_cast<DWORD>(value->code);
        *size = sizeof(DWORD);
        return TRUE;
    }
    auto text = widen(value->rawHeaders);
    auto bytes = (text.size() + 1) * sizeof(wchar_t);
    if (!buffer) {
        *size = static_cast<DWORD>(bytes);
        return TRUE;
    }
    if (*size < bytes)
        return FALSE;
    std::memcpy(buffer, text.c_str(), bytes);
    *size = static_cast<DWORD>(bytes);
    return TRUE;
}

BOOL WinHttpReadData(HINTERNET request, LPVOID buffer, DWORD size, DWORD *read) {
    auto *value = static_cast<Request *>(request);
    if (!value || !buffer || !read)
        return FALSE;
    auto remaining = value->responseBody.size() - value->readPosition;
    auto count = remaining < size ? remaining : size;
    if (count) {
        std::memcpy(buffer, value->responseBody.data() + value->readPosition, count);
        value->readPosition += count;
    }
    *read = static_cast<DWORD>(count);
    return TRUE;
}

BOOL WinHttpCloseHandle(HINTERNET handle) {
    if (!handle)
        return FALSE;
    // Every handle starts with its kind, so the three kinds can share one close.
    switch (*static_cast<int *>(handle)) {
    case 3:
        delete static_cast<Request *>(handle);
        break;
    case 2:
        delete static_cast<Connection *>(handle);
        break;
    default:
        delete static_cast<Session *>(handle);
        break;
    }
    return TRUE;
}

} // extern "C"
