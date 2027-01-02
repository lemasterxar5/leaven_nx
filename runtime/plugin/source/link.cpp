// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "link.hpp"

#include <switch.h>

#include <saltysd_ipc.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace lsfg::plugin::link {
namespace {

constexpr std::size_t salty_shared_size = 0x1000;
// SaltyNX keeps the first 4 bytes of its shared memory for itself (the
// display's refresh at byte 1) yet hands out offset 0 to the first
// reservation: the block starts past them.
constexpr std::size_t salty_header_size = 8;
constexpr std::size_t reservation_size
    = salty_header_size + sizeof(protocol::LinkBlock) + alignof(protocol::LinkBlock) - 1;

SharedMemory g_memory{};
protocol::LinkBlock* g_link{};

} // namespace

bool prepare() noexcept {
    if (g_link != nullptr) {
        return true;
    }
    ptrdiff_t offset = 0;
    if (R_FAILED(SaltySD_CheckIfSharedMemoryAvailable(&offset, reservation_size)) || offset < 0) {
        return false;
    }
    Handle handle = INVALID_HANDLE;
    if (R_FAILED(SaltySD_GetSharedMemoryHandle(&handle)) || handle == INVALID_HANDLE) {
        return false;
    }
    shmemLoadRemote(&g_memory, handle, salty_shared_size, Perm_Rw);
    if (R_FAILED(shmemMap(&g_memory))) {
        shmemClose(&g_memory);
        g_memory = {};
        return false;
    }
    const auto base = reinterpret_cast<std::uintptr_t>(shmemGetAddr(&g_memory));
    const std::uintptr_t aligned
        = (base + static_cast<std::uintptr_t>(offset) + salty_header_size + alignof(protocol::LinkBlock) - 1)
        & ~(static_cast<std::uintptr_t>(alignof(protocol::LinkBlock)) - 1);
    if (aligned + sizeof(protocol::LinkBlock) > base + salty_shared_size) {
        shmemClose(&g_memory);
        g_memory = {};
        return false;
    }
    g_link = reinterpret_cast<protocol::LinkBlock*>(aligned);
    protocol::initialize(*g_link);
    return true;
}

bool ready() noexcept {
    return g_link != nullptr;
}

void* shared_memory() noexcept {
    return g_link != nullptr ? shmemGetAddr(&g_memory) : nullptr;
}

bool read_control(protocol::ControlBlock& out) noexcept {
    if (g_link == nullptr) {
        return false;
    }
    std::atomic_ref sequence{g_link->control.sequence};
    const std::uint64_t before = sequence.load(std::memory_order_acquire);
    if (!protocol::sequence_is_stable(before)) {
        return false;
    }
    protocol::ControlBlock copy;
    std::memcpy(&copy, &g_link->control, sizeof(copy));
    std::atomic_thread_fence(std::memory_order_acquire);
    if (sequence.load(std::memory_order_relaxed) != before) {
        return false;
    }
    copy.sequence = before;
    if (!succeeded(protocol::validate(copy))) {
        return false;
    }
    out = copy;
    return true;
}

void seed_control(const protocol::ControlBlock& control) noexcept {
    if (g_link == nullptr) {
        return;
    }
    std::atomic_ref sequence{g_link->control.sequence};
    const std::uint64_t at = sequence.load(std::memory_order_relaxed);
    sequence.store(at | 1U, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_release);
    protocol::ControlBlock copy = control;
    copy.sequence = at | 1U;
    std::memcpy(&g_link->control, &copy, sizeof(copy));
    std::atomic_thread_fence(std::memory_order_release);
    sequence.store((at | 1U) + 1U, std::memory_order_release);
}

void write_status(const protocol::StatusBlock& status) noexcept {
    if (g_link == nullptr) {
        return;
    }
    std::atomic_ref sequence{g_link->status.sequence};
    const std::uint64_t at = sequence.load(std::memory_order_relaxed);
    sequence.store(at | 1U, std::memory_order_release);
    std::atomic_thread_fence(std::memory_order_release);
    protocol::StatusBlock copy = status;
    copy.sequence = at | 1U;
    std::memcpy(&g_link->status, &copy, sizeof(copy));
    std::atomic_thread_fence(std::memory_order_release);
    sequence.store((at | 1U) + 1U, std::memory_order_release);
}

void count(const protocol::DiagCounter counter, const std::uint32_t amount) noexcept {
    if (g_link != nullptr && counter < protocol::diag_count_) {
        std::atomic_ref<std::uint32_t>{g_link->diag.counters[counter]}.fetch_add(amount, std::memory_order_relaxed);
    }
}

void set(const protocol::DiagCounter counter, const std::uint32_t value) noexcept {
    if (g_link != nullptr && counter < protocol::diag_count_) {
        std::atomic_ref<std::uint32_t>{g_link->diag.counters[counter]}.store(value, std::memory_order_relaxed);
    }
}

std::uint32_t get(const protocol::DiagCounter counter) noexcept {
    return g_link != nullptr && counter < protocol::diag_count_
        ? std::atomic_ref<std::uint32_t>{g_link->diag.counters[counter]}.load(std::memory_order_relaxed)
        : 0U;
}

} // namespace lsfg::plugin::link
