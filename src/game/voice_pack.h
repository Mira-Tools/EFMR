#pragma once
#include "zip.h"
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

// Packages of recordings, .bevoice (docs/voices.md). A package names lines
// of the game and has one file for each. Nothing here touches the game.
namespace ef::voices {
// The sound engine's numbers for how a recording is encoded.
enum Encoding : uint16_t {PCM=1,ADPCM=2,Vorbis=4,OpusWem=20};
std::string_view encoding_name(uint32_t encoding);
// From the first bytes of a WEM file, 0 if it is none.
uint32_t wem_encoding(const uint8_t *data,size_t size);

struct Recording {
    std::string speaker,voice;  // characterId and voiceId, as the game writes them
    zip::Entry file;
    float seconds{};
    uint32_t encoding{};
    uint32_t id{};              // stands for the file in the sound engine
};
struct VoicePack {
    std::filesystem::path path;
    std::string file;           // its name in the folder
    std::filesystem::file_time_type modified{};
    uint64_t length{};
    std::string id,name,version,author;
    std::string error;          // why none of it can be used
    size_t entries{};           // lines in the manifest
    std::vector<Recording> recordings;
    std::vector<std::string> problems; // the first lines that were left out, and why
    size_t skipped{};
    bool same(const std::filesystem::path &p,std::error_code &error) const;
};
inline constexpr uint32_t maxRecording=uint32_t(32)<<20;
inline constexpr uint64_t maxRecordings=uint64_t(2)<<30;
inline constexpr float longestLine=600;
inline constexpr size_t maxProblems=8;

// `whole` also looks into the recordings. Without it only the manifest is read.
std::shared_ptr<const VoicePack> read_pack(const std::filesystem::path &path,bool whole);
// The names of the packages in a folder, in alphabetical order.
std::vector<std::string> pack_files(const std::filesystem::path &folder);
std::filesystem::path pack_path(const std::filesystem::path &folder,std::string_view file);

// What the game says about a line.
struct Known {
    enum Kind : uint8_t {Missing,Event,File} kind{};
    uint32_t event{};   // of the sound engine
    std::string path;   // of a recording of its own, below the folder of a language
    int32_t voice{};    // the game's number of the line, 0 if it has none
};
struct Supply {
    std::shared_ptr<const VoicePack> pack;
    const Recording *recording{};
    explicit operator bool() const {return recording!=nullptr;}
};
// Which recording the game gets. Of several packages the first one that has
// a line supplies it.
struct Table {
    std::unordered_map<uint32_t,Supply> events;
    std::unordered_map<std::string,std::vector<std::pair<std::string,Supply>>> files; // by the last part of the path
    std::unordered_map<int32_t,Supply> voices; // by the game's number of the line
    struct Count {
        size_t recognised{},used{};
        bool operator==(const Count &) const=default;
    };
    std::vector<Count> counts;
    bool empty() const {return events.empty() && files.empty();}
    // By the path of a recording as the game opens it.
    Supply file(std::wstring_view name) const;
};
// Asks about the lines one by one, because only the game can answer and only
// on its main thread.
class Matching {
    std::vector<std::shared_ptr<const VoicePack>> packs;
    size_t pack{},line{};
    std::unordered_set<std::string> taken;
    std::shared_ptr<Table> table=std::make_shared<Table>();
public:
    explicit Matching(std::vector<std::shared_ptr<const VoicePack>> ordered={});
    const Recording *next();
    void answer(const Known &known);
    std::shared_ptr<const Table> finish() {return std::move(table);}
};
}
