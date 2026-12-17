#include "IPCServer.h"
#include "../Utils/Logger.h"
#include "../Utils/ThreadName.h"

#ifdef _WIN32
// ======================== Windows Implementation (Named Pipe) ========================
#include <windows.h>
#include <tlhelp32.h>
#include <cstring>
#include <algorithm>

namespace tcmt::ipc {

IPCServer::IPCServer() = default;

IPCServer::~IPCServer() {
    Stop();
}

bool IPCServer::Start() {
#ifdef _WIN32
    running_ = true;
    serverThread_ = std::thread(&IPCServer::ServerLoop, this);
    return true;
#else
    lastError_ = "IPCServer: platform mismatch";
    return false;
#endif
}

void IPCServer::Stop() {
    running_ = false;

#ifdef _WIN32
    // Wake the server thread out of a blocking ConnectNamedPipe: closing the
    // listening instance makes it return with an error. Stop() used to join
    // while the thread waited forever when no client was connected.
    if (void* lp = listenPipe_.exchange(nullptr)) {
        CancelIoEx(static_cast<HANDLE>(lp), nullptr);
        CloseHandle(static_cast<HANDLE>(lp));
    }
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        for (auto& c : clients_) {
            if (c.hPipe) {
                CancelIoEx(static_cast<HANDLE>(c.hPipe), nullptr);
                CloseHandle(static_cast<HANDLE>(c.hPipe));
            }
        }
        clients_.clear();
    }
#endif

    if (serverThread_.joinable())
        serverThread_.join();

#ifndef _WIN32
    // macOS/Linux cleanup
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        PipeMessage shutdown{};
        shutdown.type = static_cast<uint8_t>(PipeMsgType::Shutdown);
        for (auto& c : clients_) {
            write(c.fd, &shutdown, PIPE_MSG_HEADER_SIZE);
        }
        for (auto& c : clients_) close(c.fd);
        clients_.clear();
    }

    if (listenFd_ != -1) { close(listenFd_); listenFd_ = -1; }
    if (shmPtr_ && shmPtr_ != MAP_FAILED) { munmap(shmPtr_, shmSize_); shmPtr_ = nullptr; }
    if (shmFd_ != -1) { close(shmFd_); shmFd_ = -1; }
    shm_unlink(IPC_SHM_PATH);
    unlink(IPC_SOCK_PATH);
#endif
}

// ── Windows: Named Pipe server loop ──
// ── Windows: describe the process that asked us to quit ─────────────────────
#ifdef _WIN32
namespace {

std::string WinImagePath(DWORD pid) {
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return {};
    char buf[2 * MAX_PATH] = {};
    DWORD size = sizeof(buf);
    const bool ok = QueryFullProcessImageNameA(p, 0, buf, &size) != 0;
    CloseHandle(p);
    return ok ? std::string(buf, size) : std::string();
}

std::string WinBaseName(const std::string& path) {
    const size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

std::string WinDirName(const std::string& path) {
    const size_t slash = path.find_last_of("\\/");
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

DWORD WinParentPid(DWORD pid) {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    DWORD parent = 0;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (pe.th32ProcessID == pid) {
                parent = pe.th32ParentProcessID;
                break;
            }
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);
    return parent;
}

bool WinSameUser(DWORD pid) {
    if (pid == 0) return true;
    HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!proc) return false;
    HANDLE remote = nullptr;
    HANDLE self = nullptr;
    bool same = false;
    if (OpenProcessToken(proc, TOKEN_QUERY, &remote) &&
        OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &self)) {
        alignas(TOKEN_USER) BYTE a[256] = {};
        alignas(TOKEN_USER) BYTE b[256] = {};
        DWORD la = 0, lb = 0;
        if (GetTokenInformation(remote, TokenUser, a, sizeof(a), &la) &&
            GetTokenInformation(self, TokenUser, b, sizeof(b), &lb)) {
            same = EqualSid(reinterpret_cast<TOKEN_USER*>(a)->User.Sid,
                            reinterpret_cast<TOKEN_USER*>(b)->User.Sid) != 0;
        }
    }
    if (remote) CloseHandle(remote);
    if (self) CloseHandle(self);
    CloseHandle(proc);
    return same;
}

std::string DescribePipeClient(HANDLE pipe) {
    ULONG pid = 0;
    if (!GetNamedPipeClientProcessId(pipe, &pid) || pid == 0)
        return "unknown process";
    const std::string exe = WinImagePath(static_cast<DWORD>(pid));
    std::string s = WinBaseName(exe) + " (PID " + std::to_string(pid);
    if (!exe.empty()) {
        s += ", dir " + WinDirName(exe) + ", exe " + exe;
    }
    s += ")";
    const DWORD ppid = WinParentPid(static_cast<DWORD>(pid));
    if (ppid != 0) {
        const std::string pexe = WinImagePath(ppid);
        s += ", parent " + WinBaseName(pexe) + " (PID " + std::to_string(ppid);
        if (!pexe.empty()) s += ", dir " + WinDirName(pexe);
        s += ")";
    }
    return s;
}

} // namespace
#endif

