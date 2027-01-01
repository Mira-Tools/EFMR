#pragma once
#include <cstdint>

// Beyond.Resource.StringPathHash and FAssetProxyHandle, value types of 8 and
// 20 bytes: the first comes back in RAX, the second through a hidden pointer,
// as for the same C++ structs.
namespace ef::asset {
struct PathHash {int64_t hash;};
struct Handle {
    int32_t handleObject,assetProxy,assetObject;
    uint8_t handleType,logChannel;
    int32_t mainVersion;
};
static_assert(sizeof(PathHash)==8 && sizeof(Handle)==20);
}
