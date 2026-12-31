#pragma once
#include "shader/shader.h"
#include "efmi/resources.h"
#include <string_view>

namespace ef {
// The view of a typed buffer. The script names the storage. HLSL selects
// the scalar interpretation of a full 32-bit texel, and between signed and
// unsigned for narrower integers. Never reinterpret a signed load as float.
inline VkFormat compute_texel_format(const Data &d,const Register &r) {
    constexpr struct {std::string_view channels;VkFormat real,uint,sint,unorm,snorm;} families[]={
        {"r32",VK_FORMAT_R32_SFLOAT,VK_FORMAT_R32_UINT,VK_FORMAT_R32_SINT},
        {"r32g32",VK_FORMAT_R32G32_SFLOAT,VK_FORMAT_R32G32_UINT,VK_FORMAT_R32G32_SINT},
        {"r32g32b32",VK_FORMAT_R32G32B32_SFLOAT,VK_FORMAT_R32G32B32_UINT,VK_FORMAT_R32G32B32_SINT},
        {"r32g32b32a32",VK_FORMAT_R32G32B32A32_SFLOAT,VK_FORMAT_R32G32B32A32_UINT,VK_FORMAT_R32G32B32A32_SINT},
        {"r16",VK_FORMAT_R16_SFLOAT,VK_FORMAT_R16_UINT,VK_FORMAT_R16_SINT,VK_FORMAT_R16_UNORM,VK_FORMAT_R16_SNORM},
        {"r16g16",VK_FORMAT_R16G16_SFLOAT,VK_FORMAT_R16G16_UINT,VK_FORMAT_R16G16_SINT,
            VK_FORMAT_R16G16_UNORM,VK_FORMAT_R16G16_SNORM},
        {"r16g16b16a16",VK_FORMAT_R16G16B16A16_SFLOAT,VK_FORMAT_R16G16B16A16_UINT,VK_FORMAT_R16G16B16A16_SINT,
            VK_FORMAT_R16G16B16A16_UNORM,VK_FORMAT_R16G16B16A16_SNORM},
        {"r8",VK_FORMAT_UNDEFINED,VK_FORMAT_R8_UINT,VK_FORMAT_R8_SINT,VK_FORMAT_R8_UNORM,VK_FORMAT_R8_SNORM},
        {"r8g8",VK_FORMAT_UNDEFINED,VK_FORMAT_R8G8_UINT,VK_FORMAT_R8G8_SINT,VK_FORMAT_R8G8_UNORM,VK_FORMAT_R8G8_SNORM},
        {"r8g8b8a8",VK_FORMAT_UNDEFINED,VK_FORMAT_R8G8B8A8_UINT,VK_FORMAT_R8G8B8A8_SINT,
            VK_FORMAT_R8G8B8A8_UNORM,VK_FORMAT_R8G8B8A8_SNORM},
        {"b8g8r8a8",VK_FORMAT_UNDEFINED,VK_FORMAT_UNDEFINED,VK_FORMAT_UNDEFINED,VK_FORMAT_B8G8R8A8_UNORM},
        {"r10g10b10a2",VK_FORMAT_UNDEFINED,VK_FORMAT_A2B10G10R10_UINT_PACK32,VK_FORMAT_UNDEFINED,
            VK_FORMAT_A2B10G10R10_UNORM_PACK32},
        {"r11g11b10",VK_FORMAT_B10G11R11_UFLOAT_PACK32}
    };
    const std::string_view name=d.format;
    const auto end=name.find('_');
    if (end==name.npos) return VK_FORMAT_UNDEFINED;
    const auto channels=name.substr(0,end),kind=name.substr(end+1);
    const bool integer=r.uintImage || r.sintImage;
    for (const auto &f:families) {
        if (f.channels!=channels) continue;
        const auto whole=r.sintImage?f.sint:f.uint;
        if (channels.starts_with("r32")) return integer?whole:f.real;
        if (kind=="uint" || kind=="sint") return integer?whole:VK_FORMAT_UNDEFINED;
        if (integer) return kind=="typeless"?whole:VK_FORMAT_UNDEFINED;
        return kind=="float"?f.real:kind=="unorm"?f.unorm:kind=="snorm"?f.snorm:VK_FORMAT_UNDEFINED;
    }
    return VK_FORMAT_UNDEFINED;
}
} // namespace ef
