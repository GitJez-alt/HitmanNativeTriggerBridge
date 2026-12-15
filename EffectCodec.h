#pragma once
#include <array>
#include <cstdint>
#include <cstddef>

namespace bridge {
using Bytes = std::array<std::uint8_t, 120>;
using Profile = std::array<std::uint8_t, 5>;
using Config = std::array<std::uint8_t, 15>;

constexpr Profile profile(const Config& c, std::size_t i) {
    return {c[i], c[i+1], c[i+2], c[i+3], c[i+4]};
}
constexpr Bytes reset() { Bytes b{}; b[0]=3; return b; }

// Native command ABI verified against the Sony DLL and Valve's public header.
// Unused fields are not repurposed; invalid values fail closed, never clamped.
constexpr bool encode(Bytes& b, std::size_t modeOffset, const Profile& p) {
    auto [mode, start, end, strength, frequency] = p;
    if (mode == 0) return true;
    if (mode == 2) {
        if (start < 2 || start > 7 || end <= start || end > 8 || strength > 8) return false;
        b[modeOffset] = mode;
        b[modeOffset+8] = start;
        b[modeOffset+9] = end;
        b[modeOffset+10] = strength;
        return true;
    }
    if (mode == 3) {
        if (start > 9 || strength > 8) return false;
        b[modeOffset] = mode;
        b[modeOffset+8] = start;
        b[modeOffset+9] = strength;
        b[modeOffset+10] = frequency;
        return true;
    }
    return false;
}

constexpr bool command(const Config& c, bool empty, Bytes& out) {
    auto result = reset();
    if (!encode(result, 8, profile(c,10)) || !encode(result,64,profile(c,empty?5:0))) {
        out = reset();
        return false;
    }
    out = result;
    return true;
}
}
