#pragma once
#include "resources.h"
#include "binary_file.h"

namespace ef {
struct ImageFile {
    u32 width{},height{},mips=1,dxgi{};
    // A cube counts its six faces. Each layer stores its whole mip chain.
    u32 layers=1;
    bool cube{};
    BinaryFile dds;
};
using PixelDestination=std::function<std::span<unsigned char>(size_t)>;
// Leave the stream at the first DDS mip. WIC decodes RGBA only when
// requested. Both paths report the same format to scripts and uploads.
bool open_image(const std::filesystem::path &file,ImageFile &info,const PixelDestination &pixels={});
}
