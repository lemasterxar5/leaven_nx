// Copyright 2026 leaven_nx contributors
// SPDX-License-Identifier: GPL-3.0-or-later

// As much of GLSL as the upscaler's compute shaders use, so the tests compile
// the shaders themselves as C++ (cmake/LsfgShaderExpand.cmake with CPLUSPLUS)
// and run what the plugin runs. Literals without a suffix are double here: a
// sum may differ from the GPU's in its last bits.
//
// An invocation is a coroutine (Lane). A group's 32 take turns, each until its
// next barrier or vote, in another order every time: what depends on that
// order comes out different.
#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <random>
#include <type_traits>
#include <utility>
#include <vector>

namespace glsl {

using uint = std::uint32_t;

template<typename A>
concept Scalar = std::is_arithmetic_v<A>;

template<typename T>
struct v2 {
    using type = T;
    static constexpr std::size_t size = 2;
    T x{};
    T y{};
    v2() = default;
    explicit v2(const Scalar auto v) : x(static_cast<T>(v)), y(x) {}
    v2(const Scalar auto vx, const Scalar auto vy) : x(static_cast<T>(vx)), y(static_cast<T>(vy)) {}
    template<typename U>
    explicit v2(const v2<U>& v) : v2(v.x, v.y) {}
    T& operator[](const std::size_t i) { return i == 0 ? x : y; }
    const T& operator[](const std::size_t i) const { return i == 0 ? x : y; }
};
template<typename T>
struct v3 {
    using type = T;
    static constexpr std::size_t size = 3;
    union {
        T x{};
        T r;
    };
    union {
        T y{};
        T g;
    };
    union {
        T z{};
        T b;
    };
    v3() = default;
    explicit v3(const Scalar auto v) : x(static_cast<T>(v)), y(x), z(x) {}
    v3(const Scalar auto vx, const Scalar auto vy, const Scalar auto vz)
        : x(static_cast<T>(vx)), y(static_cast<T>(vy)), z(static_cast<T>(vz)) {}
    T& operator[](const std::size_t i) { return i == 0 ? x : i == 1 ? y : z; }
    const T& operator[](const std::size_t i) const { return i == 0 ? x : i == 1 ? y : z; }
    [[nodiscard]] v2<T> yz() const { return {y, z}; }
};
template<typename T>
struct v4 {
    using type = T;
    static constexpr std::size_t size = 4;
    T x{};
    T y{};
    T z{};
    union {
        T w{};
        T a;
    };
    v4() = default;
    explicit v4(const Scalar auto v) : x(static_cast<T>(v)), y(x), z(x), w(x) {}
    v4(const Scalar auto vx, const Scalar auto vy, const Scalar auto vz, const Scalar auto vw)
        : x(static_cast<T>(vx)), y(static_cast<T>(vy)), z(static_cast<T>(vz)), w(static_cast<T>(vw)) {}
    v4(const v3<T>& v, const Scalar auto vw) : v4(v.x, v.y, v.z, vw) {}
    T& operator[](const std::size_t i) { return i == 0 ? x : i == 1 ? y : i == 2 ? z : w; }
    const T& operator[](const std::size_t i) const { return i == 0 ? x : i == 1 ? y : i == 2 ? z : w; }
    [[nodiscard]] v3<T> rgb() const { return {x, y, z}; }
    [[nodiscard]] v2<T> yz() const { return {y, z}; }
    [[nodiscard]] v4 wzyx() const { return {w, z, y, x}; }
    [[nodiscard]] v4 bgra() const { return {z, y, x, w}; }
};
using vec2 = v2<float>;
using vec3 = v3<float>;
using vec4 = v4<float>;
using ivec2 = v2<int>;
using ivec3 = v3<int>;
using ivec4 = v4<int>;
using uvec2 = v2<uint>;
using uvec3 = v3<uint>;
using bvec2 = v2<bool>;

template<typename V>
concept Vector = requires { V::size; };

// f of each component of the arguments; a scalar goes with all of them.
template<typename V>
auto part(const V& v, const std::size_t i) {
    if constexpr (Vector<V>) {
        return v[i];
    } else {
        return v;
    }
}
template<Vector R, typename F, typename... A>
R each(const F& f, const A&... a) {
    R r;
    for (std::size_t i = 0; i < R::size; ++i) {
        r[i] = static_cast<typename R::type>(f(part(a, i)...));
    }
    return r;
}
template<typename A, typename B>
struct Wider {
    using type = A;
};
template<Scalar A, Vector B>
struct Wider<A, B> {
    using type = B;
};
template<typename A, typename B>
using wider = typename Wider<A, B>::type;
template<typename A, typename B>
concept OneVector = (Vector<A> && Vector<B>) || (Vector<A> && Scalar<B>) || (Scalar<A> && Vector<B>);

#define LSFG_GLSL_OPERATOR(op) \
    template<typename A, typename B> \
        requires OneVector<A, B> \
    auto operator op(const A& a, const B& b) { \
        return each<wider<A, B>>([](const auto p, const auto q) { return p op q; }, a, b); \
    } \
    template<Vector A, typename B> \
    A& operator op##=(A& a, const B& b) { \
        return a = a op b; \
    }
