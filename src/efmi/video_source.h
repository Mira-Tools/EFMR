#pragma once
#include <cstdint>
#include <filesystem>
#include <optional>

namespace ef {
// What a script says about a video texture. The pictures are made where
// the other images are (compute/video_images.cpp). Render thread only.
struct VideoSource {
    std::filesystem::path file;
    bool loop=true;
    std::optional<double> time; // seconds, from the script once per frame
    double clock{};             // its own otherwise, while something shows it
    std::uint32_t width{},height{},mips{}; // once the file is open
};
}
