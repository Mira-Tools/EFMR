#include "image_prewarm.h"
#include <windows.h>

namespace ef {
namespace {
constexpr uint32_t signature=0x31495045; // EPI1
constexpr size_t capacity=1024;
struct Header {uint32_t magic,count,checksum;};
}

std::unique_ptr<DecodedImage> DecodedImage::read(const std::filesystem::path &file,FileTextures::Probe probe) {
    using Clock=std::chrono::steady_clock;
    const auto begin=Clock::now();
    auto image=std::make_unique<DecodedImage>();
    image->probe=std::move(probe);
    if (!read_pixels(file,image->pixels,[&](size_t bytes) {
        if (bytes>64ull*1024*1024) return std::span<unsigned char>{};
        image->bytes=bytes;
        image->storage=std::make_unique_for_overwrite<unsigned char[]>(bytes);
        return std::span(image->storage.get(),bytes);
    })) return {};
    image->probe.workerNs=std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-begin).count();
    return image;
}

void ImagePrewarm::open(const Path &base) {
    if (base.empty()) return;
    file=base/"ShaderCache"/"EFMR"/"ImageHints.bin";
    auto source=open_binary(file);
    Header h{};
    if (!source || std::fread(&h,sizeof(h),1,source.get())!=1 || h.magic!=signature ||
        !h.count || h.count>capacity) return;
    history.resize(h.count);
    const auto size=sizeof(Pair)*history.size();
    if (std::fread(history.data(),1,size,source.get())!=size || std::fgetc(source.get())!=EOF ||
        h.checksum!=crc32c(history.data(),size)) history.clear();
}

ImagePrewarm::~ImagePrewarm() {
    if (file.empty() || learned.empty()) return;
    try {
        // Retain hints for scenes that this session did not revisit.
        for (auto p:history) if (!seen.contains(p.trigger) && learned.size()<capacity) learned.push_back(p);
        std::filesystem::create_directories(file.parent_path());
        auto temp=file;
        temp+=L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
        BinaryFile output;
        std::FILE *raw{};
        if (_wfopen_s(&raw,temp.c_str(),L"wbx")) return;
        output.reset(raw);
        const auto size=sizeof(Pair)*learned.size();
        const Header h{signature,uint32_t(learned.size()),crc32c(learned.data(),size)};
        const bool ok=std::fwrite(&h,sizeof(h),1,raw)==1 && std::fwrite(learned.data(),1,size,raw)==size;
        if (std::fclose(output.release()) || !ok || !MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING))
            DeleteFileW(temp.c_str());
    } catch (...) { /* Optional cold-start hints. */ }
}

void ImagePrewarm::resolve(const std::function<Path(uint64_t)> &lookup) {
    plan.clear();
    for (auto [trigger,target]:history) {
        auto path=lookup(target);
        if (!path.empty() && plan[trigger].size()<2) plan[trigger].push_back(std::move(path));
    }
}

void ImagePrewarm::reset() {
    // F10 must not join speculative workers on the rendering thread.
    // Old jobs own only their path, read lock and temporary pixel storage.
    plan.clear();seen.clear();queued.clear();recent.clear();
    for (auto &job:jobs) job.until={};
    expire();
}

void ImagePrewarm::expire() {
    if (!active) return;
    const auto now=Clock::now();
    for (auto &job:jobs) if (job.future.valid() && job.until<=now &&
            job.future.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        job={};--active;
    }
}

void ImagePrewarm::visit(const Path &path) {
    if (file.empty() || seen.size()>=4096) return;
    const auto key=std::filesystem::hash_value(path);
    if (!seen.insert(key).second) return;
    const auto now=Clock::now();
    if (recent.size()>=16) recent.erase(recent.begin());
    recent.push_back({key,now});
    const auto it=plan.find(key);
    if (it==plan.end()) return;
    expire();
    for (const auto &target:it->second) {
        if (!free_slots()) break;
        const auto id=std::filesystem::hash_value(target);
        if (seen.contains(id) || !queued.insert(id).second) continue;
        auto slot=std::find_if(jobs.begin(),jobs.end(),[](const Job &j){return !j.future.valid();});
        try {
            slot->path=target;
            slot->until=now+std::chrono::seconds(2);
            slot->future=std::async(std::launch::async,[target]()->std::unique_ptr<DecodedImage> {
                FileTextures::Probe probe;
                probe.open(target);
                if (!probe.stream || !probe.version) return {};
                auto image=DecodedImage::read(target,std::move(probe));
                if (image) image->probe.stream.reset();
                return image;
            });
            ++active;
        } catch (const std::system_error &) {break;}
    }
}

void ImagePrewarm::remember(const Path &path) {
    if (recent.empty()) return;
    const auto key=std::filesystem::hash_value(path);
    const auto since=Clock::now()-std::chrono::seconds(2);
    // Associate a small set of preceding shader/image requests with their
    // next two costly PNGs. Never scan directories or predict every outfit.
    for (auto &a:recent) if (a.key!=key && a.time>=since && a.count<2 && learned.size()<capacity) {
        learned.push_back({a.key,key});
        ++a.count;
    }
}

bool ImagePrewarm::pending(const Path &path) const {
    for (const auto &job:jobs) if (job.future.valid() && job.until!=Clock::time_point{} && job.path==path)
        return true;
    return false;
}

std::unique_ptr<DecodedImage> ImagePrewarm::take(const Path &path,const FileVersion &version) {
    for (auto &job:jobs) if (job.future.valid() && job.until!=Clock::time_point{} && job.path==path) {
        --active;
        try {
            auto image=job.future.get();
            if (image && image->probe.version==version) return image;
        } catch (...) { /* Retry synchronously on the normal path. */ }
        break;
    }
    return {};
}
}
