#include "IPCClient.h"
#include "../Utils/Logger.h"
#include <cstring>
#include <algorithm>
#include <optional>

#ifndef _WIN32
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <fcntl.h>
#include <poll.h>
#include <cerrno>
#endif

namespace tcmt::ipc {

IPCClient::IPCClient()  = default;
IPCClient::~IPCClient() { Disconnect(); }

void IPCClient::Disconnect() {
#ifndef _WIN32
    if (ownsShm_ && shmPtr_ && shmPtr_ != MAP_FAILED) { munmap(shmPtr_, shmSize_); shmPtr_ = nullptr; }
    if (sockFd_ != -1) { close(sockFd_); sockFd_ = -1; }
#else
    if (ownsShm_ && shmPtr_) { UnmapViewOfFile(shmPtr_); shmPtr_ = nullptr; }
    if (ownsShm_ && shmHandle_) { CloseHandle(shmHandle_); shmHandle_ = nullptr; }
    if (pipeHandle_ != INVALID_HANDLE_VALUE) { CloseHandle(pipeHandle_); pipeHandle_ = INVALID_HANDLE_VALUE; }
#endif
    connected_ = false;
    ownsShm_ = false;
    shmPtr_ = nullptr;
    shmSize_ = 0;
    fields_.clear();
}

int IPCClient::ReadPipe(void* buf, size_t len) {
#ifndef _WIN32
    return read(sockFd_, buf, len);
#else
    DWORD n = 0;
    return ReadFile(pipeHandle_, buf, (DWORD)len, &n, nullptr) ? (int)n : -1;
#endif
}

int IPCClient::WritePipe(const void* buf, size_t len) {
#ifndef _WIN32
    return write(sockFd_, buf, len);
#else
    DWORD n = 0;
    return WriteFile(pipeHandle_, buf, (DWORD)len, &n, nullptr) ? (int)n : -1;
#endif
}

// === Connect ===
bool IPCClient::Connect() {
    Disconnect();
    if (!ConnectSocket()) return false;
    if (!Handshake()) { Disconnect(); return false; }
    if (!OpenSharedMemory()) { Disconnect(); return false; }
    ownsShm_ = true;
    connected_ = true;
    return true;
}

bool IPCClient::IsPeerAlive() {
    if (!connected_) return false;
#ifndef _WIN32
    if (sockFd_ == -1) return false;
    struct pollfd pfd = {sockFd_, POLLIN, 0};
    const int rc = poll(&pfd, 1, 0);
    if (rc < 0) return false;               // socket already torn down
    if (rc == 0) return true;               // no event, peer still there
    // Readable with nothing to read or an error/hangup means the far end is gone.
    return (pfd.revents & (POLLHUP | POLLERR | POLLNVAL)) == 0;
#else
    if (pipeHandle_ == INVALID_HANDLE_VALUE) return false;
    DWORD available = 0;
    return PeekNamedPipe(pipeHandle_, nullptr, 0, nullptr, &available, nullptr) != 0;
#endif
}

uint32_t IPCClient::WriteSequence() const {
    if (!shmPtr_ || shmSize_ < sizeof(uint32_t)) return 0;
#ifndef _WIN32
    if (shmPtr_ == MAP_FAILED) return 0;
#endif
    uint32_t seq = 0;
    std::memcpy(&seq, shmPtr_, sizeof(seq));
    return seq;
}

void IPCClient::ClosePipe() {
#ifndef _WIN32
    if (sockFd_ != -1) { close(sockFd_); sockFd_ = -1; }
#else
    if (pipeHandle_ != INVALID_HANDLE_VALUE) { CloseHandle(pipeHandle_); pipeHandle_ = INVALID_HANDLE_VALUE; }
#endif
}

bool IPCClient::ConnectDirect(void* shmPtr, size_t shmSize,
                               const SchemaHeader& header,
                               const std::vector<FieldDef>& fields) {
    Disconnect();
    if (!shmPtr || shmSize == 0) { lastError_ = "ConnectDirect: null shm or zero size"; return false; }
    shmPtr_ = shmPtr;
    shmSize_ = shmSize;
    schemaHeader_ = header;
    fields_.clear();
    for (const auto& f : fields) {
        fields_[f.name] = f;
    }
    ownsShm_ = false;  // caller owns the memory
    connected_ = true;
    Logger::Debug("IPCClient: direct-connected, " + std::to_string(fields_.size()) + " fields, totalSize=" + std::to_string(schemaHeader_.totalSize));
    return true;
}

bool IPCClient::ConnectSocket() {
#ifndef _WIN32
    sockFd_ = socket(AF_UNIX, SOCK_STREAM, 0);
    if (sockFd_ == -1) { lastError_ = "socket() failed"; return false; }

    // Set non-blocking to avoid blocking on connect() when no server is running
    int flags = fcntl(sockFd_, F_GETFL, 0);
    fcntl(sockFd_, F_SETFL, flags | O_NONBLOCK);

    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    strncpy(addr.sun_path, IPC_SOCK_PATH, sizeof(addr.sun_path) - 1);

    int rc = connect(sockFd_, (struct sockaddr*)&addr, sizeof(addr));
    if (rc == -1 && errno != EINPROGRESS) {
        lastError_ = std::string("connect() failed: ") + strerror(errno);
        close(sockFd_); sockFd_ = -1;
        return false;
    }

    if (rc == -1) {
        // Wait for connection with 500ms timeout
        struct pollfd pfd = {sockFd_, POLLOUT, 0};
        int ret = poll(&pfd, 1, 500);
        if (ret <= 0) {
            lastError_ = "connect() timeout — no TCMT instance running";
            close(sockFd_); sockFd_ = -1;
            return false;
        }
        // Verify connection succeeded
        int err = 0;
        socklen_t len = sizeof(err);
        getsockopt(sockFd_, SOL_SOCKET, SO_ERROR, &err, &len);
        if (err != 0) {
            lastError_ = std::string("connect() error: ") + strerror(err);
            close(sockFd_); sockFd_ = -1;
            return false;
        }
    }

    // Restore blocking mode
    fcntl(sockFd_, F_SETFL, flags);
#else
    std::string pipePath = "\\\\.\\pipe\\TCMT_IPC_Pipe";
    pipeHandle_ = CreateFileA(pipePath.c_str(), GENERIC_READ | GENERIC_WRITE,
                              0, nullptr, OPEN_EXISTING, 0, nullptr);
    if (pipeHandle_ == INVALID_HANDLE_VALUE) {
        lastError_ = "NamedPipe connect failed: " + std::to_string(GetLastError());
        return false;
    }
    DWORD mode = PIPE_READMODE_MESSAGE;
    SetNamedPipeHandleState(pipeHandle_, &mode, nullptr, nullptr);
#endif
    return true;
}

bool IPCClient::Handshake() {
    // 1. Send HELLO (with client type in payload)
    PipeMessage hello;
    hello.type    = static_cast<uint8_t>(PipeMsgType::Hello);
    hello.version = IPC_VERSION;
    hello.payloadSize = 1;  // 1-byte client type
    if (WritePipe(&hello, PIPE_MSG_HEADER_SIZE) != (int)PIPE_MSG_HEADER_SIZE) {
        lastError_ = "HELLO write failed";
        return false;
    }
    uint8_t clientType = static_cast<uint8_t>(ClientType::MCP);
    if (WritePipe(&clientType, 1) != 1) {
        lastError_ = "HELLO payload write failed";
        return false;
    }

    // 2. Read HELLO_ACK
    PipeMessage msg;
    if (ReadPipe(&msg, PIPE_MSG_HEADER_SIZE) != (int)PIPE_MSG_HEADER_SIZE ||
        msg.type != static_cast<uint8_t>(PipeMsgType::HelloAck)) {
        lastError_ = "HELLO_ACK not received";
        return false;
    }

    // 3. Read SCHEMA
    SchemaHeader schemaHeader;
    if (ReadPipe(&schemaHeader, IPC_SCHEMA_HEADER_SIZE) != (int)IPC_SCHEMA_HEADER_SIZE ||
        schemaHeader.magic != IPC_MAGIC) {
        lastError_ = "Schema header invalid";
        return false;
    }

    int fieldCount = schemaHeader.fieldCount;
    if (fieldCount > (int)IPC_MAX_FIELDS) fieldCount = IPC_MAX_FIELDS;
    std::vector<FieldDef> fieldBuf(fieldCount);
    size_t fieldBytes = fieldCount * IPC_FIELD_DEF_SIZE;
    size_t total = 0;
    while (total < fieldBytes) {
        int n = ReadPipe(reinterpret_cast<char*>(fieldBuf.data()) + total, fieldBytes - total);
        if (n <= 0) { lastError_ = "Schema fields read failed"; return false; }
        total += n;
    }

    schemaHeader_ = schemaHeader;
    fields_.clear();
    for (int i = 0; i < fieldCount; ++i) {
        fields_[fieldBuf[i].name] = fieldBuf[i];
    }
    Logger::Debug("IPCClient: schema received, " + std::to_string(fields_.size()) + " fields, totalSize=" + std::to_string(schemaHeader.totalSize));

    // 4. Send ACK
    PipeMessage ack;
    ack.type    = static_cast<uint8_t>(PipeMsgType::Ack);
    ack.version = IPC_VERSION;
    if (WritePipe(&ack, PIPE_MSG_HEADER_SIZE) != (int)PIPE_MSG_HEADER_SIZE) {
        lastError_ = "ACK write failed";
        return false;
    }

    return true;
}

bool IPCClient::OpenSharedMemory() {
#ifndef _WIN32
    int fd = shm_open("/tcmt_ipc_shm", O_RDONLY, 0);
    if (fd == -1) { lastError_ = "shm_open failed"; return false; }
    shmSize_ = schemaHeader_.totalSize;
    shmPtr_ = mmap(nullptr, shmSize_, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (shmPtr_ == MAP_FAILED) { shmPtr_ = nullptr; lastError_ = "mmap failed"; return false; }
#else
    shmSize_ = schemaHeader_.totalSize;
    shmHandle_ = OpenFileMappingA(FILE_MAP_READ, FALSE, "Global\\SystemMonitorSharedMemory");
    if (!shmHandle_) { lastError_ = "OpenFileMapping failed"; return false; }
    shmPtr_ = MapViewOfFile(shmHandle_, FILE_MAP_READ, 0, 0, shmSize_);
    if (!shmPtr_) { CloseHandle(shmHandle_); shmHandle_ = nullptr; lastError_ = "MapViewOfFile failed"; return false; }
#endif
    return true;
}

// === Field readers ===
bool IPCClient::HasField(const std::string& name) const {
    return fields_.find(name) != fields_.end();
}

static const FieldDef* Find(const std::map<std::string, FieldDef>& fields, const std::string& name) {
    auto it = fields.find(name);
    return it != fields.end() ? &it->second : nullptr;
}

std::optional<std::string> IPCClient::ReadString(const std::string& name) {
    if (!shmPtr_) return std::nullopt;
    auto* f = Find(fields_, name); if (!f || f->size == 0) return std::nullopt;
    size_t maxLen = (std::min)((size_t)f->size, shmSize_ - f->offset);
    if (maxLen == 0) return std::nullopt;
    const char* src = static_cast<const char*>(shmPtr_) + f->offset;
    size_t len = 0;
    while (len < maxLen && src[len] != '\0') ++len;
    if (len == 0) return std::string();
    return std::string(src, len);
}

// Generic size-aware numeric reader — zero-extends smaller fields to the target type
template<typename T> static std::optional<T> ReadNumeric(const FieldDef* f, const void* shmPtr, size_t shmSize) {
    if (!f || f->offset + f->size > shmSize) return std::nullopt;
    T val = 0;
    memcpy(&val, static_cast<const char*>(shmPtr) + f->offset, (std::min)(sizeof(T), (size_t)f->size));
    return val;
}

std::optional<double> IPCClient::ReadFloat64(const std::string& name) {
    auto* f = Find(fields_, name);
    return ReadNumeric<double>(f, shmPtr_, shmSize_);
}

std::optional<float> IPCClient::ReadFloat32(const std::string& name) {
    auto* f = Find(fields_, name);
    return ReadNumeric<float>(f, shmPtr_, shmSize_);
}

// 按字段实际宽度读浮点。schema 里 float 和 double 都算"浮点"，调用点往往不知道自己是哪一种。
//
// 为什么必须有这个：用 ReadFloat64 去读一个 4 字节的 float 不会失败 —— ReadNumeric 里是
// `memcpy(&val, …, min(sizeof(T), f->size))`，只覆盖低 4 字节、高 4 字节留 0，拼出来是个
// 非规格化 double（float 的 5.0 会读成 1e-314 那个量级）。它既不是 null 也不是合理值，
// 是"看起来像数"的垃圾，`value_or()` 之类的兜底完全拦不住。
// 之前 MCP 的 get_cpu_status / get_gpu_status 报给 AI 的就是这么来的数。
std::optional<double> IPCClient::ReadFloat(const std::string& name) {
    auto* f = Find(fields_, name);
    if (!f) return std::nullopt;
    if (f->size >= sizeof(double)) return ReadNumeric<double>(f, shmPtr_, shmSize_);
    if (f->size >= sizeof(float)) {
        auto v = ReadNumeric<float>(f, shmPtr_, shmSize_);
        if (v) return std::optional<double>(static_cast<double>(*v));
    }
    return std::nullopt;
}

std::optional<uint64_t> IPCClient::ReadUInt64(const std::string& name) {
    auto* f = Find(fields_, name);
    return ReadNumeric<uint64_t>(f, shmPtr_, shmSize_);
}

std::optional<int32_t> IPCClient::ReadInt32(const std::string& name) {
    auto* f = Find(fields_, name);
    return ReadNumeric<int32_t>(f, shmPtr_, shmSize_);
}

std::optional<bool> IPCClient::ReadBool(const std::string& name) {
    auto* f = Find(fields_, name);
    if (!shmPtr_ || !f) return std::nullopt;
    if (f->offset >= shmSize_) return std::nullopt;
    return static_cast<const char*>(shmPtr_)[f->offset] != 0;
}

} // namespace tcmt::ipc
