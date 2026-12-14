// MSVC deprecation noise suppression (must come before any includes)
#ifdef _MSC_VER
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "ServerProbe.h"
#include "Utils/Logger.h"
#include "net/HttpClient.h"
#include "Utils/ThreadName.h"
#include "nlohmann/json.hpp"

#ifdef _WIN32
#include <winsock2.h>
#include <direct.h>
#else
#include <unistd.h>
#include <sys/stat.h>
#endif
#include <algorithm>
#include <map>
#include <utility>
#include <vector>
#include <fcntl.h>
#include <cstdio>
#include <cstdlib>
#include <thread>
#include <chrono>
#include <fstream>
#include <random>

using json = nlohmann::json;

// While a 403 has us blocked, retry at this cadence instead of every loop.
static constexpr auto kBlockedRetryInterval = std::chrono::seconds(60);

// Samples kept in memory until the server accepts them. Covers the waiting
// period before registration and any failed uploads; 300 samples is about
// five minutes at the default 2 s upload interval (and 300 s at 1 Hz).
static constexpr size_t kSampleCapacity = 300;

// Small platform shims: winsock on Windows, POSIX elsewhere.
#ifdef _WIN32
static int MakeDir(const std::string& p) { return _mkdir(p.c_str()); }
#else
static int MakeDir(const std::string& p) { return mkdir(p.c_str(), 0755); }
#endif

// Parse "http(s)://host[:port][/base/path]". Bare "host:port" is accepted.
static bool ParseServerUrl(const std::string& url, std::string& host, int& port,
                           std::string& base, bool& https) {
    std::string s = url;
    https = (s.rfind("https://", 0) == 0);
    if (s.rfind("http://", 0) != 0 && !https) s = "http://" + s;

    const size_t hostStart = https ? 8 : 7; // after "https://" / "http://"
    size_t hostEnd = s.find_first_of("/?", hostStart);
    if (hostEnd == std::string::npos) hostEnd = s.size();

    const std::string hostPort = s.substr(hostStart, hostEnd - hostStart);
    const size_t colon = hostPort.rfind(':');
    if (colon != std::string::npos) {
        host = hostPort.substr(0, colon);
        port = std::atoi(hostPort.c_str() + colon + 1);
        if (port <= 0 || port > 65535) port = https ? 443 : 8080;
    } else {
        host = hostPort;
        port = https ? 443 : 8080;
    }

    base = (hostEnd < s.size()) ? s.substr(hostEnd) : "";
    while (base.size() > 1 && base.back() == '/') base.pop_back();
    return !host.empty();
}

// ── Client identity (persisted, per-server) ─────────────────────────
// Kept in ~/.tcmt/client.json so device identity survives restarts, IP
// changes, and NAT rebinds. Identity is a random clientKey, not a hostname,
// so different machines never collide on a shared/public server.
static std::string ClientConfigPath() {
#ifdef _WIN32
    const char* home = std::getenv("USERPROFILE");
    return home ? std::string(home) + "\\.tcmt\\client.json" : "C:\\tcmt_client.json";
#else
    const char* home = std::getenv("HOME");
    return home ? std::string(home) + "/.tcmt/client.json" : "/tmp/tcmt_client.json";
#endif
}

static std::string GenClientKey() {
    static const char hex[] = "0123456789abcdef";
    static thread_local std::mt19937 rng(std::random_device{}());
    std::string key = "tcmtc_";
    for (int i = 0; i < 12; ++i) key += hex[rng() % 16];
    return key;
}

static void LoadClientIdentity(const std::string& serverUrl,
                               std::string& clientKey,
                               std::string& id, std::string& token,
                               int& intervalSec) {
    intervalSec = 0;
    std::ifstream f(ClientConfigPath());
    if (!f) return;
    try {
        json cfg = json::parse(f);
        clientKey = cfg.value("clientKey", "");
        if (cfg.contains("servers") && cfg["servers"].contains(serverUrl)) {
            const json& entry = cfg["servers"][serverUrl];
            id = entry.value("id", "");
            token = entry.value("token", "");
            intervalSec = entry.value("intervalSec", 0);
        }
    } catch (...) { /* corrupt file — will rewrite */ }
}