// Accept loop → spawns detached thread per client for handshake + keep-alive.
// PeekNamedPipe + Sleep prevents CPU spin; PIPE_UNLIMITED_INSTANCES allows concurrency.
void IPCServer::ServerLoop() {
    tcmt::SetCurrentThreadName("ipc-server");
#ifdef _WIN32
    const char* pipeName = "\\\\.\\pipe\\TCMT_IPC_Pipe";

    while (running_) {
        // Cleanup stale pipe handles before creating new instance
        {
            std::lock_guard<std::mutex> lock(clientsMutex_);
            for (auto it = clients_.begin(); it != clients_.end(); ) {
                DWORD avail = 0;
                if (!PeekNamedPipe(static_cast<HANDLE>(it->hPipe), nullptr, 0, nullptr, &avail, nullptr) &&
                    ::GetLastError() == ERROR_BROKEN_PIPE) {
                    CloseHandle(static_cast<HANDLE>(it->hPipe));
                    it = clients_.erase(it);
                } else { ++it; }
            }
        }

        HANDLE hPipe = CreateNamedPipeA(
            pipeName,
            PIPE_ACCESS_DUPLEX,
            PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
            PIPE_UNLIMITED_INSTANCES,
            4096, 4096, 0, nullptr);

        if (hPipe == INVALID_HANDLE_VALUE) {
            lastError_ = "CreateNamedPipe failed";
            Logger::Warn("IPC: CreateNamedPipe failed, retrying");
            Sleep(100);
            continue;
        }

        listenPipe_.store(hPipe);
        BOOL connected = ConnectNamedPipe(hPipe, nullptr);
        if (!connected) {
            DWORD gle = ::GetLastError();
            connected = (gle == ERROR_PIPE_CONNECTED) ? TRUE : FALSE;
        }

        if (!connected) {
            // If Stop() already took and closed the handle, do not close it
            // again; exchange tells which side owns it.
            if (listenPipe_.exchange(nullptr) == hPipe) {
                CloseHandle(hPipe);
            }
            if (!running_) break;
            continue;
        }
        listenPipe_.store(nullptr);

        // Build-control message: peek without consuming, then act. A normal
        // client's HELLO stays in the pipe for the schema exchange below.
        // ConnectNamedPipe only means the peer called Connect(); the four-byte
        // request usually arrives a moment later, so give it a bounded wait
        // before treating the pipe as a normal client.
        bool helloPresent = false;
        {
            BYTE head[PIPE_MSG_HEADER_SIZE] = {};
            bool quitRequest = false;
            for (int waited = 0; waited < 300; waited += 10) {
                DWORD peeked = 0, avail = 0;
                if (!PeekNamedPipe(hPipe, head, sizeof(head), &peeked, &avail, nullptr))
                    break;
                if (peeked >= PIPE_MSG_HEADER_SIZE) {
                    quitRequest =
                        head[0] == static_cast<BYTE>(PipeMsgType::QuitRequest);
                    helloPresent =
                        head[0] == static_cast<BYTE>(PipeMsgType::Hello);
                    break;
                }
                Sleep(10);
            }
            if (quitRequest) {
                PipeMessage msg{};
                DWORD n = 0;
                ReadFile(hPipe, &msg, PIPE_MSG_HEADER_SIZE, &n, nullptr);
                ULONG cpid = 0;
                GetNamedPipeClientProcessId(hPipe, &cpid);
                if (!WinSameUser(cpid)) {
                    Logger::Warn("IPC: quit request from another user, refused");
                } else {
                    Logger::Info("IPC: quit requested by " + DescribePipeClient(hPipe));
                    QuitHandler handler;
                    {
                        std::lock_guard<std::mutex> lock(mutex_);
                        handler = quitHandler_;
                    }
                    if (handler) handler();
                }
                CloseHandle(hPipe);
                continue;
            }
        }

        // The client thread owns the HELLO handshake, schema, config snapshot
        // and the ConfigSet keep-alive loop. ServerLoop only accepts.
        std::thread([this, hPipe, helloPresent] {
            HandlePipeClient(hPipe, helloPresent);
        }).detach();
    }
#endif
}

// ── Windows: Handle a single named pipe client (handshake + keep-alive) ──
// Uses PeekNamedPipe + Sleep to avoid spinning on byte-mode pipes.
void IPCServer::HandlePipeClient(void* hPipe, bool helloPresent) {
#ifdef _WIN32
    HANDLE h = static_cast<HANDLE>(hPipe);
    PipeMessage msg;
    DWORD n = 0;

    // The Avalonia Windows client is fire-and-forget: it waits for the schema
    // without sending HELLO. Keep that path working while the C++ MCP client
    // still gets the full HELLO/ACK handshake.
    if (!helloPresent) {
        {
            std::lock_guard<std::mutex> lock(clientsMutex_);
            bool found = false;
            for (auto& c : clients_) {
                if (c.hPipe == hPipe) { c.type = ClientType::Avalonia; found = true; break; }
            }
            if (!found) clients_.push_back({hPipe, ClientType::Avalonia});
        }
        Logger::Info("IPC: Avalonia client connected (pipe, legacy schema path)");
        SendSchemaToPeer(h);
        goto keepalive;
    }

    // --- Phase 1: Wait for HELLO (blocking ReadFile, PIPE_WAIT mode) ---
    if (!ReadFile(h, &msg, PIPE_MSG_HEADER_SIZE, &n, nullptr) || n < PIPE_MSG_HEADER_SIZE) {
        Logger::Debug("IPC: pipe HELLO failed, err=" + std::to_string(::GetLastError()));
        goto cleanup;
    }
    if (msg.type == static_cast<uint8_t>(PipeMsgType::QuitRequest)) {
        Logger::Info("IPC: quit requested by the build process");
        QuitHandler handler;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            handler = quitHandler_;
        }
        if (handler) handler();
        goto cleanup;
    }
    if (msg.type != static_cast<uint8_t>(PipeMsgType::Hello)) {
        Logger::Debug("IPC: pipe HELLO failed, err=" + std::to_string(::GetLastError()));
        goto cleanup;
    }

    // Read client type from payload
    {
        ClientType ct = ClientType::Unknown;
        if (msg.payloadSize >= 1) {
            uint8_t tb = 0; DWORD tr = 0;
            ReadFile(h, &tb, 1, &tr, nullptr);
            if (tb <= 2) ct = static_cast<ClientType>(tb);
        }
        std::lock_guard<std::mutex> lock(clientsMutex_);
        bool found = false;
        for (auto& c : clients_) {
            if (c.hPipe == hPipe) { c.type = ct; found = true; break; }
        }
        if (!found) clients_.push_back({hPipe, ct});
        int cc = static_cast<int>(clients_.size());
        const char* ts = ct == ClientType::Avalonia ? "Avalonia" : ct == ClientType::MCP ? "MCP" : "Unknown";
        Logger::Info(std::string("IPC: ") + ts + " client connected (pipe), " +
                     std::to_string(cc) + " client(s) total");
    }

    // --- Phase 2: Send HELLO_ACK + schema ---
    {
        PipeMessage ack{};
        ack.type = static_cast<uint8_t>(PipeMsgType::HelloAck);
        ack.version = IPC_VERSION;
        WriteFile(h, &ack, PIPE_MSG_HEADER_SIZE, &n, nullptr);
    }
    SendSchemaToPeer(h);

    // --- Phase 3: Wait for ACK (blocking ReadFile) ---
    if (!ReadFile(h, &msg, PIPE_MSG_HEADER_SIZE, &n, nullptr) || n < PIPE_MSG_HEADER_SIZE ||
        msg.type != static_cast<uint8_t>(PipeMsgType::Ack)) {
        Logger::Debug("IPC: pipe ACK failed, err=" + std::to_string(::GetLastError()));
        goto cleanup;
    }

    // 客户端刚拿到 schema，顺手把当前配置也推过去（与 macOS 那段同理）
    SendConfigSnapshotToPeer(h);

