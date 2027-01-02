// Copyright 2026 PalindromicBreadLoaf (palindromicbreadloaf@tuta.com)
// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

#include <lsfg/common/profile.hpp>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace lsfg::profile {
namespace {

enum class Section : std::uint8_t {
    none,
    title,
    builds,
    presentation,
    settings,
    upscale,
    ignored,
};

[[nodiscard]] constexpr bool is_space(const char character) noexcept {
    return character == ' ' || character == '\t' || character == '\r' || character == '\f'
        || character == '\v';
}

[[nodiscard]] std::string_view trim(std::string_view text) noexcept {
    while (!text.empty() && is_space(text.front())) {
        text.remove_prefix(1);
    }
    while (!text.empty() && is_space(text.back())) {
        text.remove_suffix(1);
    }
    return text;
}

[[nodiscard]] bool parse_hex_id(const std::string_view text, std::uint64_t& out) noexcept {
    if (text.size() != 16) {
        return false;
    }

    std::uint64_t value = 0;
    for (const char character : text) {
        std::uint64_t digit = 0;
        if (character >= '0' && character <= '9') {
            digit = static_cast<std::uint64_t>(character - '0');
        } else if (character >= 'a' && character <= 'f') {
            digit = static_cast<std::uint64_t>(character - 'a') + 10U;
        } else if (character >= 'A' && character <= 'F') {
            digit = static_cast<std::uint64_t>(character - 'A') + 10U;
        } else {
            return false;
        }
        value = (value << 4U) | digit;
    }

    out = value;
    return true;
}

[[nodiscard]] bool parse_number(std::string_view text, const std::uint32_t limit,
    std::uint32_t& out) noexcept {
    std::uint64_t base = 10;
    if (text.size() > 2 && text[0] == '0' && (text[1] == 'x' || text[1] == 'X')) {
        base = 16;
        text.remove_prefix(2);
    }
    if (text.empty()) {
        return false;
    }

    std::uint64_t value = 0;
    for (const char character : text) {
        std::uint64_t digit = 0;
        if (character >= '0' && character <= '9') {
            digit = static_cast<std::uint64_t>(character - '0');
        } else if (base == 16 && character >= 'a' && character <= 'f') {
            digit = static_cast<std::uint64_t>(character - 'a') + 10U;
        } else if (base == 16 && character >= 'A' && character <= 'F') {
            digit = static_cast<std::uint64_t>(character - 'A') + 10U;
        } else {
            return false;
        }

        value = (value * base) + digit;
        if (value > limit) {
            return false;
        }
    }

    out = static_cast<std::uint32_t>(value);
    return true;
}

[[nodiscard]] bool parse_boolean(const std::string_view text, bool& out) noexcept {
    if (text == "true" || text == "yes" || text == "1") {
        out = true;
        return true;
    }
    if (text == "false" || text == "no" || text == "0") {
        out = false;
        return true;
    }
    return false;
}

[[nodiscard]] Section section_for(const std::string_view name) noexcept {
    if (name == "title") {
        return Section::title;
    }
    if (name == "builds") {
        return Section::builds;
    }
    if (name == "presentation") {
        return Section::presentation;
    }
    if (name == "lsfg") {
        return Section::settings;
    }
    if (name == "upscale") {
        return Section::upscale;
    }
    return Section::ignored;
}

struct Seen {
    bool name{};
    bool title_id{};
    bool supported{};
};

[[nodiscard]] ErrorCode apply_title(
    const std::string_view key, const std::string_view value, Profile& out, Seen& seen) noexcept {
    if (key == "name") {
        if (seen.name) {
            return ErrorCode::invalid_argument;
        }
        seen.name = true;
        const std::size_t size = std::min(value.size(), name_capacity - 1);
        std::memcpy(out.name.data(), value.data(), size);
        out.name_size = static_cast<std::uint8_t>(size);
        return ErrorCode::ok;
    }
    if (key == "title_id") {
        if (seen.title_id || !parse_hex_id(value, out.title_id)) {
            return ErrorCode::invalid_argument;
        }
        seen.title_id = true;
        return ErrorCode::ok;
    }
    if (key == "supported") {
        if (seen.supported || !parse_boolean(value, out.supported)) {
            return ErrorCode::invalid_argument;
        }
        seen.supported = true;
        return ErrorCode::ok;
    }
    return ErrorCode::ok;
}

[[nodiscard]] ErrorCode apply_build(
    const std::string_view key, const std::string_view value, Profile& out) noexcept {
    if (key.empty() || key.size() > version_capacity) {
        return ErrorCode::invalid_argument;
    }

    std::uint64_t build_id = 0;
    if (!parse_hex_id(value, build_id)) {
        return ErrorCode::invalid_argument;
    }

    for (std::size_t index = 0; index < out.build_count; ++index) {
        const BuildEntry& entry = out.builds[index];
        if (entry.version_view() == key || entry.build_id == build_id) {
            return ErrorCode::invalid_argument;
        }
    }

    if (out.build_count >= max_builds) {
        return ErrorCode::invalid_argument;
    }

    BuildEntry& entry = out.builds[out.build_count];
    std::memcpy(entry.version.data(), key.data(), key.size());
    entry.version_size = static_cast<std::uint8_t>(key.size());
    entry.build_id = build_id;
    ++out.build_count;
    return ErrorCode::ok;
}

[[nodiscard]] ErrorCode apply_presentation(
    const std::string_view key, const std::string_view value, Presentation& out) noexcept {
    std::uint32_t number = 0;

    if (key == "present_interval" || key == "swapchain_buffers") {
        if (!parse_number(value, 0xffU, number)) {
            return ErrorCode::invalid_argument;
        }
        if (key == "present_interval") {
            out.present_interval = static_cast<std::uint8_t>(number);
        } else {
            out.swapchain_buffers = static_cast<std::uint8_t>(number);
        }
        return ErrorCode::ok;
    }

    if (key == "nv_memory_mb") {
        if (!parse_number(value, Presentation::max_nv_memory_mb, number)) {
            return ErrorCode::invalid_argument;
        }
        out.nv_memory_mb = static_cast<std::uint8_t>(number);
        return ErrorCode::ok;
    }

    if (key == "reserve_mb") {
        if (!parse_number(value, Presentation::max_reserve_mb, number)) {
            return ErrorCode::invalid_argument;
        }
        out.reserve_mb = static_cast<std::uint8_t>(number);
        return ErrorCode::ok;
    }

    if (key == "reserve_when") {
        if (value != "start" && value != "running") {
            return ErrorCode::invalid_argument;
        }
        out.reserve_running = value == "running";
        return ErrorCode::ok;
    }

    if (key == "ask_game") {
        return parse_boolean(value, out.ask_game) ? ErrorCode::ok : ErrorCode::invalid_argument;
    }

    if (key == "window_textures") {
        if (value == "auto") {
            out.window_textures = Presentation::window_textures_auto;
        } else if (value == "off") {
            out.window_textures = Presentation::window_textures_off;
        } else if (value == "shared") {
            out.window_textures = Presentation::window_textures_shared;
        } else if (parse_number(value, 5U, number) && number >= 3U) {
            out.window_textures = static_cast<std::uint8_t>(number);
        } else {
            return ErrorCode::invalid_argument;
        }
        return ErrorCode::ok;
    }

    if (key != "texture_format" && key != "handheld_width" && key != "handheld_height") {
        return ErrorCode::ok;
    }

    if (!parse_number(value, 0xffff'ffffU, number)) {
        return ErrorCode::invalid_argument;
    }
    if (key == "texture_format") {
        out.texture_format = number;
    } else if (key == "handheld_width") {
        out.handheld_width = number;
    } else {
        out.handheld_height = number;
    }
    return ErrorCode::ok;
}

struct Named {
    std::string_view name;
    std::uint8_t value;
};

constexpr std::array<Named, 6> mode_names{{
    {"off", static_cast<std::uint8_t>(protocol::GenerationMode::off)},
    {"x2_30", static_cast<std::uint8_t>(protocol::GenerationMode::x2_base30)},
    {"x3_30", static_cast<std::uint8_t>(protocol::GenerationMode::x3_base30)},
    {"x4_30", static_cast<std::uint8_t>(protocol::GenerationMode::x4_base30)},
    {"x2_60", static_cast<std::uint8_t>(protocol::GenerationMode::x2_base60)},
    {"auto", static_cast<std::uint8_t>(protocol::GenerationMode::automatic)},
}};

constexpr std::array<Named, 3> preset_names{{
    {"conservative", static_cast<std::uint8_t>(protocol::QualityPreset::conservative)},
    {"balanced", static_cast<std::uint8_t>(protocol::QualityPreset::balanced)},
    {"performance", static_cast<std::uint8_t>(protocol::QualityPreset::performance)},
}};

constexpr std::array<Named, 3> upscale_names{{
    {"off", static_cast<std::uint8_t>(protocol::UpscaleMode::off)},
    {"auto", static_cast<std::uint8_t>(protocol::UpscaleMode::automatic)},
    {"always", static_cast<std::uint8_t>(protocol::UpscaleMode::always)},
}};

constexpr std::array<Named, 3> filter_names{{
    {"mako", static_cast<std::uint8_t>(protocol::UpscaleFilter::mako)},
    {"fsr1", static_cast<std::uint8_t>(protocol::UpscaleFilter::fsr1)},
    {"bilinear", static_cast<std::uint8_t>(protocol::UpscaleFilter::bilinear)},
}};

constexpr std::array<Named, 3> antialiasing_names{{
    {"off", static_cast<std::uint8_t>(protocol::Antialiasing::off)},
    {"fxaa", static_cast<std::uint8_t>(protocol::Antialiasing::fxaa)},
    {"smaa", static_cast<std::uint8_t>(protocol::Antialiasing::smaa)},
}};

struct OptimizationName {
    std::string_view key;
    protocol::Optimization bit;
};

constexpr std::array<OptimizationName, 26> optimization_names{{
    {"opt_waves", protocol::opt_waves},
    {"opt_direct_out", protocol::opt_direct_out},
    {"opt_real_from_history", protocol::opt_real_from_history},
    {"opt_scale_at_present", protocol::opt_scale_at_present},
    {"opt_draw_into_history", protocol::opt_draw_into_history},
    {"opt_draw_into_slot", protocol::opt_draw_into_slot},
    {"opt_blit_copies", protocol::opt_blit_copies},
    {"opt_skip_l2_flush", protocol::opt_skip_l2_flush},
    {"opt_one_closing_barrier", protocol::opt_one_closing_barrier},
    {"opt_one_flush", protocol::opt_one_flush},
    {"opt_present_light_barrier", protocol::opt_present_light_barrier},
    {"opt_sampler_base_level", protocol::opt_sampler_base_level},
    {"opt_skip_unshown", protocol::opt_skip_unshown},
    {"opt_profile_passes", protocol::opt_profile_passes},
    {"opt_mako_direct", protocol::opt_mako_direct},
    {"opt_mako_direct_bgr", protocol::opt_mako_direct_bgr},
    {"opt_one_frame", protocol::opt_one_frame},
    {"opt_scale_once", protocol::opt_scale_once},
    {"opt_two_frames", protocol::opt_two_frames},
    {"opt_early_start", protocol::opt_early_start},
    {"opt_start_at_once", protocol::opt_start_at_once},
    {"opt_light", protocol::opt_light},
    {"opt_recorded", protocol::opt_recorded},
    {"opt_agree", protocol::opt_agree},
    {"opt_compute_wait", protocol::opt_compute_wait},
    {"opt_few_copies", protocol::opt_few_copies},
}};

template <std::size_t N>
[[nodiscard]] bool parse_named(const std::string_view text, const std::array<Named, N>& names, std::uint8_t& out) noexcept {
    for (const Named& entry : names) {
        if (entry.name == text) {
            out = entry.value;
            return true;
        }
    }
    return false;
}

template <std::size_t N>
[[nodiscard]] std::string_view name_of(const std::uint8_t value, const std::array<Named, N>& names) noexcept {
    for (const Named& entry : names) {
        if (entry.value == value) {
            return entry.name;
        }
    }
    return names[0].name;
}

template <typename Enum, std::size_t N>
[[nodiscard]] ErrorCode set_named(const std::string_view value, const std::array<Named, N>& names, Enum& out) noexcept {
    std::uint8_t parsed = 0;
    if (!parse_named(value, names, parsed)) {
        return ErrorCode::invalid_argument;
    }
    out = static_cast<Enum>(parsed);
    return ErrorCode::ok;
}

template <typename Number>
[[nodiscard]] ErrorCode set_number(const std::string_view value, const std::uint32_t limit, Number& out) noexcept {
    std::uint32_t number = 0;
    if (!parse_number(value, limit, number)) {
        return ErrorCode::invalid_argument;
    }
    out = static_cast<Number>(number);
    return ErrorCode::ok;
}

[[nodiscard]] ErrorCode set_flag(const std::string_view value, std::uint8_t& out) noexcept {
    bool flag = false;
    if (!parse_boolean(value, flag)) {
        return ErrorCode::invalid_argument;
    }
    out = flag ? 1 : 0;
    return ErrorCode::ok;
}

[[nodiscard]] ErrorCode apply_settings(
    const std::string_view key, const std::string_view value, protocol::ControlBlock& out) noexcept {
    if (key == "enabled") {
        return set_flag(value, out.enabled);
    }
    if (key == "mode") {
        return set_named(value, mode_names, out.mode);
    }
    if (key == "preset") {
        return set_named(value, preset_names, out.preset);
    }
    if (key == "flow") {
        return set_number(value, 4, out.flow_denominator);
    }
    if (key == "low_latency") {
        return set_flag(value, out.low_latency);
    }
    if (key == "docked_refresh") {
        return set_number(value, 120, out.docked_refresh_hz);
    }
    // x2's steady pace, on unless the profile says false (pace_as_ready).
    if (key == "steady_pace") {
        bool on = false;
        if (!parse_boolean(value, on)) {
            return ErrorCode::invalid_argument;
        }
        out.pace_as_ready = on ? 0 : 1;
        return ErrorCode::ok;
    }
    if (key == "antialiasing") {
        return set_named(value, antialiasing_names, out.antialiasing);
    }
    if (key == "height_docked") {
        return set_number(value, 1080, out.height_docked);
    }
    if (key == "height_handheld") {
        return set_number(value, 1080, out.height_handheld);
    }
    if (key == "max_height") {
        return set_number(value, 1080, out.max_height);
    }
    // The memory bar: 0 for none.
    if (key == "memory_mb") {
        std::uint32_t number = 0;
        if (!parse_number(value, protocol::max_memory_mb, number)
            || (number != 0 && number < protocol::min_memory_mb)) {
            return ErrorCode::invalid_argument;
        }
        out.memory_mb = static_cast<std::uint16_t>(number);
        return ErrorCode::ok;
    }
    if (key == "max_generation_time_us") {
        return set_number(value, 1'000'000, out.max_generation_time_us);
    }
    if (key == "fps_target") {
        return set_number(value, 120, out.fps_target);
    }
    if (key == "display_sync") {
        return set_flag(value, out.display_sync);
    }
    if (key == "profile_period") {
        return set_number(value, 3600, out.profile_period_s);
    }
    if (key == "check_period") {
        return set_number(value, 3600, out.check_period_s);
    }
    for (const OptimizationName& entry : optimization_names) {
        if (key == entry.key) {
            bool on = false;
            if (!parse_boolean(value, on)) {
                return ErrorCode::invalid_argument;
            }
            const auto bit = static_cast<std::uint32_t>(entry.bit);
            out.optimizations = on ? (out.optimizations | bit) : (out.optimizations & ~bit);
            return ErrorCode::ok;
        }
    }
    return ErrorCode::ok;
}

[[nodiscard]] ErrorCode apply_upscale(
    const std::string_view key, const std::string_view value, protocol::ControlBlock& out) noexcept {
    const bool docked = key.ends_with("_docked") || key == "docked";
    const bool handheld = key.ends_with("_handheld") || key == "handheld";
    if (!docked && !handheld) {
        return ErrorCode::ok;
    }
    protocol::UpscaleSettings& settings = docked ? out.upscale_docked : out.upscale_handheld;
    const std::string_view name = key.substr(0, key.find('_'));
    if (key == "docked" || key == "handheld") {
        return set_named(value, upscale_names, settings.mode);
    }
    if (name == "filter") {
        return set_named(value, filter_names, settings.filter);
    }
    if (name == "sharpness") {
        return set_number(value, 1000, settings.sharpness_milli);
    }
    if (name == "flat") {
        return set_number(value, 1000, settings.flat_milli);
    }
    if (name == "fp16") {
        return set_flag(value, settings.fp16);
    }
    if (name == "edges") {
        return set_flag(value, settings.smooth_edges);
    }
    return ErrorCode::ok;
}

class Writer {
public:
    Writer(char* const out, const std::size_t capacity) noexcept : out_(out), capacity_(capacity) {}

    void text(const std::string_view value) noexcept {
        for (const char character : value) {
            if (out_ != nullptr && size_ + 1 < capacity_) {
                out_[size_] = character;
            }
            ++size_;
        }
    }

    void number(std::uint32_t value) noexcept {
        std::array<char, 10> digits{};
        std::size_t count = 0;
        do {
            digits[count++] = static_cast<char>('0' + value % 10U);
            value /= 10U;
        } while (value != 0 && count < digits.size());
        while (count != 0) {
            text({&digits[--count], 1});
        }
    }

    void line(const std::string_view key, const std::string_view value) noexcept {
        text(key);
        text(" = ");
        text(value);
        text("\n");
    }

    void line(const std::string_view key, const std::uint32_t value) noexcept {
        text(key);
        text(" = ");
        number(value);
        text("\n");
    }

    [[nodiscard]] std::size_t finish() noexcept {
        if (out_ != nullptr && capacity_ != 0) {
            out_[std::min(size_, capacity_ - 1)] = '\0';
        }
        return size_;
    }

private:
    char* out_;
    std::size_t capacity_;
    std::size_t size_{};
};

} // namespace

std::size_t write_settings(const protocol::ControlBlock& settings, char* const out, const std::size_t capacity) noexcept {
    Writer writer(out, capacity);
    const auto flag = [](const std::uint8_t value) noexcept { return value != 0 ? std::string_view{"true"} : std::string_view{"false"}; };
    writer.text("[lsfg]\n");
    writer.line("enabled", flag(settings.enabled));
    writer.line("mode", name_of(static_cast<std::uint8_t>(settings.mode), mode_names));
    writer.line("preset", name_of(static_cast<std::uint8_t>(settings.preset), preset_names));
    writer.line("flow", settings.flow_denominator);
    writer.line("low_latency", flag(settings.low_latency));
    writer.line("docked_refresh", settings.docked_refresh_hz);
    writer.line("steady_pace", flag(settings.pace_as_ready == 0 ? 1 : 0));
    writer.line("antialiasing", name_of(static_cast<std::uint8_t>(settings.antialiasing), antialiasing_names));
    writer.line("height_docked", settings.height_docked);
    writer.line("height_handheld", settings.height_handheld);
    writer.line("max_height", settings.max_height);
    writer.line("memory_mb", settings.memory_mb);
    writer.line("max_generation_time_us", settings.max_generation_time_us);
    for (const OptimizationName& entry : optimization_names) {
        writer.line(entry.key, flag((settings.optimizations & static_cast<std::uint32_t>(entry.bit)) != 0 ? 1 : 0));
    }
    writer.text("\n[upscale]\n");
    const auto upscale = [&writer, &flag](const std::string_view suffix, const protocol::UpscaleSettings& value) {
        std::array<char, 32> key{};
        const auto join = [&key, suffix](const std::string_view name) noexcept {
            const std::size_t size = std::min(name.size() + suffix.size(), key.size());
            std::memcpy(key.data(), name.data(), name.size());
            std::memcpy(key.data() + name.size(), suffix.data(), size - name.size());
            return std::string_view{key.data(), size};
        };
        writer.line(suffix.substr(1), name_of(static_cast<std::uint8_t>(value.mode), upscale_names));
        writer.line(join("filter"), name_of(static_cast<std::uint8_t>(value.filter), filter_names));
        writer.line(join("sharpness"), value.sharpness_milli);
        writer.line(join("flat"), value.flat_milli);
        writer.line(join("fp16"), flag(value.fp16));
        writer.line(join("edges"), flag(value.smooth_edges));
    };
    upscale("_docked", settings.upscale_docked);
    upscale("_handheld", settings.upscale_handheld);
    return writer.finish();
}

const BuildEntry* Profile::find_build(const std::uint64_t build_id) const noexcept {
    for (std::size_t index = 0; index < build_count; ++index) {
        if (builds[index].build_id == build_id) {
            return &builds[index];
        }
    }
    return nullptr;
}

ErrorCode parse(const std::string_view text, Profile& out) noexcept {
    if (text.size() > max_text_size) {
        return ErrorCode::invalid_argument;
    }

    out = Profile{};

    Section section = Section::none;
    Seen seen{};

    std::size_t offset = 0;
    while (offset <= text.size()) {
        const std::size_t end = std::min(text.find('\n', offset), text.size());
        const std::string_view line = trim(text.substr(offset, end - offset));
        offset = end + 1;

        if (line.empty() || line.front() == ';' || line.front() == '#') {
            continue;
        }

        if (line.front() == '[') {
            if (line.back() != ']') {
                return ErrorCode::invalid_argument;
            }
            section = section_for(trim(line.substr(1, line.size() - 2)));
            continue;
        }

        const std::size_t separator = line.find('=');
        if (separator == std::string_view::npos) {
            return ErrorCode::invalid_argument;
        }

        const std::string_view key = trim(line.substr(0, separator));
        const std::string_view value = trim(line.substr(separator + 1));
        if (key.empty()) {
            return ErrorCode::invalid_argument;
        }

        ErrorCode result = ErrorCode::ok;
        switch (section) {
        case Section::title:
            result = apply_title(key, value, out, seen);
            break;
        case Section::builds:
            result = apply_build(key, value, out);
            break;
        case Section::presentation:
            result = apply_presentation(key, value, out.presentation);
            break;
        case Section::settings:
            out.has_settings = true;
            result = apply_settings(key, value, out.settings);
            break;
        case Section::upscale:
            out.has_settings = true;
            result = apply_upscale(key, value, out.settings);
            break;
        case Section::none:
            result = ErrorCode::invalid_argument;
            break;
        case Section::ignored:
            break;
        }

        if (!succeeded(result)) {
            return result;
        }
    }

    if (!seen.title_id) {
        return ErrorCode::invalid_argument;
    }
    if (out.has_settings) {
        out.settings.abi_version = protocol::abi_version;
        out.settings.struct_size = sizeof(protocol::ControlBlock);
        return protocol::validate(out.settings);
    }
    return ErrorCode::ok;
}

ErrorCode check(const Profile& profile, const std::uint64_t title_id,
    const std::uint64_t build_id, const Targeting targeting) noexcept {
    if (profile.title_id == 0 || profile.title_id != title_id) {
        return ErrorCode::title_not_allowed;
    }
    if (targeting == Targeting::strict && profile.find_build(build_id) == nullptr) {
        return ErrorCode::build_not_allowed;
    }
    return ErrorCode::ok;
}

bool path_for(const std::string_view root, const std::uint64_t title_id,
    std::array<char, 128>& out) noexcept {
    constexpr std::string_view leaf = "/profile.ini";
    std::array<char, 17> identifier{};
    format_id(title_id, identifier);

    const std::size_t size = root.size() + 1U + 16U + leaf.size();
    if (size + 1U > out.size()) {
        return false;
    }

    char* cursor = out.data();
    std::memcpy(cursor, root.data(), root.size());
    cursor += root.size();
    *cursor++ = '/';
    std::memcpy(cursor, identifier.data(), 16);
    cursor += 16;
    std::memcpy(cursor, leaf.data(), leaf.size());
    cursor += leaf.size();
    *cursor = '\0';
    return true;
}

void format_id(const std::uint64_t value, std::array<char, 17>& out) noexcept {
    constexpr std::string_view digits = "0123456789ABCDEF";
    for (std::size_t index = 0; index < 16; ++index) {
        const auto shift = static_cast<std::uint64_t>(60U - (index * 4U));
        out[index] = digits[static_cast<std::size_t>((value >> shift) & 0xfU)];
    }
    out[16] = '\0';
}

std::size_t with_reserve(const std::string_view existing, const std::uint64_t title_id, const std::uint32_t reserve_mb,
    const bool while_running, char* const out, const std::size_t capacity) noexcept {
    std::size_t size = 0;
    const auto append = [&](const std::string_view text) noexcept {
        if (size + text.size() > capacity) {
            size = capacity;
            return;
        }
        std::memcpy(out + size, text.data(), text.size());
        size += text.size();
    };
    std::array<char, 64> keys{};
    const int keys_size = std::snprintf(keys.data(), keys.size(), "reserve_mb = %u\n%s",
        static_cast<unsigned>(reserve_mb), while_running ? "reserve_when = running\n" : "");
    if (keys_size <= 0) {
        return capacity;
    }
    const std::string_view key_lines{keys.data(), static_cast<std::size_t>(keys_size)};
    const auto is_key = [](const std::string_view line, const std::string_view key) noexcept {
        if (!line.starts_with(key)) {
            return false;
        }
        const std::string_view after = line.substr(key.size());
        return !after.empty() && (after.front() == ' ' || after.front() == '\t' || after.front() == '=');
    };

    if (existing.empty()) {
        std::array<char, 64> head{};
        const int written = std::snprintf(head.data(), head.size(), "[title]\ntitle_id = %016llX\n",
            static_cast<unsigned long long>(title_id));
        if (written <= 0) {
            return capacity;
        }
        append(std::string_view{head.data(), static_cast<std::size_t>(written)});
    }

    bool in_presentation = false;
    bool placed = reserve_mb == 0;
    std::string_view rest = existing;
    while (!rest.empty() && size < capacity) {
        const std::size_t end = rest.find('\n');
        const std::string_view line = end == std::string_view::npos ? rest : rest.substr(0, end + 1);
        rest.remove_prefix(line.size());
        std::string_view trimmed = line;
        while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t')) {
            trimmed.remove_prefix(1);
        }
        if (!trimmed.empty() && trimmed.front() == '[') {
            in_presentation = trimmed.starts_with("[presentation]");
        } else if (in_presentation && (is_key(trimmed, "reserve_mb") || is_key(trimmed, "reserve_when"))) {
            continue;  // the old values
        }
        append(line);
        if (end == std::string_view::npos) {
            append("\n");
        }
        // Right below the section's name.
        if (in_presentation && !placed && !trimmed.empty() && trimmed.front() == '[') {
            append(key_lines);
            placed = true;
        }
    }
    if (!placed) {
        if (size != 0 && out[size - 1] != '\n') {
            append("\n");
        }
        append("\n[presentation]\n");
        append(key_lines);
    }
    return size >= capacity ? capacity : size;
}