// One writer at a time: the probe saves the identity from the upload thread
// while an identity reset can clear it from the caller's thread.
static std::mutex g_identityFileMutex;

static void SaveClientIdentity(const std::string& serverUrl,
                               const std::string& clientKey,
                               const std::string& id, const std::string& token,
                               int intervalSec) {
    try {
        json cfg = json::object();
        {
            std::ifstream f(ClientConfigPath());
            if (f) { try { cfg = json::parse(f); } catch (...) { cfg = json::object(); } }
        }
        cfg["clientKey"] = clientKey;
        cfg["servers"][serverUrl] = {
            {"id", id}, {"token", token}, {"intervalSec", intervalSec}};
        const std::string path = ClientConfigPath();
        const std::string dir = path.substr(0, path.find_last_of("/\\"));
        MakeDir(dir);
        // Write beside the real file and rename over it: a crash mid-write
        // must not leave a half-written identity behind, because the next
        // start reads whatever is there and treats it as the truth.
        const std::string temp = path + ".tmp";
        {
            std::ofstream f(temp, std::ios::trunc);
            if (!f) return;
            f << cfg.dump(2);
            if (!f.good()) return;
        }
#ifndef _WIN32
        // The file holds device tokens; keep it private to this user.
        ::chmod(temp.c_str(), 0600);
#endif
        std::rename(temp.c_str(), path.c_str());
    } catch (...) { /* non-fatal */ }
}

// ── ServerProbe ─────────────────────────────────────────────────────

std::string ServerProbe::UrlFor(const std::string& path) const {
    return std::string(useTls_ ? "https://" : "http://") + serverHost_ + ":"
           + std::to_string(serverPort_) + basePath_ + path;
}

std::string ServerProbe::WebSocketUrl() const {
    return std::string(useTls_ ? "wss://" : "ws://") + serverHost_ + ":"
           + std::to_string(serverPort_) + basePath_ + "/api/device/ws";
}

void ServerProbe::StartDeviceChannel(const std::string& token) {
    if (token.empty()) return;
    ws_.Start(WebSocketUrl(), token, insecure_,
              [this](const std::string& message) {
                  // The server reuses the `{type:"config", cfg:{...}}` shape;
                  // the HTTP response parser already knows how to read it.
                  ApplyServerSettings(message);
              },
              [this](const std::string& reason) {
                  // A frame on the socket is not proof of revocation: on a
                  // plaintext ws:// deployment anyone on the path can inject
                  // one. Treat it as a hint and let the next probe cycle ask
                  // the authenticated HTTP API, which is the authority. The
                  // socket is closing itself, so this must not call
                  // ClearIdentity()/Stop() from the channel's own thread.
                  Logger::Warn("ServerProbe: device channel reported a revoke"
                               + (reason.empty() ? std::string() : " (" + reason + ")")
                               + ", confirming over HTTP");
                  revokePending_.store(true);
                  RequestFlush();   // wake the probe loop now, not in 2 s
              });
}

int ServerProbe::CheckTokenStillValid(const std::string& token) {
    // An empty batch still authenticates: the server rejects a token that was
    // disabled, retired, or rotated before it looks at `samples`.
    const std::string body =
        "{\"token\":\"" + token + "\",\"samples\":[]}";
    tcmt::net::HttpOptions opts;
    opts.insecure = insecure_;
    opts.timeoutSec = 10;
    const tcmt::net::HttpResponse reply =
        tcmt::net::Post(UrlFor("/api/ingest"), body, opts);
    return static_cast<int>(reply.status);
}

void ServerProbe::DropRevokedIdentity() {
    std::string url, key;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        ++identityGen_;
        token_.clear();
        deviceId_.clear();
        url = serverUrl_;
        key = clientKey_;
    }
    if (!url.empty()) {
        std::lock_guard<std::mutex> fileLock(g_identityFileMutex);
        SaveClientIdentity(url, key, "", "", 0);
    }
    reRegister_.store(true);
}

