// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "sd_card.hpp"

#include "link.hpp"

#include <switch.h>

#include <ipc.h>

#include <cerrno>
#include <cstdint>
#include <cstring>
#include <dirent.h>
#include <fcntl.h>
#include <sys/iosupport.h>

namespace lsfg::plugin::sd_card {
namespace {

namespace protocol = lsfg::protocol;

// SaltySD's commands (saltysd_proc/source/service.c).
enum Command : std::uint64_t {
    end_session = 0,
    fopen_command = 20,
    fread_command = 21,
    fclose_command = 22,
    fwrite_command = 26,
    fseek_command = 23,
    ftell_command = 24,
    opendir_command = 27,
    readdir_command = 29,
    closedir_command = 30,
};

Handle g_session = INVALID_HANDLE;
int g_device = -1;
// One SaltySD session at a time: a Scope and append() take turns.
Mutex g_lock = 0;

struct Request {
    std::uint64_t command{};
    const void* body{};
    std::size_t body_size{};
    void* response{};
    std::size_t response_size{};
    const void* send{};
    std::size_t send_size{};
    void* receive{};
    std::size_t receive_size{};
};

// One request as SaltyNX's core frames them: pid, a buffer, SFCI, the
// command, the body. Returns the service's result.
[[nodiscard]] std::uint64_t transact(const Request& request) noexcept {
    if (g_session == INVALID_HANDLE) {
        return 1;
    }
    IpcCommand c;
    ipcInitialize(&c);
    ipcSendPid(&c);
    if (request.send != nullptr) {
        ipcAddSendBuffer(&c, request.send, request.send_size, BufferType_Normal);
    }
    if (request.receive != nullptr) {
        ipcAddRecvBuffer(&c, request.receive, request.receive_size, BufferType_Normal);
    }
    // The body padded as the core's Request<Body> is (RawSize).
    const std::size_t raw_size = 16 + ((request.body_size + 7U) & ~std::size_t{7});
    auto* const raw = static_cast<std::uint64_t*>(ipcPrepareHeader(&c, raw_size));
    std::memset(raw, 0, raw_size);
    raw[0] = SFCI_MAGIC;
    raw[1] = request.command;
    if (request.body_size != 0) {
        std::memcpy(reinterpret_cast<std::uint8_t*>(raw) + 16, request.body, request.body_size);
    }
    if (R_FAILED(ipcDispatch(g_session))) {
        return 1;
    }
    IpcParsedCommand parsed;
    ipcParse(&parsed);
    const auto* const response = static_cast<const std::uint64_t*>(parsed.Raw);
    if (request.response_size != 0) {
        std::memcpy(request.response, reinterpret_cast<const std::uint8_t*>(response) + 16, request.response_size);
    }
    return response[1];
}

int open_file(struct _reent* r, void* file_struct, const char* path, int flags, int) {
    if ((flags & O_ACCMODE) != O_RDONLY) {
        r->_errno = EROFS;
        return -1;
    }
    char mode[4] = "rb";
    std::uint32_t id = 0;
    const std::uint64_t result = transact(Request{fopen_command, mode, sizeof(mode), &id, sizeof(id), path,
        std::strlen(path) + 1, nullptr, 0});
    if (result != 0 || id == 0) {
        link::count(protocol::diag_sd_open_failures);
        link::set(protocol::diag_sd_last_open_result, static_cast<std::uint32_t>(result));
    } else {
        link::count(protocol::diag_sd_opens);
    }
    if (result != 0 || id == 0) {
        r->_errno = ENOENT;
        return -1;
    }
    std::memcpy(file_struct, &id, sizeof(id));
    return 0;
}

int close_file(struct _reent*, void* fd) {
    std::uint32_t id = 0;
    std::memcpy(&id, fd, sizeof(id));
    return static_cast<int>(transact(Request{fclose_command, &id, sizeof(id), nullptr, 0, nullptr, 0, nullptr, 0}));
}

ssize_t read_file(struct _reent* r, void* fd, char* ptr, size_t len) {
    std::uint32_t id = 0;
    std::memcpy(&id, fd, sizeof(id));
    struct Body {
        std::uint64_t size;
        std::uint64_t count;
        std::uint32_t id;
    } body{1, len, id};
    std::uint64_t got = 0;
    if (transact(Request{fread_command, &body, sizeof(body), &got, sizeof(got), nullptr, 0, ptr, len}) != 0) {
        r->_errno = EIO;
        return -1;
    }
    return static_cast<ssize_t>(got);
}

off_t seek_file(struct _reent* r, void* fd, off_t position, int origin) {
    std::uint32_t id = 0;
    std::memcpy(&id, fd, sizeof(id));
    struct Body {
        std::int64_t offset;
        int origin;
        std::uint32_t id;
    } body{position, origin, id};
    if (transact(Request{fseek_command, &body, sizeof(body), nullptr, 0, nullptr, 0, nullptr, 0}) != 0) {
        r->_errno = EINVAL;
        return -1;
    }
    std::uint64_t at = 0;
    if (transact(Request{ftell_command, &id, sizeof(id), &at, sizeof(at), nullptr, 0, nullptr, 0}) != 0) {
        r->_errno = EIO;
        return -1;
    }
    return static_cast<off_t>(at);
}

const devoptab_t g_devoptab = [] {
    devoptab_t device{};
    device.name = "sdmc";
    device.structSize = sizeof(std::uint32_t);
    device.open_r = &open_file;
    device.close_r = &close_file;
    device.read_r = &read_file;
    device.seek_r = &seek_file;
    return device;
}();

[[nodiscard]] bool connect() noexcept {
    // SaltyNX serves one session at a time and FPSLocker's overlay takes it
    // every second: up to two seconds of tries.
    ::Result last = 0;
    for (int attempt = 0; attempt < 40; ++attempt) {
        last = svcConnectToNamedPort(&g_session, "SaltySD");
        if (R_SUCCEEDED(last)) {
            link::count(protocol::diag_sd_connects);
            return true;
        }
        g_session = INVALID_HANDLE;
        svcSleepThread(50'000'000);
    }
    link::count(protocol::diag_sd_connect_failures);
    link::set(protocol::diag_sd_last_result, static_cast<std::uint32_t>(last));
    return false;
}

void disconnect() noexcept {
    if (g_session != INVALID_HANDLE) {
        static_cast<void>(transact(Request{end_session, nullptr, 0, nullptr, 0, nullptr, 0, nullptr, 0}));
        svcCloseHandle(g_session);
        g_session = INVALID_HANDLE;
    }
}

} // namespace

Scope::Scope() noexcept {
    mutexLock(&g_lock);
    if (!connect()) {
        return;
    }
    g_device = AddDevice(&g_devoptab);
    ready_ = g_device >= 0;
    if (!ready_) {
        link::count(protocol::diag_sd_device_failures);
    }
}

Scope::~Scope() {
    if (g_device >= 0) {
        RemoveDevice("sdmc:");
        g_device = -1;
    }
    disconnect();
    mutexUnlock(&g_lock);
}

bool append(const char* const path, const char* const data, const std::size_t size) noexcept {
    mutexLock(&g_lock);
    bool written = false;
    if (connect()) {
        char mode[4] = "ab";
        std::uint32_t id = 0;
        if (transact(Request{fopen_command, mode, sizeof(mode), &id, sizeof(id), path, std::strlen(path) + 1, nullptr, 0})
                == 0
            && id != 0) {
            struct Body {
                std::uint64_t size;
                std::uint64_t count;
                std::uint32_t id;
            } body{1, size, id};
            std::uint64_t put = 0;
            written = transact(Request{fwrite_command, &body, sizeof(body), &put, sizeof(put), data, size, nullptr, 0}) == 0
                && put == size;
            static_cast<void>(transact(Request{fclose_command, &id, sizeof(id), nullptr, 0, nullptr, 0, nullptr, 0}));
        }
        disconnect();
    }
    mutexUnlock(&g_lock);
    return written;
}

std::vector<std::string> directories(const char* const path) {
    std::vector<std::string> names;
    std::uint32_t id = 0;
    if (transact(Request{opendir_command, nullptr, 0, &id, sizeof(id), path, std::strlen(path) + 1, nullptr, 0}) != 0
        || id == 0) {
        return names;
    }
    for (;;) {
        struct dirent entry {};
        if (transact(Request{readdir_command, &id, sizeof(id), nullptr, 0, nullptr, 0, &entry, sizeof(entry)}) != 0) {
            break;
        }
        if (entry.d_type == DT_DIR && std::strcmp(entry.d_name, ".") != 0 && std::strcmp(entry.d_name, "..") != 0) {
            names.emplace_back(entry.d_name);
        }
    }
    static_cast<void>(transact(Request{closedir_command, &id, sizeof(id), nullptr, 0, nullptr, 0, nullptr, 0}));
    return names;
}

} // namespace lsfg::plugin::sd_card
