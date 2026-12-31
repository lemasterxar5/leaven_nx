// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// Built with deko3d's own sources (cmake/LsfgDeko3d.cmake): its writer is not
// in its interface.

#include <cstdint>

#include <lsfg/deko3d/compute_wait.hpp>

#include "cmdbuf_writer.h"

namespace lsfg::deko3d {
namespace {

// The compute engine's own methods (NVIDIA's clb1c0.h, MAXWELL_COMPUTE_B; by
// words, as deko3d numbers them): NVB1C0_WAIT_FOR_IDLE, which deko3d's
// ComputeQueue sends when its ring of jobs wraps, and
// NVB1C0_INVALIDATE_TEXTURE_DATA_CACHE_NO_WFI, 0 for all its lines.
constexpr std::uint16_t wait_for_idle = 0x0110U / 4U;
constexpr std::uint16_t invalidate_texture_data_no_wfi = 0x1288U / 4U;

} // namespace

void compute_wait(const DkCmdBuf commands, const bool images) noexcept {
    dk::detail::CmdBufWriter<> writer{commands};
    writer.reserve(2);
    writer << maxwell::MakeInlineCmd(maxwell::SubchannelCompute, wait_for_idle, 0);
    if (images) {
        writer << maxwell::MakeInlineCmd(maxwell::SubchannelCompute, invalidate_texture_data_no_wfi, 0);
    }
}

} // namespace lsfg::deko3d