bool ServerProbe::Start(const std::string& serverUrl) {
#ifdef _WIN32
    // Winsock init (once per process).
    static const bool s_wsaReady = [] {
        WSADATA wsa;
        return WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    }();
    if (!s_wsaReady) {
        Logger::Error("ServerProbe: WSAStartup failed");
        return false;
    }
#endif
    serverUrl_ = serverUrl;
    if (!ParseServerUrl(serverUrl, serverHost_, serverPort_, basePath_, useTls_)) {
        Logger::Warn("ServerProbe: invalid server URL: " + serverUrl);
        return false;
    }
    // Restore or create the stable client identity.
    int registeredIntervalSec = 0;
    LoadClientIdentity(serverUrl_, clientKey_, deviceId_, token_, registeredIntervalSec);
    if (clientKey_.empty()) clientKey_ = GenClientKey();
    // The token goes into an Authorization header verbatim. A hand-edited
    // client.json must not be able to append headers or split the request.
    if (!token_.empty() && !tcmt::net::IsSafeToken(token_)) {
        Logger::Warn("ServerProbe: cached token has invalid characters, re-registering");
        token_.clear();
    }

    // The server sizes its offline threshold from the `intervalSec` reported
    // at registration. A cached token was issued for the old cadence, so drop
    // it when the interval changed: ProbeThread then registers again and the
    // server learns the new value. (Same path as a 401 re-registration.)
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (!token_.empty() && registeredIntervalSec > 0
            && registeredIntervalSec != uploadIntervalSec_) {
            Logger::Info("ServerProbe: upload interval changed ("
                         + std::to_string(registeredIntervalSec) + "s -> "
                         + std::to_string(uploadIntervalSec_)
                         + "s), re-registering");
            token_.clear();
        }
    }

    // Static register payload fields.
    deviceName_ = "TCMT-M on " + [] {
        char h[256];
        if (gethostname(h, sizeof(h)) == 0) return std::string(h);
        return std::string("unknown");
    }();
#ifdef _WIN32
    os_ = "Windows";
#else
    os_ = "macOS";
#endif
    model_ = "TCMT-M";

    blocked_ = false;  // a new target starts unblocked
    if (!token_.empty()) StartDeviceChannel(token_);
    running_ = true;
    thread_ = std::thread(&ServerProbe::ProbeThread, this);
    Logger::Info("ServerProbe: started, target " + serverUrl
                 + (useTls_ ? " (TLS)" : "")
                 + (token_.empty() ? ", registering..." : ", cached identity"));
    return true;
}

void ServerProbe::Stop() {
    running_ = false;
    ws_.Stop();
    // Do NOT join: ProbeThread may be blocked inside a network call (TCP
    // connect to an unreachable host can take minutes on macOS). Joining
    // here would freeze the monitor loop that calls Stop(). The thread
    // checks running_ every 2s and exits on its own.
    if (thread_.joinable()) thread_.detach();
}

void ServerProbe::StopAndJoin() {
    running_ = false;
    ws_.Stop();
    if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id()) {
        thread_.join();
    }
}

std::string ServerProbe::Token() const {
    std::lock_guard<std::mutex> lk(mutex_);
    return token_;
}

void ServerProbe::SetEnrollCode(const std::string& code) {
    std::lock_guard<std::mutex> lk(mutex_);
    enrollCode_ = code;
}

int64_t ServerProbe::LastAckAgeSec() const {
    std::lock_guard<std::mutex> lk(mutex_);
    if (lastAckMs_ <= 0) return -1;
    const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
    const int64_t age = (nowMs - lastAckMs_) / 1000;
    return age < 0 ? 0 : age;
}

void ServerProbe::ClearIdentity() {
    ws_.Stop();
    std::string url, key;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        ++identityGen_;  // invalidate any registration response still in flight
        token_.clear();
        deviceId_.clear();
        url = serverUrl_;
        key = clientKey_;
    }
    // Outside the state lock, and after it: the file lock is always taken
    // after this one, never around it.
    if (!url.empty()) {
        std::lock_guard<std::mutex> fileLock(g_identityFileMutex);
        SaveClientIdentity(url, key, "", "", 0);
    }
    Logger::Info("ServerProbe: identity cleared (enrollment changed)");
}