keepalive:
    // --- Phase 4: Keep-alive loop ---
    while (running_) {
        DWORD avail = 0;
        if (!PeekNamedPipe(h, nullptr, 0, nullptr, &avail, nullptr)) break; // pipe broken
        if (avail >= PIPE_MSG_HEADER_SIZE) {
            if (!ReadFile(h, &msg, PIPE_MSG_HEADER_SIZE, &n, nullptr) || n < PIPE_MSG_HEADER_SIZE)
                break;
            if (msg.type == static_cast<uint8_t>(PipeMsgType::Ping)) {
                PipeMessage pong{};
                pong.type = static_cast<uint8_t>(PipeMsgType::Pong);
                DWORD w = 0;
                WriteFile(h, &pong, PIPE_MSG_HEADER_SIZE, &w, nullptr);
            } else if (msg.type == static_cast<uint8_t>(PipeMsgType::ConfigSet)) {
                ULONG cpid = 0;
                GetNamedPipeClientProcessId(h, &cpid);
                if (!WinSameUser(cpid)) {
                    Logger::Warn("IPC: ConfigSet from another user, refused");
                } else {
                    HandleConfigSetPayload(h, msg.payloadSize);
                }
            } else if (msg.type == static_cast<uint8_t>(PipeMsgType::Bye)) {
                break;
            }
        }
        Sleep(200);
    }

cleanup:
    CloseHandle(h);
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        clients_.erase(
            std::remove_if(clients_.begin(), clients_.end(),
                [hPipe](const PipeClientInfo& c) { return c.hPipe == hPipe; }),
            clients_.end());
    }
    Logger::Info("IPC: client disconnected (pipe), " + std::to_string(GetClientCount()) + " client(s) total");
#endif
}


void IPCServer::SendSchemaToPeer(void* peerHandle) {
    auto data = SerializeSchema();
    if (data.empty()) { Logger::Warn("IPC: SendSchemaToPeer — schema data is EMPTY!"); return; }
    Logger::Debug("IPC: SendSchemaToPeer — sending " + std::to_string(data.size()) + " bytes (" +
                  std::to_string(schemaFields_.size()) + " fields)");
    // A publish can run at the same time as a new client's handshake; both
    // write the same pipe, so serialize the payloads.
    std::lock_guard<std::mutex> writeLock(writeMutex_);
#ifdef _WIN32
    DWORD written = 0;
    WriteFile(static_cast<HANDLE>(peerHandle), data.data(), static_cast<DWORD>(data.size()), &written, nullptr);
#else
    write(static_cast<int>(reinterpret_cast<intptr_t>(peerHandle)), data.data(), data.size());
#endif
}

std::vector<uint8_t> IPCServer::SerializeSchema() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<uint8_t> buf;
    buf.resize(IPC_SCHEMA_HEADER_SIZE + schemaFields_.size() * IPC_FIELD_DEF_SIZE);

    schemaHeader_.fieldCount = static_cast<uint16_t>(schemaFields_.size());
    std::memcpy(buf.data(), &schemaHeader_, IPC_SCHEMA_HEADER_SIZE);

    for (size_t i = 0; i < schemaFields_.size(); ++i) {
        std::memcpy(buf.data() + IPC_SCHEMA_HEADER_SIZE + i * IPC_FIELD_DEF_SIZE,
                    &schemaFields_[i], IPC_FIELD_DEF_SIZE);
    }
    return buf;
}

void IPCServer::UpdateSchema(const SchemaHeader& header, const std::vector<FieldDef>& fields) {
    // 字段数越过 IPC_MAX_FIELDS 时，客户端会在 IPCClient.cpp:184 静默裁掉多余的，
    // 症状是"某些字段永远读不到"却全链路无报错。所以在发布点把数目记下来。
    Logger::Debug("IPC: schema published, " + std::to_string(fields.size()) + " fields"
                  + (fields.size() > IPC_MAX_FIELDS ? " —— 超过 IPC_MAX_FIELDS，客户端会静默截断" : ""));
    {
        std::lock_guard<std::mutex> lock(mutex_);
        schemaHeader_ = header;
        schemaFields_ = fields;
    }

    auto data = SerializeSchema();

    // Broadcast to all connected clients
    std::lock_guard<std::mutex> lock(clientsMutex_);
    std::lock_guard<std::mutex> writeLock(writeMutex_);
#ifdef _WIN32
    for (auto it = clients_.begin(); it != clients_.end(); ) {
        DWORD written = 0;
        if (!WriteFile(static_cast<HANDLE>(it->hPipe), data.data(), static_cast<DWORD>(data.size()), &written, nullptr)) {
            CloseHandle(static_cast<HANDLE>(it->hPipe));
            it = clients_.erase(it);
        } else {
            ++it;
        }
    }
#else
    for (auto it = clients_.begin(); it != clients_.end(); ) {
        int n = write(it->fd, data.data(), data.size());
        if (n <= 0) { close(it->fd); it = clients_.erase(it); } else { ++it; }
    }
#endif
}

