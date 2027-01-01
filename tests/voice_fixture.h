#pragma once
#include "game/voice_pack.h"
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

// Writes ZIP archives, WEM files and sound banks made up for the tests.
namespace fixture {
using Bytes=std::vector<uint8_t>;
inline void put(Bytes &out,uint64_t value,size_t size) {for (size_t i=0;i<size;++i) out.push_back(uint8_t(value>>8*i));}
inline void put(Bytes &out,std::string_view s) {out.insert(out.end(),s.begin(),s.end());}
inline Bytes bytes(std::string_view s) {return {s.begin(),s.end()};}
inline Bytes wem(size_t size,uint16_t tag=0xffff,uint8_t fill=7) {
    Bytes out=bytes("RIFF");
    put(out,size-8,4);
    put(out,"WAVEfmt ");
    put(out,24,4);put(out,tag,2);put(out,1,2);put(out,48000,4);
    while (out.size()<44) out.push_back(0);
    put(out,"data");put(out,size-52,4);
    for (uint8_t v=fill;out.size()<size;v=uint8_t(v*5+1)) out.push_back(v);
    return out;
}
struct Packed {
    std::string name;
    Bytes data;
    uint16_t method{};
    uint32_t size{},crc{};      // of a file that is compressed already
    uint16_t flags{};
    uint32_t attributes{};
};
inline void zip(const std::filesystem::path &path,const std::vector<Packed> &files,std::string_view comment={},std::string_view local={}) {
    Bytes out,directory;
    for (const auto &f:files) {
        const auto size=f.method?f.size:uint32_t(f.data.size());
        const auto crc=f.crc?f.crc:ef::zip::crc32(f.data.data(),f.data.size());
        const auto at=uint32_t(out.size());
        put(out,0x04034b50,4);put(out,20,2);put(out,f.flags,2);put(out,f.method,2);put(out,0,4);
        put(out,crc,4);put(out,f.data.size(),4);put(out,size,4);put(out,f.name.size(),2);put(out,local.size(),2);
        put(out,f.name);put(out,local);
        out.insert(out.end(),f.data.begin(),f.data.end());
        put(directory,0x02014b50,4);put(directory,0x314,2);put(directory,20,2);put(directory,f.flags,2);put(directory,f.method,2);put(directory,0,4);
        put(directory,crc,4);put(directory,f.data.size(),4);put(directory,size,4);put(directory,f.name.size(),2);put(directory,0,8);
        put(directory,f.attributes,4);put(directory,at,4);put(directory,f.name);
    }
    const auto start=uint32_t(out.size());
    out.insert(out.end(),directory.begin(),directory.end());
    put(out,0x06054b50,4);put(out,0,4);put(out,files.size(),2);put(out,files.size(),2);put(out,directory.size(),4);put(out,start,4);
    put(out,comment.size(),2);put(out,comment);
    std::ofstream(path,std::ios::binary).write(reinterpret_cast<const char *>(out.data()),std::streamsize(out.size()));
}
struct Entry {std::string speaker,voice,file,seconds="1.5";};
inline std::string manifest(std::string_view id,const std::vector<Entry> &entries) {
    std::string out="{\"schemaVersion\":1,\"kind\":\"betterendfield-voice-pack\",\"id\":\""+std::string(id)+"\",\"name\":\"Name\",\"version\":\"1\",\"author\":\"A\",\"entries\":[";
    for (const auto &e:entries) {
        if (out.back()!='[') out+=',';
        out+="{\"characterId\":\""+e.speaker+"\",\"voiceId\":\""+e.voice+"\",\"file\":\""+e.file+"\",\"durationSeconds\":"+e.seconds+"}";
    }
    return out+"]}";
}
// A bank with its version, a part that does not matter and these sounds.
struct Sound {uint32_t object,plugin,source,size;uint8_t stream=0,flags=1;size_t tail=30;};
inline Bytes bank(const std::vector<Sound> &sounds,uint32_t version=150) {
    Bytes out=bytes("BKHD"),body;
    put(out,32,4);put(out,version,4);put(out,77,4);
    while (out.size()<40) out.push_back(0);
    put(out,"INIT");put(out,13,4);
    for (int i=0;i<13;++i) out.push_back(uint8_t(i));
    put(body,sounds.size()+2,4);
    const auto object=[&](uint8_t type,const Bytes &b) {
        body.push_back(type);
        put(body,b.size(),4);
        body.insert(body.end(),b.begin(),b.end());
    };
    for (const auto &s:sounds) {
        Bytes b;
        put(b,s.object,4);put(b,s.plugin,4);put(b,s.stream,1);put(b,s.source,4);put(b,s.size,4);put(b,s.flags,1);
        for (size_t i=0;i<s.tail;++i) b.push_back(uint8_t(0xa0+i));
        object(2,b);
    }
    object(3,Bytes(9,3));
    object(4,Bytes(8,4));
    put(out,"HIRC");put(out,body.size(),4);
    out.insert(out.end(),body.begin(),body.end());
    put(out,"STID");put(out,4,4);put(out,1,4);
    return out;
}
}