void ServerProbe::SetSections(std::vector<std::string> sections) {
    std::lock_guard<std::mutex> lk(mutex_);
    sections_ = std::move(sections);
}

void ServerProbe::SetOnServerSettings(std::function<void(const ServerSettings&)> callback) {
    std::lock_guard<std::mutex> lk(mutex_);
    onSettings_ = std::move(callback);
}

// The server answers every accepted request with the settings it wants this
// device to run. Applying them here — and not in the collector — keeps the
// upload cadence and the replay policy inside the component that owns them;
// the collector only hears about the sections it should stop sampling.
void ServerProbe::ApplyServerSettings(const std::string& response) {
    json parsed;
    try {
        parsed = json::parse(response);
    } catch (...) {
        return;  // a server that predates the envelope, or a proxy's error page
    }
    if (!parsed.is_object() || !parsed.contains("cfg") || !parsed["cfg"].is_object()) return;
    const json& cfg = parsed["cfg"];

    // Every read below is type-checked: the envelope arrives from the network,
    // and a ``value()`` on a mistyped field throws straight out of the upload
    // thread.
    if (!cfg.contains("rev") || !cfg["rev"].is_string()) return;
    ServerSettings settings;
    settings.rev = cfg["rev"].get<std::string>();
    if (settings.rev.empty()) return;

    std::function<void(const ServerSettings&)> callback;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        if (settings.rev == appliedRev_) return;  // nothing new since last time
        appliedRev_ = settings.rev;

        settings.intervalSec = cfg.contains("intervalSec") && cfg["intervalSec"].is_number_integer()
                                   ? cfg["intervalSec"].get<int>()
                                   : 0;
        settings.backfill = cfg.contains("backfill") && cfg["backfill"].is_boolean()
                                ? cfg["backfill"].get<bool>()
                                : backfillEnabled_;
        backfillEnabled_ = settings.backfill;
        if (cfg.contains("collect") && cfg["collect"].is_object()) {
            for (auto it = cfg["collect"].begin(); it != cfg["collect"].end(); ++it) {
                if (it.value().is_boolean()) {
                    settings.collect[it.key()] = it.value().get<bool>();
                }
            }
        }
        // The server keeps no section list for us: it asked for one. Only
        // worth a round trip if we actually have something to say, and only
        // once — otherwise an old server and a silent probe would ping-pong.
        if (cfg.contains("ask") && cfg["ask"].is_array() && !sectionsReported_
            && !sections_.empty()) {
            for (const auto& want : cfg["ask"]) {
                if (want.is_string() && want.get<std::string>() == "sections") {
                    reRegister_.store(true);
                    break;
                }
            }
        }
        callback = onSettings_;
    }

    // The cadence belongs to the probe: the collector is told through the
    // callback so its own frame timing follows, but the upload interval and
    // the persisted identity are updated here, in one place. Without the
    // re-save, a restart would see a mismatched interval and throw away a
    // perfectly good token.
    if (settings.intervalSec >= 1 && settings.intervalSec <= 300) {
        bool changed = false;
        std::string id, token;
        uint64_t gen = 0;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            changed = settings.intervalSec != uploadIntervalSec_;
            uploadIntervalSec_ = settings.intervalSec;
            id = deviceId_;
            token = token_;
            gen = identityGen_;
        }
        // File write outside the lock: PostSnapshot runs on the collector
        // thread and must never wait on the disk.
        if (!token.empty()) {
            std::lock_guard<std::mutex> fileLock(g_identityFileMutex);
            bool fresh = false;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                fresh = identityGen_ == gen && !token_.empty();
            }
            // An identity reset while this response was in flight owns the
            // file: writing the old token back would resurrect a credential
            // the operator just revoked.
            if (fresh) {
                SaveClientIdentity(serverUrl_, clientKey_, id, token, settings.intervalSec);
            }
        }
        // A new cadence is a new registration: the server sizes its offline
        // threshold from the interval the agent reports, and only a
        // registration carries that number.
        if (changed) reRegister_.store(true);
    }

    Logger::Info("ServerProbe: server settings rev " + settings.rev
                 + " (interval " + std::to_string(settings.intervalSec) + "s"
                 + (settings.backfill ? ", backfill on" : ", backfill off") + ")");
    if (callback) callback(settings);
}

