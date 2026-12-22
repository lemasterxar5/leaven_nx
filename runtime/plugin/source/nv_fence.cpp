// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// deko3d's fence waits, in place of libnx's (linked with --wrap).
//
// libnx's nvFenceWait takes nvhost-ctrl event slots from 0 upward, registers
// them and keeps them registered until nvFenceExit. The runtime's device
// works on the game's nvdrv session, where the game's own nv library picks
// its event slots from 0 upward too, without knowing of libnx's: once
// generation had waited on the GPU, Sparking Zero's video decoder could not
// register its event and failed to open (NvMMLiteOpenBlock read a null
// pointer), whatever memory the heap or the session had left.
//
// Here a wait takes a slot from the top of the 64 and gives it back, unregistered,
// when it ends: nothing of the session is held between waits. The wait
// itself is libnx's: register, the event, an asynchronous wait, a cancel
// on timeout.

#include <switch.h>

#include <atomic>
#include <cstdint>

extern "C" {
Result __real_nvFenceWait(NvFence* fence, s32 timeout_us);
Result __wrap_nvFenceWait(NvFence* fence, s32 timeout_us);
Result __wrap_nvMultiFenceWait(NvMultiFence* fences, s32 timeout_us);
}

namespace {

// Slots 63 down to 48: the game's library takes the lowest free ones.
constexpr std::uint32_t top_slot = 63;
constexpr std::uint32_t slot_count = 16;
constexpr std::uint32_t event_flag = 0x1000'0000U;

std::atomic<std::uint32_t> g_used{};

// A free slot not in tried, taken; -1 when none is left.
int take(const std::uint32_t tried) noexcept {
    std::uint32_t used = g_used.load(std::memory_order_acquire);
    for (;;) {
        const std::uint32_t free = ~(used | tried) & ((1U << slot_count) - 1U);
        if (free == 0) {
            return -1;
        }
        const int bit = __builtin_ctz(free);
        if (g_used.compare_exchange_weak(used, used | (1U << bit), std::memory_order_acq_rel)) {
            return bit;
        }
    }
}

void give_back(const int bit) noexcept {
    g_used.fetch_and(~(1U << bit), std::memory_order_acq_rel);
}

} // namespace

extern "C" Result __wrap_nvFenceWait(NvFence* const fence, const s32 timeout_us) {
    // Before 2.0.0 libnx's wait lets the service pick the event.
    if (hosversionBefore(2, 0, 0)) {
        return __real_nvFenceWait(fence, timeout_us);
    }
    const u32 fd = nvFenceGetFd();
    const Result pending = MAKERESULT(Module_LibnxNvidia, LibnxNvidiaError_Timeout);
    std::uint32_t tried = 0;
    for (;;) {
        const int bit = take(tried);
        if (bit < 0) {
            return MAKERESULT(Module_Libnx, LibnxError_OutOfMemory);
        }
        tried |= 1U << bit;
        const u32 slot = top_slot - static_cast<u32>(bit);

        // Taken by the game: the next one.
        if (R_FAILED(nvioctlNvhostCtrl_EventRegister(fd, slot))) {
            give_back(bit);
            continue;
        }

        Event event{};
        Result rc = nvQueryEvent(fd, event_flag | slot, &event);
        if (R_SUCCEEDED(rc)) {
            rc = nvioctlNvhostCtrl_EventWaitAsync(fd, fence->id, fence->value, timeout_us, slot);
            if (R_VALUE(rc) == R_VALUE(pending)) {
                const u64 timeout_ns = timeout_us < 0 ? UINT64_MAX : static_cast<u64>(timeout_us) * 1000U;
                const Result waited = eventWait(&event, timeout_ns);
                if (R_VALUE(waited) == KERNELRESULT(TimedOut)) {
                    // Cancels the wait before the slot is let go.
                    static_cast<void>(nvioctlNvhostCtrl_EventSignal(fd, event_flag | slot));
                    rc = pending;
                } else {
                    rc = waited;
                }
            }
            eventClose(&event);
        }
        static_cast<void>(nvioctlNvhostCtrl_EventUnregister(fd, slot));
        give_back(bit);
        return rc;
    }
}

// libnx's calls its own nvFenceWait, which --wrap does not reach.
extern "C" Result __wrap_nvMultiFenceWait(NvMultiFence* const fences, const s32 timeout_us) {
    for (u32 index = 0; index < fences->num_fences; ++index) {
        const Result rc = __wrap_nvFenceWait(&fences->fences[index], timeout_us);
        if (R_FAILED(rc)) {
            return rc;
        }
    }
    return 0;
}
