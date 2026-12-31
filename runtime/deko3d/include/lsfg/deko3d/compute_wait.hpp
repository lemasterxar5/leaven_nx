// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

#include <deko3d.h>

namespace lsfg::deko3d {

// The wait between two waves of dispatches: every dispatch before it done
// and, with images, nothing of the texture cache kept. What
// dkCmdBufBarrier(DkBarrier_Primitives, DkInvalidateFlags_Image or 0) does,
// asked of the compute engine and not of the 3D one: with no draws among the
// dispatches, each of deko3d's is a change to the other engine and back, and
// the GPU stops for every change (docs/optimizaciones-gpu.md).
void compute_wait(DkCmdBuf commands, bool images) noexcept;

} // namespace lsfg::deko3d