void ServerProbe::SetUploadIntervalSec(int seconds) {
    if (seconds < 1) seconds = 1;
    if (seconds > 300) seconds = 300;
    std::lock_guard<std::mutex> lk(mutex_);
    uploadIntervalSec_ = seconds;
}

// Backfill timestamps are epoch milliseconds. Prefer a timestamp already in
// the snapshot; today the collectors emit none, so this normally falls back to
// the enqueue time — captured per sample, not once for the whole batch.
static int64_t SnapshotTimestampMs(const std::string& snapshot) {
    try {
        const json j = json::parse(snapshot);
        for (const char* key : {"ts", "timestamp"}) {
            if (j.contains(key) && j[key].is_number()) return j[key].get<int64_t>();
        }
    } catch (...) { /* not valid JSON; use the clock */ }
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()).count();
}

void ServerProbe::PostSnapshot(const std::string& jsonData) {
    const int64_t ts = SnapshotTimestampMs(jsonData);
    std::lock_guard<std::mutex> lk(mutex_);
    sampleQueue_.push_back({ts, jsonData});
    if (sampleQueue_.size() > kSampleCapacity) {
        sampleQueue_.pop_front();
        Logger::Debug("ServerProbe: queue full, dropped oldest sample");
    }
}

void ServerProbe::RequestFlush() {
    {
        std::lock_guard<std::mutex> lk(flushMutex_);
        flushRequested_ = true;
    }
    flushCv_.notify_one();
}

int ServerProbe::SendBatch(const std::string& path, const std::string& token) {
    std::string body;
    size_t count = 0;
    {
        std::lock_guard<std::mutex> lk(mutex_);
        count = sampleQueue_.size();
        if (count == 0) return 200;
        body = "{\"token\":\"" + token + "\",\"samples\":[";
        for (size_t i = 0; i < count; ++i) {
            if (i) body += ",";
            body += "{\"ts\":" + std::to_string(sampleQueue_[i].ts)
                  + ",\"data\":" + sampleQueue_[i].json + "}";
        }
        body += "]}";
    }

    tcmt::net::HttpOptions opts;
    opts.insecure = insecure_;
    opts.timeoutSec = 15;  // a 300-sample batch over a slow uplink
    const tcmt::net::HttpResponse reply = tcmt::net::Post(UrlFor(path), body, opts);
    const std::string& response = reply.body;
    const int status = static_cast<int>(reply.status);
    if (status != 200) {
        // Keep the samples: they are retried with the next batch so a short
        // outage (or a backfill the server declined) does not lose data.
        Logger::Debug("ServerProbe: batch to " + path + " failed ("
                      + (status ? "HTTP " + std::to_string(status) : reply.error)
                      + "), " + std::to_string(count) + " samples kept");
        return status;
    }

    // Remove only the samples this request carried; ones collected while the
    // POST was in flight stay queued for the next upload.
    {
        std::lock_guard<std::mutex> lk(mutex_);
        const size_t sent = (std::min)(count, sampleQueue_.size());
        sampleQueue_.erase(sampleQueue_.begin(),
                           sampleQueue_.begin() + static_cast<std::ptrdiff_t>(sent));
    }

    // Every accepted batch repeats the settings envelope, so an operator's
    // change reaches an agent that has not re-registered in days.
    ApplyServerSettings(response);

    int accepted = -1, skipped = -1;
    try {
        const json j = json::parse(response);
        accepted = j.value("accepted", -1);
        skipped = j.value("skipped", -1);
    } catch (...) { /* response body is informational only */ }
    // Only a real ingest POST is a server acknowledgement; the backfill
    // replay does not mean the live stream is confirmed.
    if (path.find("/api/ingest") != std::string::npos) {
        std::lock_guard<std::mutex> lk(mutex_);
        lastAckMs_ = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::system_clock::now().time_since_epoch()).count();
        lastAckCount_ = accepted >= 0 ? accepted : static_cast<int>(count);
    }
    Logger::Debug("ServerProbe: " + std::to_string(count) + " samples to " + path
                  + " (accepted " + std::to_string(accepted)
                  + ", skipped " + std::to_string(skipped) + ")");
    return status;
}