int IPCServer::GetClientCount() const {
    std::lock_guard<std::mutex> lock(clientsMutex_);
    return static_cast<int>(clients_.size());
}

bool IPCServer::HasClients() const { return GetClientCount() > 0; }

std::vector<ClientType> IPCServer::GetClientTypes() const {
    std::lock_guard<std::mutex> lock(clientsMutex_);
    std::vector<ClientType> types;
    for (const auto& c : clients_)
        types.push_back(c.type);
    return types;
}

void IPCServer::NotifyConfigChange() {
    PipeMessage msg{};
    msg.type = static_cast<uint8_t>(PipeMsgType::ConfigUpdate);
    msg.version = IPC_VERSION;
    std::lock_guard<std::mutex> lock(clientsMutex_);
    for (auto& c : clients_) {
        DWORD written = 0;
        WriteFile(static_cast<HANDLE>(c.hPipe), &msg, PIPE_MSG_HEADER_SIZE, &written, nullptr);
    }
}

// ── 配置通道（Windows / NamedPipe）─────────────────────────────────────────
// 与下面 macOS 那一段同构，只是读写走 WriteFile / ReadFile。

void IPCServer::SetConfigBridge(ConfigSnapshotProvider provider, ConfigSetHandler handler) {
    std::lock_guard<std::mutex> lock(mutex_);
    configProvider_ = std::move(provider);
    configSetHandler_ = std::move(handler);
}

void IPCServer::SetQuitHandler(QuitHandler handler) {
    std::lock_guard<std::mutex> lock(mutex_);
    quitHandler_ = std::move(handler);
}

namespace {
// 往管道写一整块。WriteFile 允许短写，短写没补上后面整条流都是错位的。
bool WriteAll(HANDLE h, const void* data, size_t size) {
    const char* p = static_cast<const char*>(data);
    size_t sent = 0;
    while (sent < size) {
        DWORD n = 0;
        if (!WriteFile(h, p + sent, static_cast<DWORD>(size - sent), &n, nullptr) || n == 0) return false;
        sent += n;
    }
    return true;
}
} // namespace

void IPCServer::SendConfigSnapshotToPeer(void* peerHandle) {
    ConfigSnapshotProvider provider;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        provider = configProvider_;
    }
    if (!provider) return;

    const std::string json = provider();
    if (json.size() > IPC_CONFIG_PAYLOAD_MAX) {
        Logger::Warn("IPC: 配置快照 " + std::to_string(json.size()) + " 字节，超过上限，未发送");
        return;
    }

    PipeMessage msg{};
    msg.type = static_cast<uint8_t>(PipeMsgType::ConfigSnapshot);
    msg.version = IPC_VERSION;
    msg.payloadSize = static_cast<uint16_t>(json.size());

    // 头和 payload 连着写，理由同 macOS 那一段
    HANDLE h = static_cast<HANDLE>(peerHandle);
    std::lock_guard<std::mutex> lock(clientsMutex_);
    if (!WriteAll(h, &msg, PIPE_MSG_HEADER_SIZE)) return;
    if (!json.empty()) WriteAll(h, json.data(), json.size());
}

std::string IPCServer::ReadConfigPayload(void* peerHandle, uint16_t payloadSize) {
    if (payloadSize == 0 || payloadSize > IPC_CONFIG_PAYLOAD_MAX) {
        Logger::Warn("IPC: ConfigSet payload 长度不合法: " + std::to_string(payloadSize));
        return {};
    }

    std::string buf(payloadSize, '\0');
    HANDLE h = static_cast<HANDLE>(peerHandle);
    size_t got = 0;
    while (got < payloadSize) {
        DWORD n = 0;
        if (!ReadFile(h, buf.data() + got, static_cast<DWORD>(payloadSize - got), &n, nullptr) || n == 0) return {};
        got += n;
    }
    return buf;
}

void IPCServer::HandleConfigSetPayload(void* peerHandle, uint16_t payloadSize) {
    const std::string json = ReadConfigPayload(peerHandle, payloadSize);
    if (json.empty()) return;

    ConfigSetHandler handler;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        handler = configSetHandler_;
    }
    if (!handler) {
        Logger::Debug("IPC: 收到 ConfigSet，但服务端没接 handler，丢弃");
        return;
    }
    handler(json);
}

void IPCServer::BroadcastConfigSnapshot() {
    ConfigSnapshotProvider provider;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        provider = configProvider_;
    }
    if (!provider) return;

    const std::string json = provider();
    if (json.size() > IPC_CONFIG_PAYLOAD_MAX) {
        Logger::Warn("IPC: 配置快照超过上限，未广播");
        return;
    }

    PipeMessage msg{};
    msg.type = static_cast<uint8_t>(PipeMsgType::ConfigSnapshot);
    msg.version = IPC_VERSION;
    msg.payloadSize = static_cast<uint16_t>(json.size());

    std::lock_guard<std::mutex> lock(clientsMutex_);
    for (auto& c : clients_) {
        HANDLE h = static_cast<HANDLE>(c.hPipe);
        if (!WriteAll(h, &msg, PIPE_MSG_HEADER_SIZE)) continue;
        if (!json.empty()) WriteAll(h, json.data(), json.size());
    }
}

} // namespace tcmt::ipc

#else // !defined(_WIN32)
// ======================== macOS/Linux Implementation (UDS + POSIX shm) ========================
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/mman.h>
#include <sys/stat.h>
#ifdef __APPLE__
#include <sys/ucred.h>
#include <libproc.h>
#include <sys/proc_info.h>
#endif
#include <unistd.h>
#include <fcntl.h>
#include <cstring>
#include <cstdio>
#include <cerrno>
#include <algorithm>
#include <poll.h>

