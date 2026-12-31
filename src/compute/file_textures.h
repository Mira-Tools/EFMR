#pragma once
#include "vulkan/resources/images.h"
#include "efmi/file_version.h"
#include <algorithm>
#include <map>
#include <optional>
#include <tuple>
#include <vector>

namespace ef {
// Only file-backed, immutable images have a reproducible source. The
// cache holds their residency, recordings hold actual GPU lifetime.
class FileTextures {
    // A nonzero size limit keys a reduced material copy of the same file.
    using Key=std::tuple<std::filesystem::path,int,u32>;
    using Stamp=std::array<unsigned char,32>;
    struct Resident {
        std::shared_ptr<Texture> texture;
        // A later use, including through another path, changes lastSampleMs
        // and protects the whole image from idle retirement.
        uint64_t uploadedMs,uploadNs;
        bool inexpensive() const {return uploadNs<=12'000'000;}
        bool single_use() const {return inexpensive() && uploadedMs==texture->lastSampleMs;}
    };
    struct Entry {
        std::shared_ptr<Resident> resident;
        uint64_t generation;
        FileVersion version;
        std::optional<Stamp> stamp;
    };
    using Table=std::map<Key,Entry>;
    Table files;
    // A path may be a hard link or pass through a directory junction.
    // Index the underlying file only when the filesystem provides a USN.
    using Source=std::tuple<FileVersion,int,u32>;
    using Content=std::tuple<uint64_t,Stamp,int,u32>;
    std::multimap<Source,const Table::value_type *> sources;
    std::multimap<Content,const Table::value_type *> contents;
    // Empty PNGs are often copied to many independent writable targets.
    // Remember the small encoded input, never a writable image or its pixels.
    std::map<Bytes,ImagePixels> transparent;
    std::vector<Table::iterator> cold;
    uint64_t now{},remaining{},generation=1,nextTrim{};
    bool idle{},urgent{};
    static constexpr uint64_t inactiveMs=180'000;
    static int format(const Data &d) {
        // Only these two overrides alter the uploaded format. A view's
        // linear/sRGB selection is handled separately by Texture::sampled.
        return d.format=="r8g8b8a8_unorm_srgb"?29:d.format=="r8g8b8a8_unorm"?28:0;
    }
    // Validate paths independently after reload. One alias can be replaced
    // while another still names the original file.
    void refresh(Data &d) const {
        if (d.fileGeneration==generation) return;
        d.fileGeneration=generation;
        d.fileTexture.reset();
        d.reducedTexture.reset();
        d.reducedLimit=0;
    }
    bool unlink(const Table::value_type &item) {
        const auto &[key,entry]=item;
        const auto color=std::get<1>(key);
        const auto limit=std::get<2>(key);
        auto remove=[&](auto &index,const auto &id) {
            const auto [first,last]=index.equal_range(id);
            for (auto it=first;it!=last;++it) if (it->second==&item) {index.erase(it);break;}
        };
        if (entry.version) remove(sources,Source{entry.version,color,limit});
        if (entry.stamp) remove(contents,Content{entry.version.size,*entry.stamp,color,limit});
        if (entry.resident.use_count()!=1) return false;
        bytes-=entry.resident->texture->allocation;
        entry.resident->texture->cached=false;
        return true;
    }
    bool insert(Data &d,u32 limit,Entry entry);
    static void link(Data &d,const std::shared_ptr<Texture> &t,u32 limit) {
        if (limit) {d.reducedTexture=t;return;}
        d.fileTexture=t;
        d.width=t->width;d.height=t->height;d.mips=t->mips;
        if (!d.layers) d.layers=t->layers;
        d.image=true;d.fileInspected=true;
        if (d.format.empty()) d.format="dxgi"+std::to_string(dxgi_format(t->format));
    }
public:
    uint64_t bytes{},peak{},shared{},evicted{},freed{};
    uint64_t revalidated{},invalidated{};
    u32 material_limit(Data &d,u32 limit) const {
        refresh(d);
        if (d.reducedLimit!=limit) {
            d.reducedTexture.reset();
            d.reducedLimit=limit;
            d.reducedLevels=skipped_levels(d.file,limit);
        }
        return d.reducedLevels?limit:0;
    }
    std::shared_ptr<Texture> get(Data &d,u32 limit=0) {
        refresh(d);
        auto &linked=limit?d.reducedTexture:d.fileTexture;
        auto t=linked.lock();
        if (!t) {
            auto it=files.find({d.file,format(d),limit});
            if (it==files.end()) return {};
            t=it->second.resident->texture;
            if (it->second.generation!=generation) {
                const auto &before=it->second.version;
                if (!before || file_version(d.file)!=before) {
                    std::erase(cold,it);
                    unlink(*it);
                    files.erase(it);
                    ++invalidated;
                    return {};
                }
                it->second.generation=generation;
                ++revalidated;
            }
            link(d,t,limit);
            ++shared;
        }
        t->lastSampleMs=now;
        return t;
    }
    // The read lock spans fingerprinting and decoding. Only the stamp
    // survives the upload, never a file handle or a second pixel buffer.
    struct Probe {
        BinaryFile stream;
        FileVersion version;
        std::optional<Stamp> stamp;
        uint64_t workerNs{};
        void open(const std::filesystem::path &path);
    };
    std::shared_ptr<Texture> alias(Data &d,Probe &probe,u32 limit=0);
    bool transparent_source(Probe &probe,Bytes &encoded,ImagePixels &pixels) const;
    bool remember_transparent(Bytes encoded,const ImagePixels &pixels,const unsigned char *rgba);
    void add(Data &d,const std::shared_ptr<Texture> &t,FileVersion version={},u32 limit=0,
             std::optional<Stamp> stamp={},uint64_t uploadNs=0) {
        if (!insert(d,limit,{std::make_shared<Resident>(t,now,uploadNs),generation,version,stamp})) return;
        t->cached=true;
        bytes+=t->allocation;
        peak=std::max(peak,bytes);
    }
    void clear() {
        ++generation;
        cold.clear();
        sources.clear();
        contents.clear();
        transparent.clear();
        for (auto &item:files) item.second.resident->texture->cached=false;
        files.clear();
        bytes=remaining=nextTrim=0;
    }
    // Validate lazily on the next actual use. Expire files unused for a
    // full script generation, while recordings keep their own references.
    void reload() {
        cold.clear();
        remaining=0;
        std::erase_if(files,[&](const auto &item) {
            if (item.second.generation==generation && item.second.version) return false;
            unlink(item);
            return true;
        });
        ++generation;
    }
    // Re-evaluate once per budget sample. Leave frequently used outfits
    // alone even when other applications have consumed the available heap.
    void budget(uint64_t usage,uint64_t limit,uint64_t heap) {
        constexpr uint64_t MiB=1024*1024;
        cold.clear();
        const auto headroom=std::min<uint64_t>(limit/10,1024*MiB);
        const auto target=limit?limit-headroom:heap/6;
        const auto used=limit?usage:bytes;
        remaining=used>target?std::min(used-target,bytes):0;
        if (!target) return;
        // One-shot merge inputs can outlive the character that needed
        // them. Keep the working set, small icons and expensive decodes.
        // The normal pressure policy takes precedence.
        idle=!remaining;
        urgent=!limit || usage>=limit || remaining>512*MiB;
        if (idle) {
            constexpr uint64_t keep=512*MiB;
            if (bytes<=keep || now<nextTrim) return;
            nextTrim=now+15'000;
            remaining=bytes-keep;
        }
        for (auto it=files.begin();it!=files.end();++it) {
            auto &t=it->second.resident->texture;
            if (idle && (!it->second.version || t->allocation<8*MiB || !it->second.resident->single_use())) continue;
            if (t.use_count()==1 && now-t->lastSampleMs>=(idle?inactiveMs:2000)) cold.push_back(it);
        }
        std::sort(cold.begin(),cold.end(),[](auto a,auto b) {
            // Group measured reload costs in 8 ms buckets. Repeated maps
            // get a 32 ms allowance so a burst of cheap reuploads does not
            // stall a return visit. Within a class use the oldest first.
            auto rank=[](const Resident &r) {
                const auto cost=r.inexpensive()?0:r.uploadNs/8'000'000;
                const auto repeated=r.uploadedMs!=r.texture->lastSampleMs;
                return std::tuple{cost+(repeated?4:0),!r.single_use(),r.texture->lastSampleMs};
            };
            return rank(*a->second.resident)>rank(*b->second.resident);
        });
    }
    // What the last budget sample decided to release under pressure.
    uint64_t pending() const {
        if (idle) return 0;
        uint64_t total=0;
        for (const auto &it:cold) total+=it->second.resident->texture->allocation;
        return std::min(total,remaining);
    }
    void frame(uint64_t time) {
        now=time;
        // Spread driver destruction over multiple frames. A candidate can
        // have become visible again since the budget sample.
        const unsigned checks=idle?1:16;
        const unsigned releases=urgent?4:1;
        for (unsigned n=0,i=0;remaining && !cold.empty() && n<releases && i<checks;++i) {
            auto it=cold.back();
            cold.pop_back();
            auto &t=it->second.resident->texture;
            if (t.use_count()!=1 || now-t->lastSampleMs<(idle?inactiveMs:2000)) continue;
            if (idle) {
                if (t->allocation>remaining || !it->second.resident->single_use()) continue;
                // A changed, missing or locked path cannot reproduce this
                // upload. Check at most one path per frame when idle.
                Probe source;
                source.open(std::get<0>(it->first));
                if (!source.stream || source.version!=it->second.version) continue;
            }
            if (unlink(*it)) {
                ++evicted;
                freed+=t->allocation;
                remaining-=std::min(remaining,t->allocation);
                ++n;
            }
            files.erase(it);
        }
    }
};
} // namespace ef