std::size_t merge_settings(const std::string_view existing, const std::uint64_t title_id,
    const protocol::ControlBlock& settings, char* const out, const std::size_t capacity) noexcept {
    std::size_t size = 0;
    const auto append = [&](const std::string_view text) noexcept {
        if (size + text.size() > capacity) {
            size = capacity;
            return;
        }
        std::memcpy(out + size, text.data(), text.size());
        size += text.size();
    };

    if (existing.empty()) {
        std::array<char, 64> head{};
        const int written = std::snprintf(head.data(), head.size(), "[title]\ntitle_id = %016llX\n",
            static_cast<unsigned long long>(title_id));
        if (written <= 0) {
            return capacity;
        }
        append(std::string_view{head.data(), static_cast<std::size_t>(written)});
    }

    bool skipping = false;
    std::string_view rest = existing;
    while (!rest.empty() && size < capacity) {
        const std::size_t end = rest.find('\n');
        const std::string_view line = end == std::string_view::npos ? rest : rest.substr(0, end + 1);
        rest.remove_prefix(line.size());
        std::string_view trimmed = line;
        while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t')) {
            trimmed.remove_prefix(1);
        }
        if (!trimmed.empty() && trimmed.front() == '[') {
            skipping = trimmed.starts_with("[lsfg]") || trimmed.starts_with("[upscale]");
        }
        if (!skipping) {
            append(line);
            if (end == std::string_view::npos) {
                append("\n");
            }
        }
    }
    if (size >= capacity) {
        return capacity;
    }
    // One empty line before the settings, not one more each time.
    while (size != 0 && (out[size - 1] == '\n' || out[size - 1] == '\r')) {
        --size;
    }
    if (size != 0) {
        append("\n\n");
    }
    if (size >= capacity) {
        return capacity;
    }
    const std::size_t body = write_settings(settings, out + size, capacity - size);
    if (body >= capacity - size) {
        return capacity;
    }
    return size + body;
}

} // namespace lsfg::profile
