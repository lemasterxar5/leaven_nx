// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <lsfg/common/protocol.hpp>

namespace lsfg::plugin::link {

// Reserves the LinkBlock in SaltyNX's shared memory. Without it the runtime
// runs with the profile's settings and no overlay control.
[[nodiscard]] bool prepare() noexcept;

[[nodiscard]] bool ready() noexcept;

// SaltyNX's whole shared memory, as prepare() mapped it; null without it.
[[nodiscard]] void* shared_memory() noexcept;

// The overlay's latest stable control block. Returns false and leaves out as
// it was when the overlay is mid-write or has written something invalid.
[[nodiscard]] bool read_control(protocol::ControlBlock& out) noexcept;

// Seeds the control block (from the title's profile) before the overlay
// writes one.
void seed_control(const protocol::ControlBlock& control) noexcept;

// Publishes the runtime's status with the seqlock the overlay expects.
void write_status(const protocol::StatusBlock& status) noexcept;

// The overlay's diagnostic counters: no lock, any thread.
void count(protocol::DiagCounter counter, std::uint32_t amount = 1) noexcept;
void set(protocol::DiagCounter counter, std::uint32_t value) noexcept;
[[nodiscard]] std::uint32_t get(protocol::DiagCounter counter) noexcept;  // 0 without the block

} // namespace lsfg::plugin::link
