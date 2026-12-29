#if !defined(_WIN32) && !defined(_WIN64)
#include "MotionHTTPServer.h"
#include "../Utils/Logger.h"
#include "../Utils/ThreadName.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <poll.h>
#include <cerrno>
#include <unistd.h>
#include <cstring>
#include <sstream>
#include <chrono>

bool MotionHTTPServer::Start(int port, Handler handler) {
    _handler = std::move(handler);
    const int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) { Logger::Error("MotionHTTPServer: socket failed"); return false; }

    int opt = 1;
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = htons(port);

    if (bind(fd, (sockaddr*)&addr, sizeof(addr)) < 0) {
        Logger::Error("MotionHTTPServer: bind failed"); close(fd); return false;
    }
    if (listen(fd, 64) < 0) {
        Logger::Error("MotionHTTPServer: listen failed"); close(fd); return false;
    }
    _fd = fd;
    _running = true;
    _thread = std::thread(&MotionHTTPServer::AcceptLoop, this);
    Logger::Info(std::string("MotionHTTPServer: listening on 127.0.0.1:") + std::to_string(port));
    return true;
}

void MotionHTTPServer::Stop() {
    _running = false;
    const int fd = _fd.load();
    if (fd >= 0) shutdown(fd, SHUT_RDWR);
    if (_thread.joinable()) _thread.join();
    const int stale = _fd.exchange(-1);
    if (stale >= 0) close(stale);
}

// Current connected HTTP clients (incremented on accept, decremented on close).
std::atomic<int> s_connCount{0};
// Monotonic microseconds of the most recent request (for "recently active").
std::atomic<int64_t> s_lastRequestUs{0};

static int64_t NowUs() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

int MotionHTTPServer::OpenClients() const {
    return s_connCount.load();
}

int MotionHTTPServer::ActiveClients() const {
    int open = s_connCount.load();
    if (open > 0) return open;
    int64_t last = s_lastRequestUs.load();
    if (last > 0 && (NowUs() - last) < 2'000'000) return 1;
    return 0;
}

static bool SendAll(int fd, const char* data, size_t len) {
#ifdef MSG_NOSIGNAL
    constexpr int flags = MSG_NOSIGNAL;
#else
    constexpr int flags = 0;
#endif
    size_t sent = 0;
    while (sent < len) {
        const ssize_t n = send(fd, data + sent, len - sent, flags);
        if (n > 0) { sent += static_cast<size_t>(n); continue; }
        if (n < 0 && errno == EINTR) continue;
        return false;
    }
    return true;
}

void MotionHTTPServer::AcceptLoop() {
    tcmt::SetCurrentThreadName("motion-http");
    while (_running) {
        // Poll the listening socket with a timeout so Stop() is prompt and a
        // connection flood cannot spin this loop.
        const int listenFd = _fd.load();
        if (listenFd < 0) break;
        pollfd listenPoll{listenFd, POLLIN, 0};
        if (poll(&listenPoll, 1, 500) <= 0) continue;

        sockaddr_in client{};
        socklen_t len = sizeof(client);
        int clientFd = accept(listenFd, (sockaddr*)&client, &len);
        if (clientFd < 0) continue;
        s_connCount++;

        // Browsers open speculative/preconnect sockets that never send a
        // request. Wait briefly for the request headers, then drop them so
        // one idle socket cannot stall the single-threaded loop.
        pollfd clientPoll{clientFd, POLLIN, 0};
        if (poll(&clientPoll, 1, 500) <= 0) {
            s_connCount--;
            close(clientFd);
            continue;
        }
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 300 * 1000;
        setsockopt(clientFd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

        // Read request
        char buf[4096] = {};
        ssize_t n = recv(clientFd, buf, sizeof(buf) - 1, 0);
        if (n <= 0) { s_connCount--; close(clientFd); continue; }
        buf[n] = '\0';
        s_lastRequestUs.store(NowUs());

        // Parse first line: METHOD /path HTTP/1.x
        std::string method, path;
        const char* p = buf;
        while (*p && *p != ' ') method += *p++;
        if (*p == ' ') p++;
        while (*p && *p != ' ') path += *p++;

        // Normalize: strip query string and trailing slash so
        // "/sensors/motion?x=1" and "/sensors/motion/" both match.
        size_t q = path.find('?');
        if (q != std::string::npos) path.resize(q);
        while (path.size() > 1 && path.back() == '/') path.pop_back();

        // Handle CORS preflight (OPTIONS)
        if (method == "OPTIONS") {
            std::string r = "HTTP/1.1 204 No Content\r\n"
                "Access-Control-Allow-Origin: *\r\n"
                "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
                "Access-Control-Allow-Headers: Content-Type\r\n"
                "Access-Control-Max-Age: 86400\r\n"
                "Content-Length: 0\r\n"
                "Connection: close\r\n\r\n";
            SendAll(clientFd, r.c_str(), r.size());
            s_connCount--;
            close(clientFd);
            continue;
        }

        // Call handler
        std::string body = _handler(method, path);

        // Build response with CORS
        std::ostringstream resp;
        resp << "HTTP/1.1 200 OK\r\n"
             << "Content-Type: application/json\r\n"
             << "Access-Control-Allow-Origin: *\r\n"
             << "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
             << "Access-Control-Allow-Headers: Content-Type\r\n"
             << "Content-Length: " << body.size() << "\r\n"
             << "Connection: close\r\n"
             << "\r\n"
             << body;

        std::string r = resp.str();
        SendAll(clientFd, r.c_str(), r.size());
        s_connCount--;
        close(clientFd);
    }
}

std::string MotionHTTPServer::BuildResponse(int, const std::string& body, const std::string&) {
    return body;
}
#endif
