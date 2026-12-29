#pragma once
#include "efmi/binary_file.h"
#include <windows.h>
#include <bcrypt.h>
#include <array>
#include <vector>

namespace ef::script {
// Match the complete, reviewed single-file program. Only text checkout
// line endings may differ. Keep ordinary unrecognized shaders on their
// original path, including when a file cannot be read completely.
inline bool verified_shader(const std::filesystem::path &path,const std::array<unsigned char,32> &expected) {
    auto file=open_binary(path);
    if (!file) return false;
    std::vector<unsigned char> bytes(64*1024+1);
    const auto size=std::fread(bytes.data(),1,bytes.size(),file.get());
    if (!size || size==bytes.size() || std::ferror(file.get())) return false;
    ULONG length=0;
    for (size_t i=0;i<size;++i) {
        if (bytes[i]=='\r' && i+1<size && bytes[i+1]=='\n') continue;
        bytes[length++]=bytes[i];
    }
    std::array<unsigned char,32> digest;
    return BCryptHash(BCRYPT_SHA256_ALG_HANDLE,nullptr,0,bytes.data(),length,
                      digest.data(),ULONG(digest.size()))>=0 && digest==expected;
}
} // namespace ef::script
