#pragma once
#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

// Reads single files out of a ZIP archive, for packages that other people
// made. Nothing of the archive is trusted. Only the directory stays in
// memory, and no name in it ever becomes a path on this computer.
namespace ef::zip {
struct Entry {
    std::string name;
    uint64_t header{};      // where its local header starts
    uint32_t packed{},size{},crc{};
    uint16_t method{};
    bool usable{};          // a plain file this reader can extract
};
struct Archive {
    std::vector<Entry> entries; // files only
    std::string error;          // empty if the directory could be read
    const Entry *find(std::string_view name) const;
};
inline constexpr uint64_t maxArchive=uint64_t(2)<<30;
inline constexpr size_t maxEntries=20000;

Archive read(const std::filesystem::path &path);
// Nothing but names below the root of the archive, such as "audio/a.wem".
bool plain_path(std::string_view name);
// The whole file, whose size and checksum have to match, or only what its
// first bytes unpack to if `head` is not zero.
bool extract(const std::filesystem::path &path,const Entry &entry,std::vector<uint8_t> &out,size_t head=0);

// Raw deflate. `out` has the size to expect, or is filled as far as it goes
// with `partial`. False for damaged data.
bool inflate(const uint8_t *data,size_t size,std::vector<uint8_t> &out,bool partial=false);
uint32_t crc32(const uint8_t *data,size_t size);
}
