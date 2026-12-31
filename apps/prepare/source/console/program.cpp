// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include "program.hpp"

#include <lsfg/common/dksh.hpp>

#include <cstring>

namespace leaven::console {
namespace {

[[nodiscard]] constexpr std::uint32_t aligned(const std::uint32_t size) noexcept {
    return (size + DK_SHADER_CODE_ALIGNMENT - 1U) & ~(DK_SHADER_CODE_ALIGNMENT - 1U);
}

} // namespace

bool Program::create(const DkDevice device, const std::span<const std::uint8_t> vertex_dksh,
    const std::span<const std::uint8_t> fragment_dksh) noexcept {
    lsfg::dksh::FileHeader first;
    lsfg::dksh::FileHeader second;
    std::memcpy(&first, vertex_dksh.data(), sizeof(first));
    std::memcpy(&second, fragment_dksh.data(), sizeof(second));
    const std::uint32_t offset = aligned(first.code_size);
    if (!code.create(device, offset + aligned(second.code_size) + DK_SHADER_CODE_UNUSABLE_SIZE,
            shared_memory | DkMemBlockFlags_Code)) {
        return false;
    }
    const auto load = [this](const std::span<const std::uint8_t> bytes, const lsfg::dksh::FileHeader& header,
                          const std::uint32_t at, DkShader& shader) {
        std::memcpy(static_cast<std::uint8_t*>(code.cpu()) + at, bytes.data() + header.control_size, header.code_size);
        DkShaderMaker maker;
        dkShaderMakerDefaults(&maker, code.handle(), at);
        maker.control = bytes.data();
        dkShaderInitialize(&shader, &maker);
        return dkShaderIsValid(&shader);
    };
    return load(vertex_dksh, first, 0, vertex) && load(fragment_dksh, second, offset, fragment);
}

} // namespace leaven::console
