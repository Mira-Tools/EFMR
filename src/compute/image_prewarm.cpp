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

std::vector<ImagePrewarm::Pair> ImagePrewarm::snapshot() const {
    auto records=learned;
    // Retain hints for scenes that this session did not revisit.
    for (auto p:history) if (!seen.contains(p.trigger) && records.size()<capacity) records.push_back(p);
    return records;
}

bool ImagePrewarm::publish(const Path &file,const std::vector<Pair> &records) {
    try {
        std::filesystem::create_directories(file.parent_path());
        auto temp=file;
        temp+=L"."+std::to_wstring(GetCurrentProcessId())+L".tmp";
        std::FILE *raw{};
        if (_wfopen_s(&raw,temp.c_str(),L"wbx")) return false;
        const auto size=sizeof(Pair)*records.size();
        const Header h{signature,uint32_t(records.size()),crc32c(records.data(),size)};
        const bool ok=std::fwrite(&h,sizeof(h),1,raw)==1 && std::fwrite(records.data(),1,size,raw)==size;
        if (!std::fclose(raw) && ok && MoveFileExW(temp.c_str(),file.c_str(),MOVEFILE_REPLACE_EXISTING))
            return true;
        DeleteFileW(temp.c_str());
    } catch (...) {}
    return false;
}

ImagePrewarm::~ImagePrewarm() {
    if (learned.empty()) return;
    try {
        if (saving.valid() && !saving.get()) submitted=0;
        if (submitted!=learned.size()) publish(file,snapshot());
    } catch (...) {}
}

void ImagePrewarm::expire() {
    reap();
    // The game may exit without destroying its Vulkan device. Hand off
    // only a dirty hint table on the existing once-per-second budget tick.
    if (learned.empty() || Clock::now()<nextSave) return;
    try {
        if (saving.valid()) {
            if (saving.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
            if (!saving.get()) submitted=0;
        }
        if (submitted==learned.size()) return;
        nextSave=Clock::now()+std::chrono::seconds(5);
        saving=std::async(std::launch::async,publish,file,snapshot());
        submitted=learned.size();
    } catch (...) { /* Hints are optional, including on read-only installs. */ }
}

void ImagePrewarm::resolve(const std::function<Path(uint64_t)> &lookup) {
    plan.clear();
    for (auto [trigger,target]:history) {
        auto path=lookup(target);
        if (path.empty()) continue;
        auto &targets=plan[trigger];
        if (targets.size()<(trigger?2u:1u) && (targets.empty() || targets.front()!=path))
            targets.push_back(std::move(path));
    }
    if (startup) schedule(0);
}

void ImagePrewarm::reset() {
    // F10 must not join speculative workers on the rendering thread.
    // Old jobs own only their path, read lock and temporary pixel storage.
    plan.clear();seen.clear();queued.clear();recent.clear();
    startup=false;
    for (auto &job:jobs) job.until={};
    reap();
}

void ImagePrewarm::reap() {
    if (!active) return;
    const auto now=Clock::now();
    for (auto &job:jobs) if (job.future.valid() && job.until<=now &&
            job.future.wait_for(std::chrono::seconds(0))==std::future_status::ready) {
        if (job.until!=Clock::time_point{}) queued.erase(std::filesystem::hash_value(job.path));
        job={};--active;
    }
}

void ImagePrewarm::visit(const Path &path) {
    if (file.empty() || seen.size()>=4096) return;
    const auto key=std::filesystem::hash_value(path);
    if (!seen.insert(key).second) return;
    const auto now=Clock::now();
    if (recent.empty()) firstRequest=now;
    if (recent.size()>=16) recent.erase(recent.begin());
    recent.push_back({key,now});
    schedule(key);
}

void ImagePrewarm::schedule(uint64_t key) {
    const auto it=plan.find(key);
    if (it==plan.end()) return;
    reap();
    for (const auto &target:it->second) {
        if (!free_slots()) break;
        const auto id=std::filesystem::hash_value(target);
        if (seen.contains(id) || !queued.insert(id).second) continue;
        auto slot=std::find_if(jobs.begin(),jobs.end(),[](const Job &j){return !j.future.valid();});
        try {
            slot->path=target;
            slot->until=Clock::now()+std::chrono::seconds(2);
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

void ImagePrewarm::remember(const Path &path,uint64_t decodeNs) {
    if (recent.empty()) return;
    const auto key=std::filesystem::hash_value(path);
    const auto since=Clock::now()-std::chrono::seconds(2);
    // Reserve one slot at startup for a particularly slow texture that
    // was actually needed within two seconds of the first scene request.
    if (startup && firstRequest>=since && decodeNs>=75'000'000 && learned.size()<capacity &&
        seen.insert(0).second) learned.push_back({0,key});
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
