#include "module_cache.h"
#include "shader/shader.h"
#include "efmi/binary_file.h"
#include <windows.h>
#include <bcrypt.h>
#include <spirv-tools/libspirv.hpp>
#include <cstring>

namespace ef {
namespace fs=std::filesystem;
namespace {
using Digest=std::array<unsigned char,32>;
constexpr uint64_t budget=256ull<<20;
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

std::vector<u32> read(const fs::path &file,const Digest &key) {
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
    return words;
}

void publish(const fs::path &file,const Digest &key,const std::vector<u32> &words) {
    const auto n=u32(words.size()*sizeof(u32));
    const Header h{magic,build(),n,crc32c(words.data(),n),key};
    auto temp=file;
    temp+=L"."+std::to_wstring(GetCurrentProcessId())+L"."+std::to_wstring(GetCurrentThreadId())+L".tmp";
    const auto out=CreateFileW(temp.c_str(),GENERIC_WRITE,0,nullptr,CREATE_NEW,FILE_ATTRIBUTE_NORMAL,nullptr);
    if (out==INVALID_HANDLE_VALUE) return;
    DWORD written{};
    bool ok=WriteFile(out,&h,sizeof(h),&written,nullptr) && written==sizeof(h) &&
            WriteFile(out,words.data(),n,&written,nullptr) && written==n;
    if (!CloseHandle(out) || !ok || !MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING))
        DeleteFileW(temp.c_str());
}
}

void ComputeModules::open(const fs::path &base) noexcept {
    folder.clear();
    remaining=0;
    if (base.empty()) return;
    try {
        auto dir=base/"ShaderCache"/"EFMR"/"Compute";
        fs::create_directories(dir);
        uint64_t left=budget;
        for (const auto &item:fs::directory_iterator(dir)) {
            if (!left) break;
            if (!item.is_regular_file() || item.path().extension()!=L".efspv") continue;
            auto bytes=item.file_size();
            left=bytes>=left?0:left-bytes;
        }
        folder=std::move(dir);
        remaining=left;
    } catch (...) { /* Caching is optional, including on read-only installations. */ }
}

std::vector<u32> ComputeModules::compile(std::string_view source,std::string &error) {
    Digest key{};
    fs::path file;
    if (!folder.empty() && identify(source,key)) {
        try {
            file=folder/name(key);
            auto words=read(file,key);
            if (!words.empty()) {
                ++hits;
                return words;
            }
        } catch (...) {file.clear();}
    }
    auto words=compile_hlsl(source,VK_SHADER_STAGE_COMPUTE_BIT,error);
    if (!file.empty() && !words.empty() && words.size()<=maxBytes/sizeof(u32)) {
        const auto bytes=sizeof(Header)+sizeof(u32)*words.size();
        auto left=remaining.load();
        while (left>=bytes) {
            if (!remaining.compare_exchange_weak(left,left-bytes)) continue;
            try {publish(file,key,words);} catch (...) {}
            break;
        }
    }
    return words;
}
} // namespace ef
