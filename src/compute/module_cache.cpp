#include "module_cache.h"
#include "shader/shader.h"
#include "efmi/binary_file.h"
#include <windows.h>
#include <bcrypt.h>
#include <spirv-tools/libspirv.hpp>
#include <algorithm>
#include <cstring>

namespace ef {
namespace fs=std::filesystem;
namespace {
using Digest=std::array<unsigned char,32>;
constexpr u32 maxBytes=8u<<20;
constexpr u32 magic=0x31434645; // EFC1
// The compiler and the SPIR-V postprocessing rules are part of the key.
constexpr char compiler[]=EF_COMPUTE_BUILD;
struct Header {
    u32 signature,build,bytes,crc;
    Digest source;
};
u32 build() {
    static const auto value=crc32c(compiler,sizeof(compiler));
    return value;
}
bool identify(std::string_view text,Digest &digest) {
    return text.size()<=ULONG_MAX &&
        BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,
                   reinterpret_cast<PUCHAR>(const_cast<char *>(text.data())),ULONG(text.size()),
                   digest.data(),ULONG(digest.size()))>=0;
}
std::string name(const Digest &key) {
    constexpr char hex[]="0123456789abcdef";
    std::string file;
    file.reserve(key.size()*2+6);
    for (auto byte:key) {
        file+=hex[byte>>4];
        file+=hex[byte&15];
    }
    return file+".efspv";
}

std::vector<u32> read(const fs::path &file,const Digest &key,VkShaderStageFlagBits stage) {
    auto input=open_binary(file);
    Header h{};
    if (!input || std::fread(&h,sizeof(h),1,input.get())!=1 ||
        h.signature!=magic || h.build!=build() || h.source!=key ||
        h.bytes<20 || h.bytes>maxBytes || h.bytes%4) return {};
    std::vector<u32> words(h.bytes/4);
    if (std::fread(words.data(),1,h.bytes,input.get())!=h.bytes ||
        std::fgetc(input.get())!=EOF || std::ferror(input.get()) ||
        crc32c(words.data(),h.bytes)!=h.crc) return {};
    // Treat files as untrusted input, even when the checksum matches.
    spvtools::SpirvTools validator(SPV_ENV_VULKAN_1_1);
    if (!validator.Validate(words)) return {};
    if (stage!=VK_SHADER_STAGE_COMPUTE_BIT && reflect(words).stage!=stage) return {};
    return words;
}

bool publish(const fs::path &file,const Digest &key,const std::vector<u32> &words) {
    const auto n=u32(words.size()*sizeof(u32));
    const Header h{magic,build(),n,crc32c(words.data(),n),key};
    auto temp=file;
    temp+=L"."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetCurrentThreadId())+L".tmp";
    const auto out=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (out==INVALID_HANDLE_VALUE) return false;
    DWORD written{};
    bool ok=WriteFile(out,&h,sizeof(h),&written,nullptr) && written==sizeof(h) &&
            WriteFile(out,words.data(),n,&written,nullptr) && written==n;
    if (CloseHandle(out) && ok && MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING))
        return true;
    DeleteFileW(temp.c_str());
    return false;
}

uint64_t footprint(const fs::path &folder) {
    uint64_t used=0;
    for (const auto &item:fs::directory_iterator(folder)) {
        if (!item.is_regular_file() || item.path().extension()!=L".efspv") continue;
        const auto bytes=item.file_size();
        used=bytes>UINT64_MAX-used?UINT64_MAX:used+bytes;
    }
    return used;
}
}

void ShaderModules::open(const fs::path &base,uint64_t budget,Group group) noexcept {
    folder.clear();
    used=0;
    capacity=budget;
    graphics=group==Group::Graphics;
    staged.clear();
    stagedBytes=0;
    if (base.empty()) return;
    try {
        auto dir=base/"ShaderCache"/"EFMR"/(graphics?"Graphics":"Compute");
        if (!graphics) {
            fs::create_directories(dir);
            used=footprint(dir);
        }
        folder=std::move(dir);
    } catch (...) { /* Caching is optional, including on read-only installations. */ }
}

std::vector<u32> ShaderModules::compile(std::string_view source,std::string &error,
                                        VkShaderStageFlagBits stage,bool invertY) {
    const bool supported=graphics?(stage==VK_SHADER_STAGE_VERTEX_BIT || stage==VK_SHADER_STAGE_FRAGMENT_BIT):
                                  stage==VK_SHADER_STAGE_COMPUTE_BIT;
    if (!supported) return compile_hlsl(source,stage,error,invertY);
    Digest key{};
    fs::path file;
    if (!folder.empty()) {
        try {
            // Keep the existing compute keys. A single graphics file can
            // compile under different preambles and both viewport signs.
            std::string tagged;
            if (graphics) {
                tagged=stage==VK_SHADER_STAGE_VERTEX_BIT?(invertY?"vertex-flip\n":"vertex\n"):"fragment\n";
                tagged+=source;
            }
            if (identify(graphics?std::string_view(tagged):source,key)) {
                if (graphics) {
                    std::lock_guard lock(writer);
                    auto same=staged.find(key);
                    if (same!=staged.end()) {++hits;return same->second;}
                }
                file=folder/name(key);
                auto words=read(file,key,stage);
                if (!words.empty()) {++hits;return words;}
            }
        } catch (...) {file.clear();}
    }
    if (graphics) ++compiled;
    auto words=compile_hlsl(source,stage,error,invertY);
    if (!file.empty() && !words.empty() && words.size()<=maxBytes/sizeof(u32)) {
        try {
            std::lock_guard lock(writer);
            if (graphics) {
                const auto bytes=words.size()*sizeof(u32);
                if (bytes<=maxBytes-stagedBytes && staged.try_emplace(key,words).second) stagedBytes+=bytes;
            } else save(file,key,words);
        } catch (...) {}
    }
    return words;
}

void ShaderModules::save(const fs::path &file,const Digest &key,const std::vector<u32> &words) noexcept {
    // Serialize publication and charge the net growth only after a successful
    // rename. A damaged entry can still be replaced at capacity.
    try {
        const auto bytes=sizeof(Header)+sizeof(u32)*words.size();
        std::error_code ec;
        const auto size=fs::file_size(file,ec);
        const auto previous=ec?0:std::min<uint64_t>(size,used);
        const auto retained=used-previous;
        if ((bytes<=previous || (bytes<=capacity && retained<=capacity-bytes)) &&
            publish(file,key,words)) used=retained+bytes;
    } catch (...) {}
}

bool ShaderModules::pending() {
    std::lock_guard lock(writer);
    return !staged.empty();
}

void ShaderModules::flush() noexcept {
    try {
        decltype(staged) batch;
        {
            std::lock_guard lock(writer);
            batch.swap(staged);
            stagedBytes=0;
        }
        if (batch.empty()) return;
        // No graphics directory scan at device creation or on a draw.
        fs::create_directories(folder);
        used=footprint(folder);
        for (const auto &[key,words]:batch) save(folder/name(key),key,words);
    } catch (...) {}
}
} // namespace ef
