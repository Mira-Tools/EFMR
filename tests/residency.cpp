#include "compute/composed_images.h"
#include "compute/file_textures.h"
#include "compute/image_prewarm.h"
#include "compute/tiled_images.h"
#include "vulkan/draw/file_meshes.h"
#include "vulkan/frame/memory_budget.h"
#include "vulkan/api.h"
#include <cstring>
#include <fstream>
#include <iostream>

#define CHECK(x) do {if (!(x)) {std::cerr<<"Failed at "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)
using namespace ef;
namespace {
constexpr uint64_t MiB=1ull<<20;
std::shared_ptr<Texture> image() {
    auto t=std::make_shared<Texture>();
    t->width=t->height=4096;t->mips=1;
    t->format=VK_FORMAT_R8G8B8A8_UNORM;
    t->allocation=t->full=64*MiB;
    return t;
}

// Handles only have to be distinguishable from null here.
std::shared_ptr<Texture> composed(uint64_t used) {
    auto t=image();
    t->composed=true;
    t->lastSampleMs=used;
    t->image=reinterpret_cast<VkImage>(uintptr_t(1));
    t->destroy=[](VkDevice,VkImage,const VkAllocationCallbacks *){};
    return t;
}
void park(Texture &t) {
    t.release_image();
    t.parked.bytes=t.allocation;
}

int composed_images() {
    constexpr uint64_t limit=8192*MiB,target=limit-limit/10,room=4096*MiB;
    ComposedImages images;
    std::vector<std::shared_ptr<Texture>> all;
    for (uint64_t used:{5000,1000,190000,3000}) images.add(all.emplace_back(composed(used)));
    auto take=[&](uint64_t now) {
        auto t=images.next(now);
        if (t) park(*t);
        return t;
    };
    const uint64_t now=200000;
    // An empty card keeps everything, however old.
    images.budget(now,limit/2,limit,0,room);
    CHECK(!images.next(now));
    // Without pressure only long unused images leave, the oldest first.
    images.budget(now,limit/2+1,limit,0,room);
    CHECK(take(now)==all[1] && take(now)==all[3] && take(now)==all[0] && !take(now));
    auto totals=images.totals();
    CHECK(totals.images==1 && totals.bytes==64*MiB && totals.parked==3 && totals.parkedBytes==192*MiB);

    // A shortage reaches more recent images, but moves no more than needed.
    // File images that are already due for release count towards it.
    all.clear();
    for (uint64_t used:{120000,130000,139000,141000}) images.add(all.emplace_back(composed(used)));
    images.budget(now,target+65*MiB,limit,65*MiB,room);
    CHECK(!images.next(now));
    images.budget(now,target+65*MiB,limit,0,room);
    CHECK(take(now)==all[0] && take(now)==all[1] && !take(now));
    images.budget(now,target+1024*MiB,limit,0,room);
    CHECK(take(now)==all[2] && !take(now) && all[3]->resident());

    // Neither a running command nor a later use may lose its image.
    all.clear();
    for (uint64_t used:{1000,2000,3000}) images.add(all.emplace_back(composed(used)));
    auto lease=Texture::lease(all[0]);
    CHECK(lease==all[0] && all[0]->leased() && Texture::lease(lease)==lease);
    images.budget(now,limit,limit,0,room);
    all[1]->lastSampleMs=now;
    CHECK(take(now)==all[2] && !take(now));
    // The lease alone keeps the texture alive and then releases it.
    std::weak_ptr<Texture> dropped=all[0];
    all[0].reset();
    CHECK(!dropped.expired());
    lease.reset();
    CHECK(dropped.expired());
    // Ordinary images have no separate lease and keep their owner count.
    auto plain=image();
    CHECK(Texture::lease(plain)==plain && !plain->leased());

    // System memory runs out before the shortage ends.
    all.clear();
    for (uint64_t used:{1000,2000,3000}) images.add(all.emplace_back(composed(used)));
    images.budget(now,limit,limit,0,130*MiB);
    CHECK(take(now)==all[0] && take(now)==all[1] && !take(now));
    images.budget(now,limit,limit,0,0);
    CHECK(!images.next(now));
    images.budget(now,limit,limit,0,room);
    images.postpone();
    CHECK(!images.next(now));
    all.clear();
    images.budget(now,limit,limit,0,room);
    totals=images.totals();
    CHECK(!totals.images && !totals.parked && !images.next(now));
    return 0;
}

int tiled_blocks() {
    // Eight blocks of 128x128 texels: empty, a, b, a / c, c, d, empty.
    constexpr u32 width=512,height=256;
    Bytes pixels(size_t(width)*height*4);
    auto fill=[&](u32 x,u32 y,u32 seed) {
        for (u32 j=0;j<128;++j) for (u32 i=0;i<128;++i) {
            const u32 value=seed+(seed>90?0:j*128+i);
            std::memcpy(pixels.data()+((size_t(y)*128+j)*width+x*128+i)*4,&value,4);
        }
    };
    fill(1,0,7);fill(2,0,8);fill(3,0,7);
    fill(0,1,99);fill(1,1,99);fill(2,1,9);
    VkBufferImageCopy level{};
    level.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
    level.imageExtent={width,height,1};
    const std::span levels(&level,1);
    const auto plan=plan_blocks(VK_FORMAT_R8G8B8A8_UNORM,{128,128,1},levels,pixels);
    CHECK(plan && plan->blocks==8 && plan->stored==4 && plan->bytes()==256u<<10);
    CHECK(plan->binds.size()==5 && plan->copies.size()==3);
    const auto &ab=plan->binds[0],&again=plan->binds[1],&c=plan->binds[2],&repeat=plan->binds[3],&d=plan->binds[4];
    CHECK(ab.offset.x==128 && ab.extent.width==256 && !ab.memoryOffset && again.offset.x==384 && !again.memoryOffset);
    CHECK(c.offset.y==128 && !c.offset.x && c.memoryOffset==2*BlockPlan::block && repeat.memoryOffset==c.memoryOffset);
    CHECK(d.offset.x==256 && d.memoryOffset==3*BlockPlan::block && d.extent.width==128);
    CHECK(plan->copies[0].imageExtent.width==256 && plan->copies[0].bufferOffset==512 && plan->copies[0].bufferRowLength==width);
    CHECK(plan->copies[2].bufferOffset==(128ull*width+256)*4 && plan->copies[2].imageOffset.x==256);
    // One differing texel keeps a block apart.
    pixels[((127*width)+3*128+127)*4]^=1;
    CHECK(plan_blocks(VK_FORMAT_R8G8B8A8_UNORM,{128,128,1},levels,pixels)->stored==5);
    // Four texels share one element in block formats, 64 KiB cover 256x256.
    Bytes blocks(size_t(512/4)*(256/4)*16,1);
    level.imageExtent={512,256,1};
    const auto compressed=plan_blocks(VK_FORMAT_BC7_UNORM_BLOCK,{256,256,1},levels,blocks);
    CHECK(compressed && compressed->blocks==2 && compressed->stored==1 && compressed->binds[1].offset.x==256);
    // Neither a partial block nor a truncated level can be planned.
    level.imageExtent={500,256,1};
    CHECK(!plan_blocks(VK_FORMAT_R8G8B8A8_UNORM,{128,128,1},levels,pixels));
    level.imageExtent={width,height,1};
    CHECK(!plan_blocks(VK_FORMAT_R8G8B8A8_UNORM,{128,128,1},levels,std::span(pixels).first(pixels.size()-4)));
    CHECK(!plan_blocks(VK_FORMAT_R8G8B8A8_UNORM,{64,64,1},levels,pixels));

    // A lease keeps the storage that was current when it was taken.
    static std::vector<uintptr_t> destroyed;
    destroyed.clear();
    auto t=composed(0);
    t->destroy=[](VkDevice,VkImage image,const VkAllocationCallbacks *){destroyed.push_back(uintptr_t(image));};
    auto next=[&](uintptr_t id) {
        auto storage=t->storage_handles();
        storage.image=reinterpret_cast<VkImage>(id);
        storage.tiled=1;
        return storage;
    };
    auto first=Texture::lease(t);
    t->adopt(next(2),16*MiB);
    CHECK(t->allocation==16*MiB && t->tiled==1 && !t->leased() && destroyed.empty());
    auto second=Texture::lease(t);
    first.reset();
    CHECK(destroyed==std::vector<uintptr_t>{1} && t->leased());
    second.reset();
    t->adopt(next(3),8*MiB);
    CHECK((destroyed==std::vector<uintptr_t>{1,2}));
    t.reset();
    CHECK((destroyed==std::vector<uintptr_t>{1,2,3}));
    return 0;
}

int reload_meshes() {
    struct Mesh { Bytes bytes; unsigned maximum{}; };
    FileMeshes<Mesh> files;
    namespace fs=std::filesystem;
    const auto dir=fs::absolute("residency-case");
    fs::create_directories(dir);
    const auto path=dir/"mesh.vb";
    auto write=[&](const char *text){std::ofstream(path,std::ios::binary)<<text;};
    auto create=[](const Data &data){return std::make_shared<Mesh>(*data.bytes);};
    write("abc");
    const auto stamp=fs::last_write_time(path);
    Data first,alias,again,updated,missing;
    first.file=updated.file=missing.file=path;
    // Equivalent separators must find the same resident mesh and bounds,
    // including the first lookup after a reload.
    alias.file=again.file=fs::path(dir.native()+L"//mesh.vb");
    auto pinned=files.get(first,create);
    CHECK(pinned && files.get(alias,create)==pinned && !alias.bytes);
    pinned->maximum=42;
    files.reload(100);
    auto same=files.get(again,create);
    CHECK(same==pinned && same->maximum==42 && files.reused==1 && files.savedBytes==3);
    CHECK(files.get(again,create)==pinned && files.reused==1);
    files.reload(150);
    write("abd");
    fs::last_write_time(path,stamp);
    auto current=files.get(updated,create);
    CHECK(current && current!=pinned && files.changed==1 && files.uploaded==6 && !current->maximum);
    CHECK(current->bytes.back()=='d' && pinned->bytes.back()=='c');
    files.reload(200);
    write("");
    CHECK(!files.get(missing,create));
    std::weak_ptr stale=current;
    current.reset();
    files.expire(201,false); CHECK(!stale.expired());
    files.expire(202,true); CHECK(stale.expired());
    write("new");
    auto fresh=files.get(missing,create);
    CHECK(fresh && fresh->bytes.front()=='n');
    files.reload(210);
    stale=fresh;fresh.reset();
    files.expire(330,false);
    CHECK(stale.expired() && pinned->maximum==42);
    return 0;
}

int shared_meshes() {
    struct Mesh { Bytes bytes; };
    FileMeshes<Mesh> files;
    auto pool=std::make_shared<FileBuffers>();
    namespace fs=std::filesystem;
    const auto dir=fs::absolute("residency-shared");
    fs::create_directories(dir);
    auto view=[&](const char *name,unsigned char value) {
        View v{std::make_shared<Data>()};
        v.data->file=dir/name;
        v.data->fileBuffers=pool;
        std::string s(8192,'a');
        s[3000]=char(value);
        std::ofstream(v.data->file,std::ios::binary).write(s.data(),s.size());
        return v;
    };
    auto create=[](const Data &d){return std::make_shared<Mesh>(*d.bytes);};
    auto a=view("a.buf",4),b=view("b.ib",4),c=view("c.buf",7);
    auto first=files.get(*a.data,create);
    CHECK(first && files.get(*b.data,create)==first && a.data->bytes==b.data->bytes);
    CHECK(files.get(*c.data,create)!=first && c.read()[3000]==7);
    CHECK(files.shared==1 && files.sharedBytes==8192 && pool->shared==1 && pool->savedBytes==8192);
    CHECK(files.uploaded==16384);
    auto recorded=b.record();
    b.write()[3000]=9;
    CHECK(recorded.read()[3000]==4 && a.read()[3000]==4 && b.read()[3000]==9);
    CHECK(!files.get(*b.data,create) && first->bytes[3000]==4);
    auto single=view("single.buf",1);
    const auto *original=single.read().data();
    auto pending=single.write();
    CHECK(pending.data()==original);
    auto late=view("late.buf",1);
    CHECK(late.read()[3000]==1);
    pending[3000]=5;
    CHECK(late.read()[3000]==1);
    auto copy=late.copy();
    late={};
    auto window=copy.write();
    auto untouched=view("untouched.buf",1);
    CHECK(untouched.read()[3000]==1);
    window[3000]=3;
    CHECK(untouched.read()[3000]==1);
    files.reload(1);
    pool=std::make_shared<FileBuffers>();
    // Writing a file again, even with the same bytes, is a new version.
    auto edited=view("a.buf",6);
    View other{std::make_shared<Data>()};
    other.data->file=dir/"b.ib";
    other.data->fileBuffers=pool;
    CHECK(files.get(*edited.data,create)!=first && files.get(*other.data,create)==first);
    CHECK(files.changed==1 && files.reused==1);
    files.clear();
    CHECK(files.get(*other.data,create)!=first && files.shared==0);
    return 0;
}

int released_meshes() {
    struct Mesh { Bytes bytes; };
    FileMeshes<Mesh> files;
    namespace fs=std::filesystem;
    const auto path=fs::absolute("residency-case/released.buf");
    fs::create_directories(path.parent_path());
    {
        std::string s(1<<17,'a');
        s[100]='b';
        std::ofstream(path,std::ios::binary).write(s.data(),s.size());
    }
    View v{std::make_shared<Data>()};
    v.data->file=path;v.data->stride=4;
    auto create=[](const Data &d){return std::make_shared<Mesh>(*d.bytes);};
    const auto snapshot=v.record();
    files.expire(1,false);
    const auto pinned=files.get(*snapshot.data,create);
    CHECK(pinned && snapshot.data->bytes && v.read()[100]=='b');
    auto rest=[&](unsigned n) {while (n--) v.data->rest();};
    // Any read starts the wait again. Asking for the size does not.
    rest(Data::rested-1);
    CHECK(v.data->bytes && snapshot.data->bytes && v.read().size()==1<<17);
    rest(Data::rested);
    CHECK(!v.data->bytes && !snapshot.data->bytes);
    CHECK(v.size()==1<<17 && snapshot.size()==1<<17 && !v.data->bytes && !snapshot.data->bytes);
    CHECK(files.get(*snapshot.data,create)==pinned && files.get(*v.data,create)==pinned && !snapshot.data->bytes);
    View window{v.data,96,16};
    CHECK(window.read().size()==16 && window.read()[4]=='b' && v.data->bytes);
    // A modified resource and a small file keep their only copy.
    v.write()[0]='c';
    rest(40);
    CHECK(v.read()[0]=='c' && !files.get(*v.data,create));

    // Memory pressure drops an upload that no draw has used for a minute.
    std::weak_ptr stale=pinned;
    files.expire(files.idle,true);
    CHECK(files.get(*snapshot.data,create)==pinned && !files.dropped);
    files.expire(3*files.idle,false);
    CHECK(!files.dropped);
    files.expire(3*files.idle,true);
    CHECK(files.dropped==1 && files.get(*snapshot.data,create)!=pinned && files.get(*snapshot.data,create)->bytes[100]=='b');
    return 0;
}

int shared_images() {
    FileTextures files;
    const FileVersion version{4,9,8,1,2,3,42};
    Data first,other,color;
    first.file="a.dds";other.file="b.dds";color.file="c.dds";
    color.format="r8g8b8a8_unorm_srgb";
    files.add(first,image(),version);
    FileTextures::Probe missing,source;
    source.version=version;
    CHECK(!files.alias(other,missing) && !files.alias(color,source) && !files.alias(other,source,1024));
    auto pin=files.alias(other,source);
    CHECK(pin && pin==first.uploaded() && files.bytes==64*MiB && files.shared==1);
    files.frame(3500);
    files.budget(1100*MiB,1000*MiB,1600*MiB);
    files.frame(3600);
    CHECK(!files.evicted && other.uploaded()==pin);
    pin.reset();
    files.budget(1100*MiB,1000*MiB,1600*MiB);
    files.frame(3700);
    CHECK(files.evicted==1 && !files.bytes && files.freed==64*MiB);
    CHECK(!other.uploaded() && !first.uploaded() && !files.alias(other,source));
    return 0;
}

int independent_images(bool journal) {
    namespace fs=std::filesystem;
    const auto root=fs::absolute("residency-case");
    fs::create_directories(root);
    Data a,b,c;
    a.file=root/"first.dds";b.file=root/"copy.dds";c.file=root/"different.dds";
    Bytes pixels(65536,0);
    auto save=[&](Data &d) {
        std::ofstream(d.file,std::ios::binary).write(reinterpret_cast<char *>(pixels.data()),pixels.size());
    };
    save(a);save(b);
    pixels[4096]=1; // outside every sampled window
    save(c);
    FileTextures files;
    auto load=[&](Data &d) {
        FileTextures::Probe probe;
        probe.open(d.file);
        if (!journal) probe.version={};
        if (auto hit=files.alias(d,probe)) return hit;
        auto t=image();
        files.add(d,t,probe.version,0,probe.stamp);
        return t;
    };
    auto pin=load(a);
    CHECK(load(b)==pin && files.bytes==64*MiB);
    // The source path now has c's contents. A byte comparison against
    // the new file cannot establish what the original upload contained.
    save(a);
    CHECK(load(c)!=pin && files.bytes==128*MiB);
    files.frame(3000);
    files.budget(1100*MiB,1000*MiB,1600*MiB);
    files.frame(3100);
    CHECK(files.evicted==1 && files.bytes==64*MiB && files.get(b)==pin);
    pin.reset();
    files.frame(6000);
    files.budget(1100*MiB,1000*MiB,1600*MiB);
    files.frame(6100);
    CHECK(files.evicted==2 && !files.bytes && !a.uploaded() && !b.uploaded());
    CHECK(load(a) && files.bytes==64*MiB);
    return 0;
}

int transparent_images() {
    namespace fs=std::filesystem;
    const auto path=fs::absolute("residency-case/clear.png");
    fs::create_directories(path.parent_path());
    FileTextures files;
    ImagePixels info;
    info.width=info.height=512;
    info.format=VK_FORMAT_R8G8B8A8_SRGB;
    info.levels.resize(1);
    Bytes rgba(MiB,0),encoded;
    const auto read=[&](const char *suffix,ImagePixels &result) {
        std::ofstream(path,std::ios::binary)<<"\x89PNG\r\n\x1a\n"<<suffix;
        FileTextures::Probe probe;
        probe.open(path);
        return files.transparent_source(probe,encoded,result);
    };
    ImagePixels found;
    CHECK(!read("abc",found) && !encoded.empty());
    rgba[rgba.size()-2]=1; // zero alpha alone is insufficient
    CHECK(!files.remember_transparent(encoded,info,rgba.data()));
    rgba[rgba.size()-2]=0;
    info.levels.resize(2);
    CHECK(!files.remember_transparent(encoded,info,rgba.data()));
    info.levels.resize(1);
    CHECK(files.remember_transparent(encoded,info,rgba.data()));
    CHECK(!read("abe",found));
    CHECK(read("abc",found) && found.width==512 && found.height==512 &&
          found.format==info.format && found.levels.size()==1 && found.bytes.empty());
    files.clear();
    CHECK(!read("abc",found));
    return 0;
}

int pressure_images() {
    FileTextures files;
    Data expensive,medium,reused,a,b;
    expensive.file="slow.png";medium.file="medium.png";reused.file="visible.dds";a.file="a.dds";b.file="b.dds";
    files.frame(1);
    files.add(expensive,image(),{},0,{},40'000'000);
    files.add(reused,image());
    files.frame(20);
    CHECK(files.get(reused));
    files.add(a,image());
    files.frame(50);
    files.add(b,image());
    files.add(medium,image(),{},0,{},18'000'000);
    files.frame(3000);
    files.budget(1900*MiB,2000*MiB,4000*MiB);
    files.frame(3010);
    CHECK(!a.uploaded() && b.uploaded() && reused.uploaded() && expensive.uploaded());
    files.frame(3020);
    CHECK(!b.uploaded() && reused.uploaded() && expensive.uploaded());
    files.budget(1900*MiB,2000*MiB,4000*MiB);
    files.frame(3030);
    CHECK(!medium.uploaded() && reused.uploaded() && expensive.uploaded());
    files.frame(3040);
    CHECK(!reused.uploaded() && expensive.uploaded());
    files.budget(2400*MiB,2000*MiB,4000*MiB);
    files.frame(3050);
    CHECK(!expensive.uploaded() && !files.bytes);
    return 0;
}

int prewarm_images() {
    namespace fs=std::filesystem;
    const auto root=fs::absolute("residency-prewarm");
    fs::create_directories(root);
    const auto shader=root/"first.hlsl",path=root/"next.png";
    // One texel using the DDS header path keeps the worker test independent
    // of machine-specific WIC codecs. The read lock cannot outlive a job.
    std::array<u32,33> dds{};
    dds[0]=0x20534444;dds[1]=124;dds[3]=dds[4]=1;dds[19]=dds[22]=32;dds[23]=255;dds[32]=23;
    std::ofstream(path,std::ios::binary).write(reinterpret_cast<char *>(dds.data()),sizeof(dds));
    const auto version=file_version(path);
    {
        ImagePrewarm record;
        record.open(root);
        record.visit(shader);
        record.visit(path);
        record.remember(path,40'000'000);
    }
    ImagePrewarm warm;
    warm.open(root);
    warm.resolve([](uint64_t) {return fs::path{};});
    warm.visit(shader);
    CHECK(!warm.pending(path)); // no current declaration
    const auto start=[&] {
        warm.reset();
        warm.resolve([&](uint64_t key){return key==fs::hash_value(path)?path:fs::path{};});
        warm.visit(shader);
    };
    start();
    CHECK(warm.pending(path) && warm.free_slots()==1);
    auto changed=version;
    ++changed.usn;
    CHECK(!warm.take(path,changed) && warm.free_slots()==2);
    start();
    auto image=warm.take(path,version);
    CHECK(!warm.pending(path) && warm.free_slots()==2);
    if (version) CHECK(image && !image->probe.stream && image->bytes==4 && image->storage[0]==23);
    else CHECK(!image);
    start();
    warm.reset();
    CHECK(!warm.pending(path) && !warm.take(path,version));
    return 0;
}

int idle_images() {
    namespace fs=std::filesystem;
    const auto root=fs::absolute("residency-idle");
    fs::create_directories(root);
    FileTextures files;
    files.frame(100);
    std::array<Data,11> data;
    bool journal=true;
    for (size_t i=0;i<data.size();++i) {
        auto &d=data[i];
        d.file=root/(std::to_string(i)+".dds");
        std::ofstream(d.file)<<"original";
        const auto version=file_version(d.file);
        journal=journal && bool(version);
        auto t=image();
        if (i==6) t->allocation=4*MiB;
        files.add(d,t,i==8?FileVersion{}:version,0,{},i==7?12'000'001:1'000'000);
    }
    auto pinned=data[4].uploaded();
    files.frame(300);
    CHECK(files.get(data[5])); // used again in a different frame
    const auto sample=[&] {files.budget(3000*MiB,12000*MiB,16000*MiB);};
    files.frame(170000);
    sample();
    files.frame(170001);
    CHECK(!files.evicted && files.bytes==644*MiB);

    files.frame(200000);
    sample();
    std::ofstream(data[2].file)<<"changed";
    fs::remove(data[3].file);
    CHECK(files.get(data[9])); // reused between sample and release
    auto late=data[10].uploaded();
    for (unsigned f=1;f<=20;++f) {
        const auto before=files.evicted;
        files.frame(200000+f);
        CHECK(files.evicted<=before+1 && files.bytes>=512*MiB);
    }
    if (journal) {
        CHECK(files.evicted==2 && files.freed==128*MiB && files.bytes==516*MiB);
        CHECK(!data[0].uploaded() && !data[1].uploaded());
    }
    for (size_t i=2;i<data.size();++i) CHECK(data[i].uploaded());
    return 0;
}

int reload_images() {
    FileTextures files;
    // An F10 that only changes menu scripts should not upload an
    // unchanged texture again. Look up each resident file at most once.
    namespace fs=std::filesystem;
    auto dir=fs::absolute("residency-case");
    fs::create_directories(dir);
    const auto path=dir/"source.dds",swap=dir/"new.dds";
    std::ofstream(path)<<"one";
    auto time=fs::last_write_time(path);
    Data first,second,third,explicitColor;
    explicitColor.format="r8g8b8a8_unorm_srgb";
    first.file=second.file=third.file=explicitColor.file=path;
    auto version=file_version(path);
    files.add(first,image());
    auto old=first.uploaded();
    files.reload();
    CHECK(!files.get(first) && old && !files.bytes);
    if (!version) {fs::remove(path);return 0;}
    {
        // A second path is replaced between reloads. Revalidating the
        // original first must not let the replaced path skip its own check.
        FileTextures aliases;
        Data a,b;
        a.file=path;
        b.file=swap;
        aliases.add(a,image(),version);
        FileTextures::Probe original;
        original.version=version;
        auto pin=aliases.alias(b,original);
        std::ofstream(swap)<<"two";
        aliases.reload();
        CHECK(aliases.get(a)==pin && !aliases.get(b) && !b.uploaded());
        CHECK(aliases.invalidated==1 && aliases.bytes==64*MiB);
        aliases.add(b,image(),file_version(swap));
        CHECK(aliases.get(b)!=pin && aliases.bytes==128*MiB);
    }
    files.add(first,image(),version);
    auto pinned=first.uploaded();
    files.reload();
    CHECK(!files.revalidated && files.bytes==64*MiB);
    CHECK(files.get(second)==pinned && files.revalidated==1);
    CHECK(files.get(third)==pinned && files.revalidated==1);
    CHECK(!files.get(explicitColor));

    // Keep both the length and write time, but replace the file itself.
    std::ofstream(swap)<<"two";
    fs::last_write_time(swap,time);
    fs::rename(swap,path);
    CHECK(files.get(second)==pinned);
    files.reload();
    CHECK(!files.get(first) && !files.get(second) && files.invalidated==1);
    CHECK(!files.bytes && pinned);
    files.add(second,image(),file_version(path));
    CHECK(files.get(third)==second.uploaded() && second.uploaded()!=pinned);
    // An in-place change with a restored mtime must also invalidate.
    std::ofstream(path)<<"six";
    fs::last_write_time(path,time);
    files.reload();
    CHECK(!files.get(third) && files.invalidated==2 && !files.bytes);
    files.add(third,image(),file_version(path));
    files.reload();
    files.frame(18000);
    files.budget(1100*MiB,1000*MiB,1600*MiB);
    fs::remove(path);
    CHECK(!files.get(first) && !files.bytes && files.invalidated==3);
    files.frame(18001);

    std::ofstream(path)<<"one";
    files.add(first,image(),file_version(path));
    files.reload();
    CHECK(files.bytes==64*MiB);
    files.reload();
    CHECK(!files.bytes && !first.uploaded());
    fs::remove(path);
    return 0;
}
}

