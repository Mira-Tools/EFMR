#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>

// DDS files of two by two texels, built word by word.
namespace dds {
struct Header {
    std::array<uint32_t,32> words{};
    std::array<uint32_t,5> extra{};
    bool extended{};
};
inline Header plain() {
    Header h;
    h.words[0]=0x20534444;h.words[1]=124;h.words[2]=0x1007;h.words[3]=h.words[4]=2;h.words[7]=1;h.words[19]=32;h.words[27]=0x1000;
    return h;
}
inline Header coded(uint32_t code) {
    auto h=plain();
    h.words[20]=4;h.words[21]=code;
    return h;
}
inline Header coded(std::string_view code) {
    uint32_t value{};
    std::memcpy(&value,code.data(),4);
    return coded(value);
}
inline Header masked(uint32_t flags,uint32_t bits,std::array<uint32_t,4> mask) {
    auto h=plain();
    h.words[20]=flags;h.words[22]=bits;
    for (int i=0;i<4;++i) h.words[23+i]=mask[i];
    return h;
}
inline Header extended(uint32_t dxgi,uint32_t layers,uint32_t flags=0,uint32_t dimension=3) {
    auto h=coded("DX10");
    h.extended=true;
    h.extra={dxgi,dimension,flags,layers,0};
    return h;
}
inline void write(const std::filesystem::path &file,const Header &h,const std::string &pixels) {
    std::ofstream out(file,std::ios::binary);
    out.write(reinterpret_cast<const char *>(h.words.data()),sizeof(h.words));
    if (h.extended) out.write(reinterpret_cast<const char *>(h.extra.data()),sizeof(h.extra));
    out.write(pixels.data(),std::streamsize(pixels.size()));
}
}
