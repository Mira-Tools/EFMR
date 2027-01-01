#pragma once
#include "recycled.h"
#include "rules.h"
#include <array>
#include <bit>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <string_view>

namespace ef {
using Bytes = std::vector<unsigned char>;
struct Texture;
struct ImagePixels;

// Scope deduplication to one script generation. Only weak references to
// immutable file bytes survive here, never live game or writable buffers.
class FileBuffers {
    std::unordered_multimap<uint64_t,std::weak_ptr<Bytes>> buckets;
public:
    uint64_t shared{},savedBytes{};
    void share(std::shared_ptr<Bytes> &bytes);
    void forget(const std::shared_ptr<Bytes> &bytes);
};

// Names the contents of a merged palette in blocks. A block keeps its name
// until it is written, so equal names at one position mean equal bytes in
// every revision and in every copy of them. The zero tail has no names.
class BlockNames {
public:
    static constexpr size_t block=1024;
    using List=std::vector<uint64_t>;
    // Start from the previous revision, or from nothing after another write.
    BlockNames(const std::shared_ptr<const List> &prior,size_t bytes);
    void touch(size_t offset,size_t length) {
        if (!length) return;
        for (size_t i=offset/block;i<=(offset+length-1)/block && i<names->size();++i) (*names)[i]=name;
    }
    std::shared_ptr<const List> finish() {return std::move(names);}
private:
    std::shared_ptr<List> names;
    uint64_t name;
};

// Views of game data live only for the current draw. A reference retained
// by a script owns its bytes, including snapshots used by a later draw.
struct VideoSource;
struct Data {
    std::shared_ptr<Texture> texture;
    // The residency cache can drop a reproducible file image when idle.
    // Writable images and game snapshots keep strong ownership above.
    std::weak_ptr<Texture> fileTexture;
    // A smaller copy for material sampling only. It never changes the
    // description above, which scripts and texture checks still read.
    std::weak_ptr<Texture> reducedTexture;
    uint64_t fileGeneration{};
    u32 reducedLimit{},reducedLevels{};
    std::shared_ptr<Texture> uploaded() const {return texture?texture:fileTexture.lock();}
    std::filesystem::path file;
    std::shared_ptr<FileBuffers> fileBuffers;
    // Script aliases follow this object. Draws pin one snapshot per version,
    // sharing its backing storage until the next write through any alias.
    std::shared_ptr<Bytes> bytes;
    // The size of an unmodified file whose bytes were let go after a while
    // without a read (rest). The next read loads them again.
    size_t released{};
    uint8_t resting{};
    static constexpr uint8_t rested=16;
    void rest();
    // The resident upload of this file, for one generation of FileMeshes.
    const void *mesh{};
    uint64_t meshGeneration{};
    // Bytes from this point to the end are known to be zero. Arbitrary
    // writes and file loads have no such guarantee.
    size_t zeroFrom=SIZE_MAX;
    // Only for merged palettes, and gone again after any other write.
    std::shared_ptr<const BlockNames::List> blocks;
    std::shared_ptr<Data> recorded;
    std::string format;
    // Borrow mapped bytes under the recording registry lock. No pointer
    // to game memory is retained when that lock is released.
    std::function<std::span<const unsigned char>()> mapped;
    // A null destination only checks whether this game view is current.
    std::function<bool(ImagePixels *)> gamePixels;
    // Shows the pictures of a file that plays. It has no image of its own.
    std::shared_ptr<VideoSource> video;
    std::function<float()> filterLookup;
    u32 identity{},imageHash{};
    uint64_t imageDifference{};
    uint64_t imageViewSerial{};
    uint64_t texelViewSerial{};
    uint64_t bufferSerial{},bindingOffset{},bindingLength{};
    // Resource description queries use the whole allocation. Immutable
    // file-backed buffers cache their size until the script is reloaded.
    mutable uint64_t bufferBytes{};
    uint64_t buffer_size() const;
    void identify_game_view(uint64_t serial, uint64_t offset=0, uint64_t size=0);
    u32 stride{}, sourceStride{}, width{}, height{}, mips=1;
    // Texture array size of the allocation, even for a single-layer view.
    // Zero means the descriptor is unavailable. Volumes have no array.
    static constexpr u32 noArray=UINT32_MAX;
    u32 layers{};
    uint64_t revision{};
    // Names immutable bytes that several of these objects share. Zero for
    // everything else, and again after any write.
    uint64_t content{};
    // Rarely used. Every wrapper is constructed, so stay free of allocations.
    std::vector<std::pair<u32,std::shared_ptr<Data>>> converted;
    bool image{},opaqueBlank{},fileInspected{},structured{},privateColor{},argumentSource{};
    // Mapped reads come from the game's own allocation, never from bytes
    // that belong to a single recording.
    bool gameMemory{};
    // gamePixels yields an image that the runtime keeps, not the game. It
    // never changes, so any pass may sample it at any time.
    bool ownPixels{};
    // Zero means no comparison data. Zero itself is a valid dHash.
    uint8_t differenceFormat{};
    bool load();
    void dimensions();
    void before_write();
    // For descriptions that a draw creates and soon drops again.
    template<class... Args> static std::shared_ptr<Data> make(Args &&...args) {
        return std::allocate_shared<Data>(Recycled<Data>{},std::forward<Args>(args)...);
    }
};
struct View {
    std::shared_ptr<Data> data;
    size_t offset{}, length{};
    int16_t original = -1;
    uint16_t viewFormat{};
    float filter{};
    explicit operator bool() const { return data || original >= 0; }
    size_t size() const;
    u32 index_width() const {
        if (!data) return 0;
        if (data->format=="r16_uint") return 2;
        if (data->format=="r32_uint") return 4;
        return data->stride==2 || data->stride==4?data->stride:0;
    }
    std::span<const unsigned char> read() const;
    std::span<unsigned char> write() const;
    View copy() const;
    // The same result from bytes that the caller has already read.
    View copy(std::shared_ptr<Bytes> bytes) const;
    View record() const;
    View repack(u32 stride) const;
    bool operator==(const View &) const = default;
};
// The EFMI instance record is queried for position, bone indices and
// finally copied to a replacement CB during the same indexed draw. Each
// separate read of device memory costs a round trip, so keep the last one.
struct InstanceWindow {
    static constexpr size_t size=256;
    std::shared_ptr<Data> source;
    size_t offset{};
    std::array<unsigned char,size> bytes;
    std::span<const unsigned char> read(const View &region);
};
// Preserve constant-time slot access and the original register order.
// A null assignment still counts as a touch and must be reset next draw.
template<size_t N> class SlotTable {
    std::array<View,N> entries{};
    std::array<uint64_t,(N+63)/64> touched{};
public:
    static constexpr size_t size() {return N;}
    const View &operator[](size_t i) const {return entries[i];}
    View &operator[](size_t i) {
        touched[i/64]|=uint64_t{1}<<(i%64);
        return entries[i];
    }
    void each(auto visit) const {
        for (u32 word=0;word<touched.size();++word)
            for (auto bits=touched[word];bits;bits&=bits-1) {
                const auto index=64u*word+std::countr_zero(bits);
                visit(index,entries[index]);
            }
    }
    void clear() {
        each([&](u32 i,const View &){entries[i]={};});
        touched={};
    }
};

struct Slots {
    View ib;
    SlotTable<16> vb,vsCB,psCB;
    SlotTable<128> vs,ps;
    bool wideBlend{};
    void clear() {
        ib={};wideBlend=false;
        vb.clear();vsCB.clear();psCB.clear();vs.clear();ps.clear();
    }
};
// Scripts address a dense register file. An emitted draw only needs the
// resources actually referenced by that draw.
struct DrawSlots {
    enum Stage { VertexConstants, PixelConstants, VertexViews, PixelViews };
    static int16_t source_slot(Stage stage,u32 slot) {
        constexpr int16_t bases[]{32,48,64,192};
        return int16_t(bases[stage]+slot);
    }
    static bool changed(const View &v,Stage stage,u32 slot) {
        return v.data && (v.original!=source_slot(stage,slot) || v.offset || (v.data->texelViewSerial && v.viewFormat) ||
            (v.data->bindingLength && v.length!=v.data->bindingLength));
    }
    struct Binding { Stage stage; u32 slot; View view; };
    View ib;
    std::array<View,16> vb{};
    std::vector<Binding,Recycled<Binding>> bindings;
    bool wideBlend{};
    DrawSlots(const Slots &slots);
    void bind(Stage stage,u32 slot,const View &value);
    const View &get(Stage stage,u32 slot) const;
};
struct Compute {
    std::array<View, 16> cb{}, uav{};
    std::array<View, 128> inputs{};
    std::array<float, 256*4> params{};
    std::array<u32,3> groups{};
    // A backend may execute all the alternating passes, or just this one.
    struct Iterations {u32 count{},input{},output{};bool completed{};} iterations;
};
}