namespace tcmt::ipc {

IPCServer::IPCServer() = default;

IPCServer::~IPCServer() {
    Stop();
}

bool IPCServer::Start() {
    // 1. Create shared memory file + mmap
    shm_unlink(IPC_SHM_PATH);
    shmFd_ = shm_open(IPC_SHM_PATH, O_CREAT | O_RDWR, 0666);
    if (shmFd_ != -1) fchmod(shmFd_, 0666);  // world-readable so non-root clients can mmap
    if (shmFd_ == -1) {
        lastError_ = "shm_open failed: " + std::string(std::strerror(errno));
        return false;
    }
    if (ftruncate(shmFd_, sizeof(IPCDataBlock)) == -1) {
        lastError_ = "ftruncate failed: " + std::string(std::strerror(errno));
        close(shmFd_); shmFd_ = -1;
        return false;
    }
    shmPtr_ = mmap(nullptr, sizeof(IPCDataBlock), PROT_READ | PROT_WRITE, MAP_SHARED, shmFd_, 0);
    if (shmPtr_ == MAP_FAILED) {
        lastError_ = "mmap failed: " + std::string(std::strerror(errno));
        close(shmFd_); shmFd_ = -1;
        return false;
    }
    shmSize_ = sizeof(IPCDataBlock);
    std::memset(shmPtr_, 0, sizeof(IPCDataBlock));

    // 2. Create UDS
    listenFd_ = socket(AF_UNIX, SOCK_STREAM, 0);
    if (listenFd_ == -1) {
        lastError_ = "socket failed: " + std::string(std::strerror(errno));
        return false;
    }

    struct sockaddr_un addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, IPC_SOCK_PATH, sizeof(addr.sun_path) - 1);
    unlink(IPC_SOCK_PATH);  // best-effort cleanup; may fail if owned by another user

    if (bind(listenFd_, (struct sockaddr*)&addr, sizeof(addr)) == -1) {
        if (errno == EADDRINUSE) {
            struct stat st;
            if (stat(IPC_SOCK_PATH, &st) == 0 && st.st_uid != getuid())
                lastError_ = "bind failed: stale " + std::string(IPC_SOCK_PATH) +
                    " owned by uid=" + std::to_string(st.st_uid) +
                    " (run: sudo rm " + IPC_SOCK_PATH + ")";
            else
                lastError_ = "bind failed: " + std::string(IPC_SOCK_PATH) +
                    " already in use (another TCMT-M running?)";
        } else {
            lastError_ = "bind failed: " + std::string(std::strerror(errno));
        }
        close(listenFd_); listenFd_ = -1;
        return false;
    }

    if (listen(listenFd_, IPC_MAX_CLIENTS) == -1) {
        lastError_ = "listen failed: " + std::string(std::strerror(errno));
        close(listenFd_); listenFd_ = -1;
        return false;
    }

    // Allow non-root clients to connect (Unix socket needs write permission)
    fchmod(listenFd_, 0666);
    chmod(IPC_SOCK_PATH, 0666);

    // 3. Start accept thread
    running_ = true;
    serverThread_ = std::thread(&IPCServer::AcceptLoop, this);

    return true;
}

void IPCServer::Stop() {
    running_ = false;

    // Notify all clients of shutdown
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        PipeMessage shutdown{};
        shutdown.type = static_cast<uint8_t>(PipeMsgType::Shutdown);
        for (auto& c : clients_) {
            write(c.fd, &shutdown, PIPE_MSG_HEADER_SIZE);
        }
    }

    if (serverThread_.joinable())
        serverThread_.join();

    std::lock_guard<std::mutex> lock(clientsMutex_);
    for (auto& c : clients_) close(c.fd);
    clients_.clear();

    if (listenFd_ != -1) { close(listenFd_); listenFd_ = -1; }
    if (shmPtr_ && shmPtr_ != MAP_FAILED) { munmap(shmPtr_, shmSize_); shmPtr_ = nullptr; }
    if (shmFd_ != -1) { close(shmFd_); shmFd_ = -1; }
    shm_unlink(IPC_SHM_PATH);
    unlink(IPC_SOCK_PATH);
}

void IPCServer::AcceptLoop() {
    tcmt::SetCurrentThreadName("ipc-accept");
    while (running_) {
        struct pollfd pfd = {listenFd_, POLLIN, 0};
        int ret = poll(&pfd, 1, 500);
        if (ret <= 0) continue;

        struct sockaddr_un clientAddr;
        socklen_t clientLen = sizeof(clientAddr);
        int clientFd = accept(listenFd_, (struct sockaddr*)&clientAddr, &clientLen);
        if (clientFd == -1) continue;

        {
            std::lock_guard<std::mutex> lock(clientsMutex_);
            clients_.push_back({clientFd, ClientType::Unknown});
        }
        // Spawn thread per client — supports MCP + Avalonia concurrently
        std::thread(&IPCServer::HandleClient, this, clientFd).detach();
    }
}