int main() {
    FileTextures files;
    files.frame(100);
    Data a,b,explicitColor;
    a.file=b.file=explicitColor.file=L"same.dds";
    explicitColor.format="r8g8b8a8_unorm_srgb";
    files.add(a,image());
    CHECK(!files.get(explicitColor));
    CHECK(files.get(b)==a.uploaded() && b.width==4096 && b.format=="dxgi28");
    CHECK(files.bytes==64*MiB && files.shared==1);
    auto alias=b;
    auto recording=b.uploaded();
    files.frame(5000);
    files.budget(1100*MiB,1000*MiB,1600*MiB);
    files.frame(5010);
    CHECK(files.evicted==0 && recording==alias.uploaded());
    recording.reset();
    files.budget(1100*MiB,1000*MiB,1600*MiB);
    // A label or outfit reused after the sample is still live.
    CHECK(files.get(alias));
    files.frame(5020);
    CHECK(files.evicted==0);
    files.frame(8000);
    files.budget(350*MiB,1000*MiB,1600*MiB);
    files.frame(8010);
    CHECK(files.evicted==0);
    files.budget(950*MiB,1000*MiB,1600*MiB);
    files.frame(8020);
    CHECK(files.evicted==1 && !a.uploaded() && !b.uploaded() && !alias.uploaded());
    CHECK(files.bytes==0 && files.freed==64*MiB);
    files.add(a,image());
    auto edited=a;
    edited.texture=image();
    CHECK(edited.uploaded()!=files.get(a));
    recording=a.uploaded();
    files.clear();
    CHECK(recording && edited.uploaded() && !files.bytes);
    recording.reset();
    CHECK(!a.uploaded() && edited.uploaded());
    // A reduced material copy is its own entry. It keeps the file's own
    // description and never stands in for the full-size upload.
    Data material;
    material.file=L"same.dds";
    auto reduced=image();
    reduced->width=reduced->height=1024;
    files.add(material,reduced,{},1024);
    CHECK(!files.get(material) && files.get(material,1024)==reduced && !material.width && !material.uploaded());
    files.add(material,image());
    CHECK(files.get(material,1024)==reduced && material.width==4096);
    files.clear();
    reduced.reset();

    // No budget extension. Limit only reloadable images by heap size.
    for (int i=0;i<9;i++) {
        Data file;
        file.file=std::to_string(i)+".dds";
        files.add(file,image());
    }
    files.frame(11000);
    files.budget(0,0,6*64*MiB);
    files.frame(11010);
    CHECK(files.bytes==5*64*MiB);
    files.frame(11020);
    CHECK(files.bytes==64*MiB && files.peak==9*64*MiB);
    files.clear();

    CHECK(!shared_images());
    CHECK(!independent_images(true));
    CHECK(!independent_images(false));
    CHECK(!transparent_images());
    CHECK(!pressure_images());
    CHECK(!prewarm_images());
    CHECK(!idle_images());
    CHECK(!tiled_blocks());
    CHECK(!composed_images());
    CHECK(!reload_images());
    CHECK(!reload_meshes());
    CHECK(!shared_meshes());
    CHECK(!released_meshes());
    vk::MemoryBudget budget;
    VkPhysicalDeviceMemoryProperties props{};
    props.memoryHeapCount=3;
    props.memoryHeaps[0]={10000*MiB,0};
    props.memoryHeaps[1]={512*MiB,VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
    props.memoryHeaps[2]={8192*MiB,VK_MEMORY_HEAP_DEVICE_LOCAL_BIT};
    auto gpu=reinterpret_cast<VkPhysicalDevice>(1);
    budget.start(gpu,props,VK_API_VERSION_1_2);
    CHECK(budget.capacity==8192*MiB && !budget.gpu);
    vk::api.EnumerateDeviceExtensionProperties=[](VkPhysicalDevice,const char *,u32 *count,VkExtensionProperties *extensions) {
        *count=1;
        if (extensions) std::memcpy(extensions[0].extensionName,VK_EXT_MEMORY_BUDGET_EXTENSION_NAME,sizeof(VK_EXT_MEMORY_BUDGET_EXTENSION_NAME));
        return VK_SUCCESS;
    };
    vk::api.GetPhysicalDeviceMemoryProperties2=[](VkPhysicalDevice,VkPhysicalDeviceMemoryProperties2 *p) {
        p->memoryProperties.memoryHeapCount=3;
        for (u32 i:{1,2}) p->memoryProperties.memoryHeaps[i].flags=VK_MEMORY_HEAP_DEVICE_LOCAL_BIT;
        auto *stats=static_cast<VkPhysicalDeviceMemoryBudgetPropertiesEXT *>(p->pNext);
        stats->heapBudget[2]=7300*MiB;stats->heapUsage[2]=7100*MiB;
        stats->heapUsage[0]=900*MiB;stats->heapUsage[1]=100*MiB;
    };
    budget.start(gpu,props,VK_API_VERSION_1_2);
    CHECK(budget.due(12) && !budget.due(1011) && budget.due(1012));
    budget.sample();
    CHECK(budget.usage==7100*MiB && budget.limit==7300*MiB && budget.peak==budget.usage && budget.shared==900*MiB);
    CHECK(!budget.spare(1));
    budget.usage=6800*MiB;
    CHECK(budget.spare(32*MiB) && !budget.spare(64*MiB) && vk::MemoryBudget{}.spare(MiB));
}
