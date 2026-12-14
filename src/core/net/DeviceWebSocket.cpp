#include "DeviceWebSocket.h"

#include "HttpClient.h"
#include "../Utils/ThreadName.h"

#include <curl/curl.h>
#include <nlohmann/json.hpp>

#include <chrono>
#include <cstring>
#include <vector>

using json = nlohmann::json;
using namespace std::chrono_literals;

namespace {

constexpr size_t kRecvChunk = 16 * 1024;
// Idle tick: short enough that Stop() is quick, long enough to stay cheap.
constexpr auto kIdleTick = 25ms;

bool SendText(CURL* handle, const std::string& text) {
    size_t off = 0;
    while (off < text.size()) {
        size_t sent = 0;
        const unsigned flags = off == 0 ? CURLWS_TEXT : CURLWS_CONT;
        const CURLcode rc = curl_ws_send(handle, text.data() + off, text.size() - off,
                                         &sent, 0, flags);
        if (rc != CURLE_OK || sent == 0) return false;
        off += sent;
    }
    return true;
}

}  // namespace

DeviceWebSocket::~DeviceWebSocket() { Stop(); }

void DeviceWebSocket::Start(const std::string& url, const std::string& token,
                            bool insecure, MessageHandler onMessage,
                            RevokeHandler onRevoke) {
    Stop();
    {
        std::lock_guard<std::mutex> lk(mutex_);
        url_ = url;
        token_ = token;
        insecure_ = insecure;
        onMessage_ = std::move(onMessage);
        onRevoke_ = std::move(onRevoke);
        hasPendingStatus_ = false;
    }
    running_ = true;
    thread_ = std::thread(&DeviceWebSocket::Worker, this);
}

void DeviceWebSocket::Stop() {
    running_ = false;
    if (thread_.joinable()) {
        // The worker never blocks longer than the handshake timeout below or
        // one idle tick, so joining here cannot stall the caller for long.
        if (thread_.get_id() != std::this_thread::get_id()) thread_.join();
        else thread_.detach();
    }
    connected_ = false;
}

void DeviceWebSocket::PostStatus(int queueDepth, int64_t lastAckMs) {
    std::lock_guard<std::mutex> lk(mutex_);
    pendingQueue_ = queueDepth;
    pendingAckMs_ = lastAckMs;
    hasPendingStatus_ = true;
}

void DeviceWebSocket::Worker() {
    tcmt::SetCurrentThreadName("device-ws");
    // A cached token lets Start() open this channel before ProbeThread has
    // made its first HTTP call, so curl may not be initialised yet.
    if (!tcmt::net::GlobalInit()) return;
    std::string url, token;
    bool insecure = false;
    MessageHandler onMessage;
    RevokeHandler onRevoke;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        url = url_;
        token = token_;
        insecure = insecure_;
        onMessage = onMessage_;
        onRevoke = onRevoke_;
    }
    if (url.empty() || !tcmt::net::IsSafeToken(token)) return;

    auto backoff = 2s;
    while (running_) {
        CURL* handle = curl_easy_init();
        if (!handle) return;

        const std::string auth = "Authorization: Bearer " + token;
        curl_slist* headers = nullptr;
        headers = curl_slist_append(headers, auth.c_str());
        headers = curl_slist_append(headers, "Content-Type: application/json");

        curl_easy_setopt(handle, CURLOPT_URL, url.c_str());
        // 2 = perform the HTTP Upgrade and then hand the socket to the
        // WebSocket API instead of parsing a body.
        curl_easy_setopt(handle, CURLOPT_CONNECT_ONLY, 2L);
        curl_easy_setopt(handle, CURLOPT_HTTPHEADER, headers);
        // CONNECTTIMEOUT only bounds the TCP connect; the TLS/Upgrade
        // handshake after it needs its own cap so Stop() cannot wait forever.
        curl_easy_setopt(handle, CURLOPT_CONNECTTIMEOUT, 3L);
        curl_easy_setopt(handle, CURLOPT_TIMEOUT, 8L);
        curl_easy_setopt(handle, CURLOPT_NOSIGNAL, 1L);
        if (insecure) {
            curl_easy_setopt(handle, CURLOPT_SSL_VERIFYPEER, 0L);
            curl_easy_setopt(handle, CURLOPT_SSL_VERIFYHOST, 0L);
        }

        const CURLcode rc = curl_easy_perform(handle);
        if (rc == CURLE_OK) {
            connected_ = true;
            backoff = 2s;
            std::vector<char> buffer(kRecvChunk);
            std::string message;

            while (running_) {
                // Status goes out before the blocking-ish recv: recv returns
                // CURLE_AGAIN on an idle socket, so this loop still runs at
                // kIdleTick.
                json status;
                {
                    std::lock_guard<std::mutex> lk(mutex_);
                    if (hasPendingStatus_) {
                        // The server checks this token against the one the
                        // socket was opened with, so a hijacked socket cannot
                        // report status for another device.
                        status = {{"type", "status"},
                                  {"token", token},
                                  {"queue", pendingQueue_},
                                  {"lastAckMs", pendingAckMs_}};
                        hasPendingStatus_ = false;
                    }
                }
                if (!status.is_null() && !SendText(handle, status.dump())) break;

                size_t received = 0;
                const curl_ws_frame* meta = nullptr;
                const CURLcode got = curl_ws_recv(handle, buffer.data(), buffer.size(),
                                                  &received, &meta);
                if (got == CURLE_AGAIN) {
                    std::this_thread::sleep_for(kIdleTick);
                    continue;
                }
                if (got != CURLE_OK || !meta) break;

                if (meta->flags & CURLWS_CLOSE) break;
                if (meta->flags & CURLWS_PING) {
                    size_t sent = 0;
                    curl_ws_send(handle, buffer.data(), received, &sent, 0, CURLWS_PONG);
                    continue;
                }
                // libcurl sets CURLWS_TEXT on every fragment and CURLWS_CONT
                // on every fragment except the last. Accumulate until the
                // final fragment has no bytes left; parsing each chunk drops
                // large configs.
                if (meta->flags & CURLWS_BINARY) {
                    message.clear();
                    continue;
                }
                if (!(meta->flags & CURLWS_TEXT)) continue;
                message.append(buffer.data(), received);
                if (meta->flags & CURLWS_CONT) continue;
                if (meta->bytesleft > 0) continue;

                json parsed;
                try {
                    parsed = json::parse(message);
                } catch (...) {
                    message.clear();
                    continue;
                }
                const std::string type = parsed.value("type", "");
                if (type == "config") {
                    if (onMessage) onMessage(message);
                } else if (type == "revoke") {
                    if (onRevoke) onRevoke(parsed.value("reason", ""));
                    message.clear();
                    break;
                }
                message.clear();
            }
        }

        connected_ = false;
        curl_slist_free_all(headers);
        curl_easy_cleanup(handle);
        if (!running_) break;

        // Back off so a server that is down, or a token that was just
        // revoked, does not turn into a busy reconnect loop.
        for (std::chrono::milliseconds waited{0}; waited < backoff && running_;
             waited += kIdleTick) {
            std::this_thread::sleep_for(kIdleTick);
        }
        backoff = backoff < 30s ? backoff * 2 : 30s;
    }
    connected_ = false;
}
