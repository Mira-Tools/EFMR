#pragma once
#include <algorithm>
#include <bit>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <utility>

namespace ef {
// EFMI prefers the smallest uploaded mip with both sides at least 256.
// The full image is always eligible, including for smaller textures.
inline unsigned difference_level(unsigned width,unsigned height,unsigned levels) {
    const auto size=std::min(width,height);
    return size<256 || !levels?0:std::min(levels-1,std::bit_width(size)-9u);
}

inline unsigned difference_distance(uint64_t a,uint64_t b) {
    // An all-zero signature is never a near match for a nonzero one.
    return bool(a)!=bool(b)?64u:unsigned(std::popcount(a^b));
}

// The returned pair is ordered as the linear view then its sRGB view.
// All other formats have only one interpretation.
inline std::pair<unsigned,unsigned> difference_pair(unsigned format) {
    switch (format) {
    case 28:case 29:return {28,29};
    case 71:case 72:return {71,72};
    case 74:case 75:return {74,75};
    case 77:case 78:return {77,78};
    case 87:case 91:return {87,91};
    case 88:case 93:return {88,93};
    case 98:case 99:return {98,99};
    default:return {format,0};
    }
}

std::optional<uint64_t> texture_difference(std::span<const unsigned char> level,unsigned format,
                                           unsigned width,unsigned height);
std::optional<uint64_t> file_difference(const std::filesystem::path &file,unsigned viewFormat);
} // namespace ef
