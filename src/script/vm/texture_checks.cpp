#include "machine.h"
#include "efmi/texture_difference.h"
#include <algorithm>

namespace ef::script {
bool BufferRule::matches(const Data &data,const DrawArgs &args) const {
    if (data.image || !draw.matches(args)) return false;
    if (stride.op!=DrawTest::Any && (!data.stride || !stride.matches(data.stride))) return false;
    if (bytes.op==DrawTest::Any) return true;
    // REF windows keep their parent allocation. COPY creates an allocation
    // with its own size. Neither requires reading device or file contents.
    const auto size=data.buffer_size();
    return size && bytes.matches(size);
}

float Program::buffer_filter(const Data &data,const DrawArgs &args,float fallback) const {
    bool matched=false;
    for (auto it=bufferRules.rbegin();it!=bufferRules.rend();++it) {
        if (!it->matches(data,args)) continue;
        if (it->filter) return *it->filter;
        matched=true;
    }
    return matched?1.f:fallback;
}

namespace {
u32 checked_format(const View &v) {
    if (!v.data || !v.data->image) return 0;
    v.data->dimensions();
    if (v.viewFormat) return v.viewFormat;
    const SV name=v.data->format;
    return name.starts_with("dxgi")?u32(number(name.substr(4),0)):format_code(name);
}

std::optional<uint64_t> difference(const View &v,u32 format) {
    if (!format || format>=128 || !v.data || !v.data->image) return {};
    auto &d=*v.data;
    if (d.differenceFormat==format) return d.imageDifference;
    if (d.file.empty() || d.revision || d.texture || d.differenceFormat==255) return {};
    const auto bits=file_difference(d.file,format);
    if (bits) {
        d.imageDifference=*bits;
        d.differenceFormat=uint8_t(format);
    } else if (!v.viewFormat) d.differenceFormat=255;
    return bits;
}
}

float Machine::filter_distance(const View &value,Id id) {
    if (!value.data) return -2;
    const auto rule=program.filters.find(target(id));
    if (rule==program.filters.end() || !rule->second.values.hasDifference) return -1;
    const auto bits=difference(value,checked_format(value));
    if (!bits) return -1;
    return float(difference_distance(*bits,rule->second.values.difference));
}

void Machine::filter_assign(const Instruction &i) {
    auto dst=program.filters.find(i.a);
    if (dst==program.filters.end() || (i.b && !program.filters.contains(i.b))) throw Fault{"unknown filter"};
    const auto source=target(i.b);
    if (source==i.a) return; // Ignore cyclic proxy updates.
    auto &symbol=program.symbols[i.a];
    if (!symbol.savedValue) dst->second.previous=dst->second.values;
    remember_value(i.a);
    if (i.c && i.b) dst->second.values=program.filters.at(i.b).values;
    else symbol.alias=source; // null drops the proxy and reveals its own metadata.
}

void Machine::snapshot_textures() {
    snapshots.emplace_back();
    slots.ps.each([&](u32 slot,const View &v){snapshots.push_back({uint16_t(slot),65,false,v});});
}

void Machine::filter_slots(const Transfer &transfer) {
    const auto rule=program.filters.find(target(transfer.to.name));
    if (rule==program.filters.end()) throw Fault{"unknown slot filter"};
    const auto &match=rule->second.values;
    if (!match.hasDifference) return;
    if (snapshots.empty()) snapshot_textures();
    size_t marker=snapshots.size()-1;
    while (snapshots[marker].slot<slots.ps.size()) --marker;
    // A snapshot normally saves only touched bindings. Resolve untouched
    // game slots once, and never restore them as explicit overrides.
    if (!snapshots[marker].sampled && input && input->resolve) {
        snapshots[marker].sampled=true;
        std::bitset<128> seen;
        for (size_t i=marker+1;i<snapshots.size();++i) seen.set(snapshots[i].slot);
        for (u32 i=0;i<std::min<u32>(input->pixelViews,slots.ps.size());++i) {
            if (seen[i]) continue;
            auto original=input->resolve("ps-t"+std::to_string(i));
            if (original.data && original.data->image)
                snapshots.push_back({uint16_t(i),65,true,std::move(original)});
        }
    }
    // Choose all ties for the nearest original image. A later filter
    // may replace an earlier one only at an equal or smaller distance.
    std::array<uint8_t,128> distances;
    distances.fill(65);
    unsigned best=65;
    for (size_t i=marker+1;i<snapshots.size();++i) {
        auto &s=snapshots[i];
        const auto format=checked_format(s.view);
        if (match.format && format!=match.format) continue;
        auto bits=difference(s.view,format);
        if (!bits) continue;
        const auto distance=difference_distance(*bits,match.difference);
        distances[s.slot]=uint8_t(distance);
        best=std::min(best,distance);
    }
    if (best>unsigned((1.f-match.confidence)*64.f)) return;
    auto value=original_view(transfer.from);
    if (!value.data) {
        if (transfer.from.name || transfer.unlessNull) return;
        value.original=-2;
    } else if (!value.data->image) return;
    for (size_t i=marker+1;i<snapshots.size();++i) {
        auto &s=snapshots[i];
        if (distances[s.slot]!=best || best>s.best) continue;
        s.best=uint8_t(best);
        slots.ps[s.slot]=transfer.copy && value.data?value.copy():value;
    }
}

// Resolve a checked slot only when needed. The caller owns the target,
// including any changes made by an inner command list through "this".
void Machine::check_texture(Id id,std::optional<int> element,unsigned depth,Id phase) {
    if (!input || !id) return;
    id=target(id);
    const auto &symbol=program.symbols[id];
    const auto &name=symbol.name;
    const int pixel=symbol.kind==Name::PixelViews?symbol.slot:-1;
    u32 hash=0;
    const View *source=nullptr;
    if (element) {
        auto &pool=pool_state(id);
        if (pool.mode!=Pool::Ring || pool.capacity<=0) return;
        auto &n=*element;
        n%=pool.capacity;
        if (n<0) n+=pool.capacity;
        const auto found=pool.resources.find(n);
        if (found==pool.resources.end()) return;
        source=&found->second;
    } else if (pixel>=0) {
        // A check is not a binding. In particular, probing a whole range
        // of empty slots must not grow each subsequent texture snapshot.
        source=&std::as_const(slots.ps)[pixel];
        if (source->original==-1 && !source->data) {
            hash=input->imageHashes[pixel];
            if (!hash) {
                if (program.bufferCommands) source=&view(id);
                else if (program.imageCommands.empty()) return;
            }
        }
    } else if (slot(name,"vs-t",128)>=0 || slot(name,"cs-t",128)>=0 || name.starts_with("resource") ||
               (program.bufferCommands && (name=="ib" || slot(name,"vb",16)>=0 || slot(name,"vs-cb",16)>=0 ||
                slot(name,"ps-cb",16)>=0 || slot(name,"cs-cb",16)>=0 || slot(name,"cs-u",16)>=0))) {
        source=&view(id);
    } else return;

    struct Restore {
        CheckedTexture &current,previous;
        ~Restore() {current=previous;}
    } restore{checkedTexture,std::exchange(checkedTexture,CheckedTexture{id,element})};
    if (source->data && !source->data->image) {
        if (!program.bufferCommands) return;
        // An IB/VB hash was already dispatched as geometry. Only run the
        // independent descriptor checks explicitly requested by this command.
        const auto selected=source->data;
        const auto args=input->arguments();
        auto check=[&](bool post) {
            for (const auto &rule:program.bufferRules) {
                if (aborted) return;
                const auto cmd=post?rule.post:rule.command;
                if (cmd && rule.matches(*selected,args)) run(cmd,depth+1);
            }
        };
        if (phase!=PostOnly) check(false);
        if (phase!=Inherit) check(true);
        return;
    }
    if (source->data) {
        hash=source->data->imageHash;
        const auto first=DrawSlots::source_slot(DrawSlots::PixelViews,0);
        const auto offset=int(source->original)-first;
        if (!hash && offset>=0 && offset<128) hash=input->imageHashes[offset];
    }
    const auto &all=program.triggers;
    const auto specific=hash?all.find(hash):all.end();
    const auto &general=program.imageCommands;
    if (specific==all.end() && general.empty()) return;
    const auto exact=specific==all.end()?std::span<const Trigger>{}:std::span<const Trigger>(specific->second);
    const bool metadata=!general.empty() ||
        std::any_of(exact.begin(),exact.end(),[](const auto &t){return t.format || t.image.required;});
    if (metadata && pixel>=0 && source->original==-1 && !source->data) source=&view(id);
    // Retain the matched version through both phases, even if the first
    // callback replaces the slot or changes the pool containing it.
    const auto selected=*source;
    const auto format=metadata?checked_format(selected):0;
    const auto draw=input->arguments();

    // Both lists are sorted at compile time. Merge them without allocating a
    // per-draw list. All pre commands precede every post command for a slot.
    const auto check=[&](bool post) {
        size_t a=0,b=0;
        while (!aborted && (a<exact.size() || b<general.size())) {
            const auto &t=b==general.size() || (a<exact.size() && exact[a].priority<=general[b].priority)?
                exact[a++]:general[b++];
            if ((t.format && t.format!=format) || !t.range.matches(draw,follow_active()) ||
                !t.image.matches(selected.data.get())) continue;
            const auto cmd=post?t.post:t.command;
            if (cmd) run(cmd,depth+1);
        }
    };
    if (phase!=PostOnly) check(false);
    if (phase!=Inherit) check(true);
}
} // namespace ef::script