namespace {

struct ProcInfo {
    int pid = -1;
    int ppid = -1;
    std::string name;
    std::string exe;
    std::string cwd;
};

bool DescribeProcess(int pid, ProcInfo& out) {
    out.pid = pid;
#ifdef __APPLE__
    char path[PROC_PIDPATHINFO_MAXSIZE] = {};
    if (proc_pidpath(pid, path, sizeof(path)) > 0) out.exe = path;
    struct proc_bsdinfo bi {};
    if (proc_pidinfo(pid, PROC_PIDTBSDINFO, 0, &bi, sizeof(bi)) ==
        static_cast<int>(sizeof(bi))) {
        out.ppid = static_cast<int>(bi.pbi_ppid);
        out.name = bi.pbi_name;
    }
    struct proc_vnodepathinfo vi {};
    if (proc_pidinfo(pid, PROC_PIDVNODEPATHINFO, 0, &vi, sizeof(vi)) ==
        static_cast<int>(sizeof(vi))) {
        out.cwd = vi.pvi_cdir.vip_path;
    }
#else
    char buf[64] = {};
    const std::string commPath = "/proc/" + std::to_string(pid) + "/comm";
    FILE* f = fopen(commPath.c_str(), "r");
    if (f) {
        if (fgets(buf, sizeof(buf), f)) {
            out.name = buf;
            while (!out.name.empty() &&
                   (out.name.back() == '\n' || out.name.back() == ' '))
                out.name.pop_back();
        }
        fclose(f);
    }
    const std::string statPath = "/proc/" + std::to_string(pid) + "/stat";
    f = fopen(statPath.c_str(), "r");
    if (f) {
        if (fgets(buf, sizeof(buf), f)) {
            const char* rp = strrchr(buf, ')');
            if (rp) {
                char state = 0;
                int ppid = 0;
                if (sscanf(rp + 1, " %c %d", &state, &ppid) == 2) out.ppid = ppid;
            }
        }
        fclose(f);
    }
    char link[4096] = {};
    const std::string exePath = "/proc/" + std::to_string(pid) + "/exe";
    ssize_t len = readlink(exePath.c_str(), link, sizeof(link) - 1);
    if (len > 0) {
        link[len] = '\0';
        out.exe = link;
    }
    const std::string cwdPath = "/proc/" + std::to_string(pid) + "/cwd";
    len = readlink(cwdPath.c_str(), link, sizeof(link) - 1);
    if (len > 0) {
        link[len] = '\0';
        out.cwd = link;
    }
#endif
    if (out.name.empty() && !out.exe.empty()) {
        const size_t slash = out.exe.find_last_of('/');
        out.name = (slash == std::string::npos) ? out.exe : out.exe.substr(slash + 1);
    }
    return !out.name.empty() || !out.exe.empty();
}

bool IsWrapper(const std::string& name) {
    return name == "sh" || name == "bash" || name == "zsh" || name == "dash" ||
           name == "cmd" || name == "powershell" || name == "pwsh" ||
           name == "nc" || name == "printf" || name == "env";
}

// Walk up past the shell and the pipe helper the build system wraps the
// request in, so the log names cmake rather than "/bin/sh -c".
struct Requester {
    ProcInfo target;
    ProcInfo peer;
};

Requester ResolveRequester(int peerPid) {
    Requester r;
    if (peerPid <= 0 || !DescribeProcess(peerPid, r.peer)) return r;
    r.target = r.peer;
    for (int i = 0; i < 6 && IsWrapper(r.target.name) && r.target.ppid > 1; ++i) {
        ProcInfo next;
        if (!DescribeProcess(r.target.ppid, next)) break;
        r.target = next;
    }
    return r;
}

std::string DescribeRequester(const Requester& r) {
    if (r.target.pid <= 0) return "unknown process";
    std::string s = r.target.name + " (PID " + std::to_string(r.target.pid);
    if (!r.target.cwd.empty()) s += ", cwd " + r.target.cwd;
    if (!r.target.exe.empty()) s += ", exe " + r.target.exe;
    s += ")";
    if (r.target.pid != r.peer.pid)
        s += ", requester " + r.peer.name + " (PID " + std::to_string(r.peer.pid) + ")";
    return s;
}

// The CMake build tree this binary lives in, or empty when installed outside
// one. Used so a quit request only counts when it really comes from the build.
std::string BuildRootOfSelf() {
    ProcInfo self;
    if (!DescribeProcess(static_cast<int>(getpid()), self) || self.exe.empty())
        return {};
    std::string dir = self.exe;
    for (int i = 0; i < 8; ++i) {
        const size_t slash = dir.find_last_of('/');
        if (slash == std::string::npos) break;
        dir.resize(slash);
        if (access((dir + "/CMakeCache.txt").c_str(), F_OK) == 0) return dir;
    }
    return {};
}

bool StartsWith(const std::string& s, const std::string& prefix) {
    return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

int PeerPid(int fd) {
#ifdef __APPLE__
    pid_t pid = -1;
    socklen_t len = sizeof(pid);
    if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERPID, &pid, &len) != 0) return -1;
    return static_cast<int>(pid);
#else
    struct ucred cred {};
    socklen_t len = sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) return -1;
    return static_cast<int>(cred.pid);
#endif
}

int PeerUid(int fd) {
#ifdef __APPLE__
    struct xucred cred{};
    socklen_t len = sizeof(cred);
    if (getsockopt(fd, SOL_LOCAL, LOCAL_PEERCRED, &cred, &len) != 0) return -1;
    return static_cast<int>(cred.cr_uid);
#else
    struct ucred cred {};
    socklen_t len = sizeof(cred);
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) return -1;
    return static_cast<int>(cred.uid);
#endif
}

} // namespace