LSFG_GLSL_OPERATOR(+)
LSFG_GLSL_OPERATOR(-)
LSFG_GLSL_OPERATOR(*)
LSFG_GLSL_OPERATOR(/)
#undef LSFG_GLSL_OPERATOR

template<Vector A>
A operator-(const A& a) {
    return each<A>([](const auto p) { return -p; }, a);
}

template<typename A, typename B>
auto min(const A& a, const B& b) {
    if constexpr (Scalar<A> && Scalar<B>) {
        using Common = std::common_type_t<A, B>;
        return std::min(static_cast<Common>(a), static_cast<Common>(b));
    } else {
        return each<wider<A, B>>([](const auto p, const auto q) { return min(p, q); }, a, b);
    }
}
template<typename A, typename B>
auto max(const A& a, const B& b) {
    if constexpr (Scalar<A> && Scalar<B>) {
        using Common = std::common_type_t<A, B>;
        return std::max(static_cast<Common>(a), static_cast<Common>(b));
    } else {
        return each<wider<A, B>>([](const auto p, const auto q) { return max(p, q); }, a, b);
    }
}
template<typename V, typename A, typename B>
auto clamp(const V& v, const A& low, const B& high) {
    return min(max(v, low), high);
}
template<typename A>
A abs(const A& a) {
    if constexpr (Vector<A>) {
        return each<A>([](const auto p) { return std::abs(p); }, a);
    } else {
        return std::abs(a);
    }
}
template<typename A>
A floor(const A& a) {
    if constexpr (Vector<A>) {
        return each<A>([](const auto p) { return std::floor(p); }, a);
    } else {
        return std::floor(a);
    }
}
template<Scalar A>
auto ceil(const A a) {
    return std::ceil(a);
}
template<Scalar A>
auto sqrt(const A a) {
    return std::sqrt(a);
}
inline double inversesqrt(const double a) { return 1.0 / std::sqrt(a); }
inline double smoothstep(const double e0, const double e1, const double x) {
    const double t = std::clamp((x - e0) / (e1 - e0), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}
template<typename A>
auto mix(const A& a, const A& b, const double t) {
    if constexpr (Vector<A>) {
        return each<A>([t](const double p, const double q) { return p + (q - p) * t; }, a, b);
    } else {
        return static_cast<double>(a) + (static_cast<double>(b) - static_cast<double>(a)) * t;
    }
}
template<Vector V>
float dot(const V& a, const V& b) {
    float sum = 0.0F;
    for (std::size_t i = 0; i < V::size; ++i) {
        sum += a[i] * b[i];
    }
    return sum;
}
inline bvec2 greaterThanEqual(const vec2& a, const vec2& b) { return {a.x >= b.x, a.y >= b.y}; }

inline uint floatBitsToUint(const double v) { return std::bit_cast<uint>(static_cast<float>(v)); }
inline float uintBitsToFloat(const uint v) { return std::bit_cast<float>(v); }
inline uvec2 floatBitsToUint(const vec2& v) { return {floatBitsToUint(v.x), floatBitsToUint(v.y)}; }
inline vec2 uintBitsToFloat(const uvec2& v) { return {uintBitsToFloat(v.x), uintBitsToFloat(v.y)}; }
inline int bitCount(const uint v) { return std::popcount(v); }
inline int findMSB(const uint v) { return 31 - std::countl_zero(v); }
inline uint packSnorm2x16(const vec2& v) {
    const auto half = [](const float f) {
        return static_cast<uint>(static_cast<std::int16_t>(std::nearbyint(std::clamp(f, -1.0F, 1.0F) * 32767.0F))) & 0xFFFFU;
    };
    return half(v.x) | half(v.y) << 16U;
}
inline vec2 unpackSnorm2x16(const uint v) {
    const auto half = [](const uint bits) {
        return std::max(static_cast<float>(static_cast<std::int16_t>(bits & 0xFFFFU)) / 32767.0F, -1.0F);
    };
    return {half(v), half(v >> 16U)};
}

// A texture as the game's window: what lies past it repeats its border.
struct sampler2D {
    int width{};
    int height{};
    const vec4* texels{};
    [[nodiscard]] vec4 at(const int x, const int y) const {
        return texels[std::clamp(y, 0, height - 1) * width + std::clamp(x, 0, width - 1)];
    }
};
inline vec4 texelFetch(const sampler2D& from, const ivec2& at, int) {
    return from.at(at.x, at.y);
}
// Bilinear, as the GPU's sampler but with all of the fraction's bits.
inline vec4 textureLod(const sampler2D& from, const vec2& at, double) {
    const double x = static_cast<double>(at.x) * from.width - 0.5;
    const double y = static_cast<double>(at.y) * from.height - 0.5;
    const int left = static_cast<int>(std::floor(x));
    const int top = static_cast<int>(std::floor(y));
    return mix(mix(from.at(left, top), from.at(left + 1, top), x - left),
        mix(from.at(left, top + 1), from.at(left + 1, top + 1), x - left), y - top);
}

// An output: what each pixel got last, and how.
struct Target {
    int width{};
    int height{};
    std::vector<vec4> pixels;
    std::vector<int> stores;  // to each, by this dispatch
    int outside{};            // stores past it
    int changed{};            // to a pixel that had another value from this dispatch
    Target(const int w, const int h)
        : width(w), height(h), pixels(static_cast<std::size_t>(w) * static_cast<std::size_t>(h)), stores(pixels.size()) {}
};
struct image2D {
    Target* to{};
};
inline void imageStore(const image2D& image, const ivec2& at, const vec4& v) {
    Target& to = *image.to;
    if (at.x < 0 || at.y < 0 || at.x >= to.width || at.y >= to.height) {
        ++to.outside;
        return;
    }
    const auto i = static_cast<std::size_t>(at.y) * static_cast<std::size_t>(to.width) + static_cast<std::size_t>(at.x);
    const vec4& had = to.pixels[i];
    if (to.stores[i]++ > 0 && (had.x != v.x || had.y != v.y || had.z != v.z)) {
        ++to.changed;
    }
    to.pixels[i] = v;
}

inline uvec3 gl_WorkGroupID;
inline uvec3 gl_LocalInvocationID;
inline uvec3 gl_GlobalInvocationID;
// A group's shared array, or the storage buffer between the two passes.
inline bool past_the_end = false;  // some index was
template<typename T, std::size_t N>
struct Shared {
    std::array<T, N> cells{};
    T& operator[](const std::size_t i) {
        past_the_end = past_the_end || i >= N;
        return cells[i < N ? i : 0];
    }
};
struct Buffer {
    std::vector<uint> words;
    uint& operator[](const std::size_t i) {
        static uint nowhere;
        past_the_end = past_the_end || i >= words.size();
        return i < words.size() ? words[i] : nowhere;
    }
};
inline Buffer marks;
// The votes of this turn, and what came out of the one before.
struct Votes {
    bool any = false;
    bool all = true;
};
inline Votes votes_now;
inline Votes votes_before;

inline uint atomicAdd(uint& to, const uint more) {
    return std::exchange(to, to + more);
}

struct Lane {
    struct promise_type {
        std::exception_ptr failure;
        Lane get_return_object() { return Lane{std::coroutine_handle<promise_type>::from_promise(*this)}; }
        std::suspend_always initial_suspend() noexcept { return {}; }
        std::suspend_always final_suspend() noexcept { return {}; }
        void return_void() {}
        void unhandled_exception() { failure = std::current_exception(); }
    };
    std::coroutine_handle<promise_type> handle;
};
using Start = std::suspend_never;
using Barrier = std::suspend_always;
struct Vote {
    [[nodiscard]] bool await_ready() const noexcept { return false; }
    void await_suspend(std::coroutine_handle<>) const noexcept {}
};
struct Vote_any : Vote {
    explicit Vote_any(const bool v) { votes_now.any = votes_now.any || v; }
    [[nodiscard]] bool await_resume() const noexcept { return votes_before.any; }
};
struct Vote_all : Vote {
    explicit Vote_all(const bool v) { votes_now.all = votes_now.all && v; }
    [[nodiscard]] bool await_resume() const noexcept { return votes_before.all; }
};

// dkCmdBufDispatchCompute with groups of 32 x 1. False when an invocation
// ended while others waited for it.
inline bool dispatch(Lane (*const main_of_lane)(), const uint columns, const uint rows) {
    static std::mt19937 rng(20261231);
    bool together = true;
    for (uint group_y = 0; group_y < rows; ++group_y) {
        for (uint group_x = 0; group_x < columns; ++group_x) {
            std::array<std::coroutine_handle<Lane::promise_type>, 32> lanes{};
            std::array<uint, 32> order{};
            for (uint l = 0; l < 32U; ++l) {
                lanes[l] = main_of_lane().handle;
                order[l] = l;
            }
            for (bool going = true; going;) {
                std::shuffle(order.begin(), order.end(), rng);
                votes_before = std::exchange(votes_now, Votes{});
                std::size_t done = 0;
                for (const uint l : order) {
                    gl_WorkGroupID = {group_x, group_y, 0U};
                    gl_LocalInvocationID = {l, 0U, 0U};
                    gl_GlobalInvocationID = {group_x * 32U + l, group_y, 0U};
                    lanes[l].resume();
                    if (lanes[l].promise().failure) {
                        std::rethrow_exception(lanes[l].promise().failure);
                    }
                    done += lanes[l].done() ? 1U : 0U;
                }
                together = together && (done == 0 || done == lanes.size());
                going = done == 0;
            }
            for (const auto lane : lanes) {
                lane.destroy();
            }
        }
    }
    return together;
}

} // namespace glsl
