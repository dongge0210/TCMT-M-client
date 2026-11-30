#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <thread>

// Long-lived device socket to the TCMT server. Registration and batch uploads
// stay on HTTP; this channel exists so the server can push a config revision
// or a revoke the moment an operator clicks, and so the agent can say "alive,
// queue depth N, last batch acked at T".
//
// One worker thread owns the curl handle and reconnects on its own. Callers
// only set connection parameters and queue a status line; nothing network
// related ever runs on the collector's thread.
class DeviceWebSocket {
public:
    // `message` is the raw text frame; the probe reuses its existing settings
    // parser, which understands the `{type:"config", cfg:{...}}` envelope.
    using MessageHandler = std::function<void(const std::string& message)>;
    using RevokeHandler = std::function<void(const std::string& reason)>;

    DeviceWebSocket() = default;
    ~DeviceWebSocket();
    DeviceWebSocket(const DeviceWebSocket&) = delete;
    DeviceWebSocket& operator=(const DeviceWebSocket&) = delete;

    // `url` is absolute (ws:// or wss://). Safe to call again with a rotated
    // token; the worker drops the old connection and reconnects.
    void Start(const std::string& url, const std::string& token, bool insecure,
               MessageHandler onMessage, RevokeHandler onRevoke);
    void Stop();

    // Queue the next status frame. Cheap and thread-safe; the worker sends it
    // on the live socket at its next tick.
    void PostStatus(int queueDepth, int64_t lastAckMs);
    bool Connected() const { return connected_.load(); }

private:
    void Worker();

    mutable std::mutex mutex_;
    std::string url_;
    std::string token_;
    bool insecure_ = false;
    MessageHandler onMessage_;
    RevokeHandler onRevoke_;
    int pendingQueue_ = -1;
    int64_t pendingAckMs_ = 0;
    bool hasPendingStatus_ = false;

    std::atomic<bool> running_{false};
    std::atomic<bool> connected_{false};
    std::thread thread_;
};
