#include "formats.h"
#include <charconv>
#include <iterator>
#include <unordered_map>

namespace ef {
namespace {
constexpr DxgiFormat formats[]={
    {"unknown"},
    {"r32g32b32a32_typeless",16},{"r32g32b32a32_float",16},{"r32g32b32a32_uint",16},{"r32g32b32a32_sint",16},
    {"r32g32b32_typeless",12},{"r32g32b32_float",12},{"r32g32b32_uint",12},{"r32g32b32_sint",12},
    {"r16g16b16a16_typeless",8},{"r16g16b16a16_float",8},{"r16g16b16a16_unorm",8},{"r16g16b16a16_uint",8},
    {"r16g16b16a16_snorm",8},{"r16g16b16a16_sint",8},
    {"r32g32_typeless",8},{"r32g32_float",8},{"r32g32_uint",8},{"r32g32_sint",8},
    {"r32g8x24_typeless",8},{"d32_float_s8x24_uint",8},{"r32_float_x8x24_typeless",8},{"x32_typeless_g8x24_uint",8},
    {"r10g10b10a2_typeless",4},{"r10g10b10a2_unorm",4},{"r10g10b10a2_uint",4},{"r11g11b10_float",4},
    {"r8g8b8a8_typeless",4},{"r8g8b8a8_unorm",4},{"r8g8b8a8_unorm_srgb",4},{"r8g8b8a8_uint",4},
    {"r8g8b8a8_snorm",4},{"r8g8b8a8_sint",4},
    {"r16g16_typeless",4},{"r16g16_float",4},{"r16g16_unorm",4},{"r16g16_uint",4},{"r16g16_snorm",4},{"r16g16_sint",4},
    {"r32_typeless",4},{"d32_float",4},{"r32_float",4},{"r32_uint",4},{"r32_sint",4},
    {"r24g8_typeless",4},{"d24_unorm_s8_uint",4},{"r24_unorm_x8_typeless",4},{"x24_typeless_g8_uint",4},
    {"r8g8_typeless",2},{"r8g8_unorm",2},{"r8g8_uint",2},{"r8g8_snorm",2},{"r8g8_sint",2},
    {"r16_typeless",2},{"r16_float",2},{"d16_unorm",2},{"r16_unorm",2},{"r16_uint",2},{"r16_snorm",2},{"r16_sint",2},
    {"r8_typeless",1},{"r8_unorm",1},{"r8_uint",1},{"r8_snorm",1},{"r8_sint",1},{"a8_unorm",1},{"r1_unorm"},
    {"r9g9b9e5_sharedexp",4},{"r8g8_b8g8_unorm",4},{"g8r8_g8b8_unorm",4},
    {"bc1_typeless",8,true},{"bc1_unorm",8,true},{"bc1_unorm_srgb",8,true},
    {"bc2_typeless",16,true},{"bc2_unorm",16,true},{"bc2_unorm_srgb",16,true},
    {"bc3_typeless",16,true},{"bc3_unorm",16,true},{"bc3_unorm_srgb",16,true},
    {"bc4_typeless",8,true},{"bc4_unorm",8,true},{"bc4_snorm",8,true},
    {"bc5_typeless",16,true},{"bc5_unorm",16,true},{"bc5_snorm",16,true},
    {"b5g6r5_unorm",2},{"b5g5r5a1_unorm",2},{"b8g8r8a8_unorm",4},{"b8g8r8x8_unorm",4},{"r10g10b10_xr_bias_a2_unorm",4},
    {"b8g8r8a8_typeless",4},{"b8g8r8a8_unorm_srgb",4},{"b8g8r8x8_typeless",4},{"b8g8r8x8_unorm_srgb",4},
    {"bc6h_typeless",16,true},{"bc6h_uf16",16,true},{"bc6h_sf16",16,true},
    {"bc7_typeless",16,true},{"bc7_unorm",16,true},{"bc7_unorm_srgb",16,true}
};
static_assert(std::size(formats)==100);
constexpr DxgiFormat last{"b4g4r4a4_unorm",2};
constexpr uint16_t lastCode=115; // the video formats before it have no use here
}

const DxgiFormat *dxgi_info(uint32_t code) {
    return code<std::size(formats)?&formats[code]:code==lastCode?&last:nullptr;
}

uint16_t dxgi_code(std::string_view name) {
    static const auto names=[] {
        std::unordered_map<std::string_view,uint16_t> all;
        for (uint16_t i=0;i<std::size(formats);++i) all.emplace(formats[i].name,i);
        all.emplace(last.name,lastCode);
        return all;
    }();
    if (!name.empty() && name.front()>='0' && name.front()<='9') {
        uint16_t code{};
        const auto end=name.data()+name.size();
        const auto [at,error]=std::from_chars(name.data(),end,code);
        return error==std::errc{} && at==end && dxgi_info(code)?code:0;
    }
    const auto it=names.find(name);
    return it==names.end()?0:it->second;
}
}
