// Copyright 2026 StevensND / nfsmw-nx contributors, Bánh Mì, leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#pragma once

// Up to 3.2.2, Lossless.dll holds LSFG's compute shaders twice, as DXBC and as
// SPIR-V. From 3.3.0 on it holds the DXBC alone, and everything here reads
// SPIR-V: this turns one into the other (renut's port 1120, after nfsmw-nx).
// From the 3.2.2's own DXBC it gives the same pictures as that DLL's SPIR-V:
// 99.99 % of the bytes the same and the rest one step of 255 away
// (docs/progress.md).

#include <cstdint>
#include <span>
#include <string>
#include <vector>

namespace lsfg::dxbc {

enum class Form : std::uint8_t {
    none,       // no LSFG shaders in a form known here: the reason in why
    has_spirv,  // the DLL holds SPIR-V already: read it as it is (out stays empty)
    converted,  // out: a small PE file with the same shaders as SPIR-V, in the two blocks shaders::identify looks for
};

// The whole DLL is checked as it is read: one of another kind, or a damaged
// one, is refused and never read past its end.
[[nodiscard]] Form with_spirv(std::span<const std::uint8_t> dll, std::vector<std::uint8_t>& out, std::string& why);

} // namespace lsfg::dxbc