void IPCServer::HandleClient(int clientFd) {
    // Protocol: wait for HELLO → send HELLO_ACK + SCHEMA → wait for ACK → keep-alive loop
    PipeMessage msg;
    ssize_t n = read(clientFd, &msg, PIPE_MSG_HEADER_SIZE);

    // Build-control message: no handshake, no payload. The socket is world
    // writable so non-root frontends can connect, but only the same user (or
    // root) may stop the collector — otherwise any local account could kill
    // monitoring just by opening the socket.
    if (n == static_cast<ssize_t>(PIPE_MSG_HEADER_SIZE) &&
        msg.type == static_cast<uint8_t>(PipeMsgType::QuitRequest)) {
#ifdef __APPLE__
        struct xucred cred{};
        socklen_t credLen = sizeof(cred);
        const bool allowed = getsockopt(clientFd, SOL_LOCAL, LOCAL_PEERCRED, &cred, &credLen) == 0 &&
                             (cred.cr_uid == getuid() || cred.cr_uid == 0);
#else
        struct ucred cred{};
        socklen_t credLen = sizeof(cred);
        const bool allowed = getsockopt(clientFd, SOL_SOCKET, SO_PEERCRED, &cred, &credLen) == 0 &&
                             (cred.uid == getuid() || cred.uid == 0);
#endif
        const Requester req = ResolveRequester(PeerPid(clientFd));
        const std::string buildRoot = BuildRootOfSelf();
        const bool fromBuild = buildRoot.empty() ||
                               (StartsWith(req.target.cwd, buildRoot) &&
                                req.target.name.find("cmake") != std::string::npos);
        if (!allowed) {
            Logger::Warn("IPC: quit request from another user, refused");
        } else if (!fromBuild) {
            Logger::Warn("IPC: quit request refused, not from this build tree: " +
                         DescribeRequester(req));
        } else {
            Logger::Info("IPC: quit requested by " + DescribeRequester(req));
            PipeMessage bye{};
            bye.type = static_cast<uint8_t>(PipeMsgType::Bye);
            bye.version = IPC_VERSION;
            write(clientFd, &bye, PIPE_MSG_HEADER_SIZE);
            QuitHandler handler;
            {
                std::lock_guard<std::mutex> lock(mutex_);
                handler = quitHandler_;
            }
            if (handler) handler();
        }
        close(clientFd);
        {
            std::lock_guard<std::mutex> lock(clientsMutex_);
            auto it = std::find_if(clients_.begin(), clients_.end(),
                [clientFd](const ClientInfo& c) { return c.fd == clientFd; });
            if (it != clients_.end()) clients_.erase(it);
        }
        return;
    }

    if (n <= 0 || msg.type != static_cast<uint8_t>(PipeMsgType::Hello)) {
        Logger::Debug("IPC: client sent invalid HELLO, closing");
        close(clientFd);
        return;
    }

    // Read client type from HELLO payload (1 byte)
    ClientType clientType = ClientType::Unknown;
    if (msg.payloadSize >= 1) {
        uint8_t typeByte = 0;
        read(clientFd, &typeByte, 1);
        if (typeByte <= 2) clientType = static_cast<ClientType>(typeByte);
    }

    // Store client type
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        for (auto& c : clients_) {
            if (c.fd == clientFd) { c.type = clientType; break; }
        }
    }

    const char* typeStr = clientType == ClientType::Avalonia ? "Avalonia" :
                           clientType == ClientType::MCP ? "MCP" : "Unknown";
    Logger::Info(std::string("IPC: ") + typeStr + " client connected, " +
                 std::to_string(GetClientCount()) + " client(s) total");

    // Send HELLO ACK
    PipeMessage ack{};
    ack.type = static_cast<uint8_t>(PipeMsgType::HelloAck);
    ack.version = IPC_VERSION;
    write(clientFd, &ack, PIPE_MSG_HEADER_SIZE);

    // Send schema
    SendSchemaToPeer(reinterpret_cast<void*>(static_cast<intptr_t>(clientFd)));

    // Wait for client ACK (or BYE)
    n = read(clientFd, &msg, PIPE_MSG_HEADER_SIZE);
    if (n <= 0 || msg.type != static_cast<uint8_t>(PipeMsgType::Ack)) {
        Logger::Debug("IPC: client didn't ACK schema, closing");
        close(clientFd);
        {
            std::lock_guard<std::mutex> lock(clientsMutex_);
            auto it = std::find_if(clients_.begin(), clients_.end(),
                [clientFd](const ClientInfo& c) { return c.fd == clientFd; });
            if (it != clients_.end()) clients_.erase(it);
        }
        return;
    }

    // 客户端刚拿到 schema，顺手把当前配置也推过去 —— 设置页要显示的就是这些值，
    // 让它握手完就有，不用再问一次。
    SendConfigSnapshotToPeer(reinterpret_cast<void*>(static_cast<intptr_t>(clientFd)));

    // Keep-alive loop: handle PING/PONG/BYE/CONFIG_SET with non-blocking poll
    while (running_) {
        struct pollfd pfd = {clientFd, POLLIN, 0};
        int ret = poll(&pfd, 1, 1000);
        if (ret < 0) break;
        if (ret == 0) continue;

        n = read(clientFd, &msg, PIPE_MSG_HEADER_SIZE);
        if (n <= 0) { Logger::Debug("IPC: client pipe closed"); break; }
        if (msg.type == static_cast<uint8_t>(PipeMsgType::Ping)) {
            PipeMessage pong{};
            pong.type = static_cast<uint8_t>(PipeMsgType::Pong);
            write(clientFd, &pong, PIPE_MSG_HEADER_SIZE);
        } else if (msg.type == static_cast<uint8_t>(PipeMsgType::ConfigSet)) {
            const int uid = PeerUid(clientFd);
            if (uid != static_cast<int>(getuid()) && uid != 0) {
                Logger::Warn("IPC: ConfigSet from another user, refused");
            } else {
                HandleConfigSetPayload(reinterpret_cast<void*>(static_cast<intptr_t>(clientFd)), msg.payloadSize);
            }
        } else if (msg.type == static_cast<uint8_t>(PipeMsgType::Bye)) {
            Logger::Info("IPC: client sent BYE, disconnecting");
            break;
        }
    }

    // Cleanup
    close(clientFd);
    {
        std::lock_guard<std::mutex> lock(clientsMutex_);
        auto it = std::find_if(clients_.begin(), clients_.end(),
            [clientFd](const ClientInfo& c) { return c.fd == clientFd; });
        if (it != clients_.end()) clients_.erase(it);
    }
    Logger::Info("IPC: client disconnected, " + std::to_string(GetClientCount()) + " client(s) total");
}

int IPCServer::GetClientCount() const {
    std::lock_guard<std::mutex> lock(clientsMutex_);
    return static_cast<int>(clients_.size());
}

bool IPCServer::HasClients() const {
    return GetClientCount() > 0;
}

std::vector<ClientType> IPCServer::GetClientTypes() const {
    std::lock_guard<std::mutex> lock(clientsMutex_);
    std::vector<ClientType> types;
    for (const auto& c : clients_)
        types.push_back(c.type);
    return types;
}

void IPCServer::SendSchemaToPeer(void* peerHandle) {
    auto data = SerializeSchema();
    if (data.empty()) return;
    int fd = static_cast<int>(reinterpret_cast<intptr_t>(peerHandle));
    write(fd, data.data(), data.size());
}

