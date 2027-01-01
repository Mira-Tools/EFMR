#include "voice_pack.h"
#include "json.h"
#include "efmi/resources.h"
#include "script/syntax.h"
#include <algorithm>
#include <cstring>

namespace ef::voices {
namespace {
constexpr uint32_t maxManifest=uint32_t(8)<<20;
constexpr size_t maxText=200;
bool name_of_game(std::string_view s) {
    return !s.empty() && s.size()<=128 && std::all_of(s.begin(),s.end(),[](char c) {
        return (c>='a' && c<='z') || (c>='A' && c<='Z') || (c>='0' && c<='9') || c=='_' || c=='-' || c=='.';
    });
}
std::string text_of(std::string_view s) {
    // Not in the middle of a character.
    if (s.size()>maxText) for (s=s.substr(0,maxText+1);s.size()>maxText || (static_cast<unsigned char>(s.back())&0xc0)==0x80;) s.remove_suffix(1);
    return std::string(s);
}
uint32_t hash(uint32_t h,std::string_view s) {
    for (unsigned char c:s) h=(h^c)*16777619u;
    return h;
}
// The last part of a path without its ending, and the whole in that form.
std::string plain(std::string path) {
    path=script::lower(std::move(path));
    std::replace(path.begin(),path.end(),'\\','/');
    if (path.ends_with(".wem")) path.resize(path.size()-4);
    return path;
}
std::string last(std::string_view path) {
    const auto at=path.rfind('/');
    return std::string(at==path.npos?path:path.substr(at+1));
}
}
std::string_view encoding_name(uint32_t encoding) {
    switch (encoding) {
    case PCM:return "PCM";
    case ADPCM:return "ADPCM";
    case Vorbis:return "Vorbis";
    case OpusWem:return "Opus";
    default:return "an unknown encoding";
    }
}
uint32_t wem_encoding(const uint8_t *data,size_t size) {
    if (size<12 || std::memcmp(data,"RIFF",4) || std::memcmp(data+8,"WAVE",4)) return 0;
    for (size_t at=12;size-at>=10;) {
        uint32_t length;
        uint16_t tag;
        std::memcpy(&length,data+at+4,4);
        std::memcpy(&tag,data+at+8,2);
        if (std::memcmp(data+at,"fmt ",4)) {
            if (length>size-at-8) return 0;
            at+=8+size_t(length)+(length&1);
            if (at>size) return 0;
            continue;
        }
        switch (tag) {
        case 1:case 0xfffe:return PCM;
        case 2:case 0x8311:return ADPCM;
        case 0xffff:return Vorbis;
        case 0x3041:return OpusWem;
        default:return 0;
        }
    }
    return 0;
}

bool VoicePack::same(const std::filesystem::path &p,std::error_code &e) const {
    const auto size=std::filesystem::file_size(p,e);
    if (e || size!=length) return false;
    const auto time=std::filesystem::last_write_time(p,e);
    return !e && time==modified;
}
std::filesystem::path pack_path(const std::filesystem::path &folder,std::string_view file) {
    return folder/std::filesystem::path(std::u8string(file.begin(),file.end()));
}
std::vector<std::string> pack_files(const std::filesystem::path &folder) {
    std::vector<std::string> out;
    std::error_code e;
    for (std::filesystem::directory_iterator it(folder,e),end;!e && it!=end && out.size()<256;it.increment(e)) {
        std::error_code ignored;
        if (!it->is_regular_file(ignored)) continue;
        const auto name=it->path().filename().u8string();
        std::string file(name.begin(),name.end());
        if (script::lower(file).ends_with(".bevoice")) out.push_back(std::move(file));
    }
    std::sort(out.begin(),out.end());
    return out;
}

std::shared_ptr<const VoicePack> read_pack(const std::filesystem::path &path,bool whole) {
    auto out=std::make_shared<VoicePack>();
    auto &p=*out;
    p.path=path;
    const auto name=path.filename().u8string();
    p.file.assign(name.begin(),name.end());
    const auto bad=[&](std::string why) {
        p.recordings.clear();
        p.error=std::move(why);
        return std::shared_ptr<const VoicePack>(out);
    };
    std::error_code e;
    p.length=std::filesystem::file_size(path,e);
    if (e) return bad("not found");
    p.modified=std::filesystem::last_write_time(path,e);
    const auto archive=zip::read(path);
    if (!archive.error.empty()) return bad(archive.error);
    const auto *manifest=archive.find("manifest.json");
    std::vector<uint8_t> bytes;
    if (!manifest) return bad("no manifest.json");
    if (manifest->size>maxManifest || !zip::extract(path,*manifest,bytes)) return bad("manifest.json cannot be read");
    const auto json=json::parse({reinterpret_cast<const char *>(bytes.data()),bytes.size()});
    if (!json || json->type!=json::Value::Object) return bad("manifest.json is no JSON object");
    const auto *schema=json->get("schemaVersion");
    if (json->string("kind")!="betterendfield-voice-pack") return bad("no voice package");
    if (!schema || schema->type!=json::Value::Number || schema->number!=1) return bad("written for another version of the format");
    p.id=text_of(json->string("id"));
    p.name=text_of(json->string("name"));
    p.version=text_of(json->string("version"));
    p.author=text_of(json->string("author"));
    if (p.id.empty() || p.name.empty() || p.version.empty()) return bad("no id, name or version in manifest.json");
    const auto *entries=json->get("entries");
    if (!entries || entries->type!=json::Value::Array || entries->items.empty()) return bad("no entries in manifest.json");
    p.entries=entries->items.size();
    if (p.entries>zip::maxEntries) return bad("too many entries");
    if (!whole) return out;

    std::unordered_map<std::string_view,const zip::Entry *> files;
    for (const auto &f:archive.entries) files.emplace(f.name,&f);
    std::unordered_set<std::string> seen;
    std::unordered_set<uint32_t> ids;
    uint64_t total=0;
    for (size_t i=0;i<p.entries;++i) {
        const auto &entry=entries->items[i];
        const auto speaker=entry.string("characterId"),voice=entry.string("voiceId"),file=entry.string("file");
        const auto skip=[&](const std::string &why) {
            if (p.problems.size()<maxProblems)
                p.problems.push_back("entry "+std::to_string(i+1)+(name_of_game(voice)?" "+std::string(voice):"")+": "+why);
            ++p.skipped;
        };
        const auto *seconds=entry.get("durationSeconds");
        if (!name_of_game(speaker) || !name_of_game(voice)) {skip("no valid characterId and voiceId");continue;}
        if (!seconds || seconds->type!=json::Value::Number || !(seconds->number>0) || seconds->number>longestLine) {
            skip("durationSeconds has to be above 0 and at most 600");continue;
        }
        if (!zip::plain_path(file)) {skip("the path of the file is not allowed");continue;}
        const auto at=files.find(file);
        if (at==files.end()) {skip("the file is not in the package");continue;}
        const auto &f=*at->second;
        if (!f.usable) {skip("the file is a link, encrypted, there twice or packed in an unknown way");continue;}
        if (f.size>maxRecording || total+f.size>maxRecordings) {skip("the file is too large");continue;}
        std::vector<uint8_t> head;
        const auto encoding=f.size>=32 && zip::extract(path,f,head,256)?wem_encoding(head.data(),head.size()):0;
        if (!encoding) {skip("the file is damaged or no WEM the game can play");continue;}
        // The first one counts.
        if (!seen.insert(std::string(voice)).second) {skip("the line is there twice");continue;}
        total+=f.size;
        Recording r{std::string(speaker),std::string(voice),f,float(seconds->number),encoding};
        // Another file has to get another number, or the sound engine would
        // go on with the one it has in memory.
        r.id=hash(hash(hash(2166136261u,p.file),voice),std::to_string(f.crc)+"/"+std::to_string(f.size));
        while (!r.id || !ids.insert(r.id).second) ++r.id;
        p.recordings.push_back(std::move(r));
    }
    if (p.recordings.empty()) return bad("none of the entries can be used");
    return out;
}

Supply Table::file(std::wstring_view name) const {
    if (files.empty() || name.size()>512) return {};
    std::string path;
    for (auto c:name) {
        if (c>=0x80) return {};
        path+=char(c);
    }
    path=plain(std::move(path));
    const auto at=files.find(last(path));
    if (at==files.end()) return {};
    for (const auto &[end,supply]:at->second)
        if (path.size()>end.size() && path.ends_with(end) && path[path.size()-end.size()-1]=='/') return supply;
    return {};
}

Matching::Matching(std::vector<std::shared_ptr<const VoicePack>> ordered):packs(std::move(ordered)) {
    table->counts.resize(packs.size());
}
const Recording *Matching::next() {
    for (;pack<packs.size();++pack,line=0) if (line<packs[pack]->recordings.size()) return &packs[pack]->recordings[line];
    return nullptr;
}
void Matching::answer(const Known &known) {
    const auto *r=next();
    if (!r) return;
    ++line;
    if (known.kind==Known::Missing) return;
    auto &count=table->counts[pack];
    ++count.recognised;
    if (!taken.insert(r->voice).second) return;
    const Supply supply{packs[pack],r};
    if (known.kind==Known::Event) {
        // Two lines can be one event. The first one has it.
        if (!table->events.emplace(known.event,supply).second) return;
    } else {
        auto path=plain(known.path);
        auto &same=table->files[last(path)];
        if (std::any_of(same.begin(),same.end(),[&](const auto &s) {return s.first==path;})) return;
        same.emplace_back(std::move(path),supply);
    }
    ++count.used;
    if (known.voice) table->voices.emplace(known.voice,supply);
}
}
