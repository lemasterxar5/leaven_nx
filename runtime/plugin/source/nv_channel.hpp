// Copyright 2026 lsfg switch contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// The game's NvRmChannelOpen, watched. Sparking Zero's video decoder
// (NvMMDecTVMRCreateParser, in the multimedia module) logs "Could not get
// NVDEC Channel handle" when it fails, then reads a null pointer in its
// cleanup (NvMMLiteOpenBlock + 0x3d8): this happened only while the runtime
// had its GPU channel on the game's nvdrv session. A failed open is retried
// for 100 ms; if it still fails, the hook stops the game itself with what
// it saw in its registers (x0 'LSFGNVDC', x1 the NvError, x2 the module,
// x3 the attempts), for the crash report.

namespace lsfg::plugin::nv_channel {

// At the deferred install. False when nothing imports NvRmChannelOpen.
bool arm() noexcept;

} // namespace lsfg::plugin::nv_channel