void ServerProbe::ProbeThread() {
    tcmt::SetCurrentThreadName("server-probe");
    bool registered = false;
    bool wasOnline = false;
    auto nextRegisterAttempt = std::chrono::steady_clock::now();
    {
        std::lock_guard<std::mutex> lk(mutex_);
        registered = !token_.empty();
    }

    while (running_) {
        // Sleep between register retries, but wake at once when an upload is
        // due so the batch is not held back by the retry cadence. Clearing the
        // request here also keeps a pending flush from spinning the retry loop:
        // while unregistered the queue is replayed by the backfill instead.
        bool flush = false;
        {
            std::unique_lock<std::mutex> lk(flushMutex_);
            flushCv_.wait_for(lk, std::chrono::milliseconds(2000),
                              [this] { return !running_.load() || flushRequested_; });
            flush = flushRequested_;
            flushRequested_ = false;
        }
        if (!running_) break;

        // A revoke frame only *asks* for a check. Confirm it against the
        // authenticated API before throwing away the credential, so an
        // injected frame on a plaintext ws:// path cannot log the device out.
        if (revokePending_.exchange(false)) {
            std::string token;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                token = token_;
            }
            if (!token.empty()) {
                const int status = CheckTokenStillValid(token);
                if (status == 401 || status == 403) {
                    Logger::Warn("ServerProbe: API confirmed the revoke"
                                 + std::string(" (HTTP ") + std::to_string(status) + ")");
                    DropRevokedIdentity();
                    registered = false;
                    wasOnline = false;
                } else if (status == 0) {
                    // Cannot tell right now; ask again on the next cycle.
                    revokePending_.store(true);
                } else {
                    Logger::Warn("ServerProbe: ignoring a revoke frame the API "
                                 "did not confirm");
                }
            }
        }

        // A revoke confirmed above clears the token; notice it here so this
        // loop goes back to registration.
        if (registered && Token().empty()) {
            registered = false;
            wasOnline = false;
        }
        if (registered) {
            int64_t ackMs = 0;
            size_t queued = 0;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                ackMs = lastAckMs_;
                queued = sampleQueue_.size();
            }
            ws_.PostStatus(static_cast<int>(queued), ackMs);
        }

        // ── Register / re-register until the server accepts us ──
        if (!registered) {
            const auto now = std::chrono::steady_clock::now();
            if (blocked_.load() && now < nextRegisterAttempt) continue;

            json body = {
                {"name", deviceName_},
                {"os", os_},
                {"model", model_},
                {"clientKey", clientKey_},
            };
            int intervalSec = 2;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                intervalSec = uploadIntervalSec_;
                if (!enrollCode_.empty()) body["enroll"] = enrollCode_;
            }
            // Lets the server size its offline threshold from this device's
            // actual cadence instead of a fixed 15 s.
            body["intervalSec"] = intervalSec;
            // What this build can collect. An empty list is not sent: the
            // server treats a missing `sections` as "unknown", which is the
            // honest answer for a probe that was never told.
            {
                std::lock_guard<std::mutex> lk(mutex_);
                if (!sections_.empty()) {
                    body["sections"] = sections_;
                    sectionsReported_ = true;
                }
            }
            // Snapshot the identity generation: if ClearIdentity() runs while
            // this request is in flight, its answer must not be persisted.
            uint64_t gen = 0;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                gen = identityGen_;
            }
            tcmt::net::HttpOptions opts;
            opts.insecure = insecure_;
            opts.timeoutSec = 15;
            const tcmt::net::HttpResponse reply =
                tcmt::net::Post(UrlFor("/api/register"), body.dump(), opts);
            const std::string& response = reply.body;
            const int status = static_cast<int>(reply.status);
            if (status == 200) {
                std::string id, token;
                auto tokPos = response.find("\"token\":\"");
                auto idPos  = response.find("\"id\":\"");
                if (tokPos != std::string::npos) {
                    tokPos += 9;
                    const auto end = response.find('"', tokPos);
                    token = response.substr(tokPos, end - tokPos);
                }
                if (idPos != std::string::npos) {
                    idPos += 6;
                    const auto end = response.find('"', idPos);
                    id = response.substr(idPos, end - idPos);
                }
                if (!token.empty() && !tcmt::net::IsSafeToken(token)) {
                    Logger::Warn("ServerProbe: registration returned a token with "
                                 "invalid characters, ignoring it");
                    token.clear();
                }
                int reportedIntervalSec = 2;
                bool stale = false;
                if (!token.empty()) {
                    {
                        std::lock_guard<std::mutex> lk(mutex_);
                        stale = identityGen_ != gen;
                        if (!stale) {
                            token_ = token;
                            deviceId_ = id;
                        }
                        reportedIntervalSec = uploadIntervalSec_;
                    }
                }
                if (stale) {
                    // The enrollment code changed while we were registering;
                    // the token belongs to the old identity.
                    Logger::Info("ServerProbe: discarded a registration that "
                                 "was superseded by an identity reset");
                } else if (!token.empty()) {
                    {
                        std::lock_guard<std::mutex> fileLock(g_identityFileMutex);
                        bool fresh = false;
                        {
                            std::lock_guard<std::mutex> lk(mutex_);
                            fresh = identityGen_ == gen;
                        }
                        if (fresh) {
                            SaveClientIdentity(serverUrl_, clientKey_, id, token,
                                               reportedIntervalSec);
                        }
                    }
                    blocked_ = false;
                    registered = true;
                    wasOnline = true;
                    Logger::Info("ServerProbe: registered as " + id);
                    StartDeviceChannel(token);
                    // The registration answer carries the settings this device
                    // should run with; adopt them before replaying, so the
                    // backfill decision is the server's and not a default.
                    ApplyServerSettings(response);
                    // Replay whatever the queue holds. A failure is history
                    // only: the samples stay queued for the next upload.
                    bool replay = true;
                    {
                        std::lock_guard<std::mutex> lk(mutex_);
                        replay = backfillEnabled_;
                    }
                    if (replay) {
                        SendBatch("/api/backfill", token);
                    }
                }
            } else if (status == 403) {
                // Refused by policy: the device was revoked, or the enrollment
                // code is wrong. Neither is fixed by retrying every 2 s, so
                // back off and log once per transition instead of per cycle.
                const bool wasBlocked = blocked_.exchange(true);
                wasOnline = false;
                if (!wasBlocked) {
                    std::string reason;
                    try {
                        const json err = json::parse(response);
                        if (err.contains("error") && err["error"].is_string())
                            reason = err["error"].get<std::string>();
                    } catch (...) { /* non-JSON body */ }
                    Logger::Error("ServerProbe: registration refused (HTTP 403)"
                                  + (reason.empty() ? std::string(", no reason given")
                                                    : ": " + reason));
                }
            } else if (wasOnline) {
                Logger::Warn("ServerProbe: lost server (HTTP " + std::to_string(status) + "), retrying");
                wasOnline = false;
            }
            if (blocked_.load()) nextRegisterAttempt = now + kBlockedRetryInterval;
            continue;
        }

        // ── Upload every queued sample as one batch ──
        if (!flush) continue;

        std::string token;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            token = token_;
        }

        const int status = SendBatch("/api/ingest", token);
        if (status == 200) {
            if (!wasOnline) Logger::Info("ServerProbe: upload resumed");
            wasOnline = true;
            if (reRegister_.exchange(false)) {
                // The server asked what this machine collects. Registering
                // again is how we answer; the token is rotated in the process.
                Logger::Info("ServerProbe: server asked for the section list, re-registering");
                {
                    std::lock_guard<std::mutex> lk(mutex_);
                    token_.clear();
                }
                registered = false;
            }
        } else if (status == 401) {
            // Token revoked (server DB reset / moved). Re-register next cycle.
            Logger::Warn("ServerProbe: unauthorized — re-registering");
            ws_.Stop();
            {
                std::lock_guard<std::mutex> lk(mutex_);
                token_.clear();
            }
            registered = false;
            wasOnline = false;
        } else if (status == 0) {
            if (wasOnline) {
                Logger::Debug("ServerProbe: server unreachable, will retry");
                wasOnline = false;
            }
        }
    }
}