std::vector<uint8_t> IPCServer::SerializeSchema() {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<uint8_t> buf;
    buf.resize(IPC_SCHEMA_HEADER_SIZE + schemaFields_.size() * IPC_FIELD_DEF_SIZE);

    schemaHeader_.fieldCount = static_cast<uint16_t>(schemaFields_.size());
    std::memcpy(buf.data(), &schemaHeader_, IPC_SCHEMA_HEADER_SIZE);

    for (size_t i = 0; i < schemaFields_.size(); ++i) {
        std::memcpy(buf.data() + IPC_SCHEMA_HEADER_SIZE + i * IPC_FIELD_DEF_SIZE,
                    &schemaFields_[i], IPC_FIELD_DEF_SIZE);
    }
    return buf;
}

void IPCServer::UpdateSchema(const SchemaHeader& header, const std::vector<FieldDef>& fields) {
    // 字段数越过 IPC_MAX_FIELDS 时，客户端会在 IPCClient.cpp:184 静默裁掉多余的，
    // 症状是"某些字段永远读不到"却全链路无报错。所以在发布点把数目记下来。
    Logger::Debug("IPC: schema published, " + std::to_string(fields.size()) + " fields"
                  + (fields.size() > IPC_MAX_FIELDS ? " —— 超过 IPC_MAX_FIELDS，客户端会静默截断" : ""));
    {
        std::lock_guard<std::mutex> lock(mutex_);
        schemaHeader_ = header;
        schemaFields_ = fields;
    }

    auto data = SerializeSchema();

    // Broadcast to all connected clients
    std::lock_guard<std::mutex> lock(clientsMutex_);
    for (auto it = clients_.begin(); it != clients_.end(); ) {
        int n = write(it->fd, data.data(), data.size());
        if (n <= 0) { close(it->fd); it = clients_.erase(it); } else { ++it; }
    }
}

void IPCServer::NotifyConfigChange() {
    PipeMessage msg{};
    msg.type = static_cast<uint8_t>(PipeMsgType::ConfigUpdate);
    msg.version = IPC_VERSION;
    std::lock_guard<std::mutex> lock(clientsMutex_);
    for (auto& c : clients_) {
        write(c.fd, &msg, PIPE_MSG_HEADER_SIZE);
    }
}

// ── 配置通道 ────────────────────────────────────────────────────────────────

void IPCServer::SetConfigBridge(ConfigSnapshotProvider provider, ConfigSetHandler handler) {
    std::lock_guard<std::mutex> lock(mutex_);
    configProvider_ = std::move(provider);
    configSetHandler_ = std::move(handler);
}

void IPCServer::SetQuitHandler(QuitHandler handler) {
    std::lock_guard<std::mutex> lock(mutex_);
    quitHandler_ = std::move(handler);
}

void IPCServer::SendConfigSnapshotToPeer(void* peerHandle) {
    // 先把 provider 抄出来再调用：配置那边可能回头碰服务端（比如查客户端数），
    // 握着 mutex_ 调用户代码迟早锁死。
    ConfigSnapshotProvider provider;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        provider = configProvider_;
    }
    if (!provider) return;

    const std::string json = provider();
    if (json.size() > IPC_CONFIG_PAYLOAD_MAX) {
        Logger::Warn("IPC: 配置快照 " + std::to_string(json.size()) + " 字节，超过上限，未发送");
        return;
    }

    PipeMessage msg{};
    msg.type = static_cast<uint8_t>(PipeMsgType::ConfigSnapshot);
    msg.version = IPC_VERSION;
    msg.payloadSize = static_cast<uint16_t>(json.size());

    // 头和 payload 必须连着写：中间插进另一条消息，对端会把 payload 当成下一条的头，
    // 之后整条流都是乱的。clientsMutex_ 在这里当写锁用（UpdateSchema 广播也拿它）。
    int fd = static_cast<int>(reinterpret_cast<intptr_t>(peerHandle));
    std::lock_guard<std::mutex> lock(clientsMutex_);
    if (write(fd, &msg, PIPE_MSG_HEADER_SIZE) != PIPE_MSG_HEADER_SIZE) return;
    if (!json.empty()) write(fd, json.data(), json.size());
}

std::string IPCServer::ReadConfigPayload(void* peerHandle, uint16_t payloadSize) {
    if (payloadSize == 0 || payloadSize > IPC_CONFIG_PAYLOAD_MAX) {
        Logger::Warn("IPC: ConfigSet payload 长度不合法: " + std::to_string(payloadSize));
        return {};
    }

    std::string buf(payloadSize, '\0');
    int fd = static_cast<int>(reinterpret_cast<intptr_t>(peerHandle));
    size_t got = 0;
    while (got < payloadSize) {
        ssize_t n = read(fd, buf.data() + got, payloadSize - got);
        if (n <= 0) return {};
        got += static_cast<size_t>(n);
    }
    return buf;
}

void IPCServer::HandleConfigSetPayload(void* peerHandle, uint16_t payloadSize) {
    const std::string json = ReadConfigPayload(peerHandle, payloadSize);
    if (json.empty()) return;

    ConfigSetHandler handler;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        handler = configSetHandler_;
    }
    if (!handler) {
        Logger::Debug("IPC: 收到 ConfigSet，但服务端没接 handler，丢弃");
        return;
    }
    handler(json);
}

void IPCServer::BroadcastConfigSnapshot() {
    ConfigSnapshotProvider provider;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        provider = configProvider_;
    }
    if (!provider) return;

    const std::string json = provider();
    if (json.size() > IPC_CONFIG_PAYLOAD_MAX) {
        Logger::Warn("IPC: 配置快照超过上限，未广播");
        return;
    }

    PipeMessage msg{};
    msg.type = static_cast<uint8_t>(PipeMsgType::ConfigSnapshot);
    msg.version = IPC_VERSION;
    msg.payloadSize = static_cast<uint16_t>(json.size());

    std::lock_guard<std::mutex> lock(clientsMutex_);
    for (auto& c : clients_) {
        if (write(c.fd, &msg, PIPE_MSG_HEADER_SIZE) != PIPE_MSG_HEADER_SIZE) continue;
        if (!json.empty()) write(c.fd, json.data(), json.size());
    }
}

} // namespace tcmt::ipc

#endif // _WIN32
