#include "machine.h"
#include "efmi/formats.h"
#include "efmi/video_source.h"
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstring>
#include <sstream>

namespace ef::script {
uint16_t format_code(SV name) {return dxgi_code(name);}
SV format_name(uint16_t code) {
    const auto *info=dxgi_info(code);
    return code && info?info->name:SV{};
}

namespace {
// Bytes of one buffer element, or zero where there is none.
u32 format_width(SV name) {
    const auto code=dxgi_code(name);
    const auto *info=dxgi_info(code);
    return code && !info->block?info->bytes:0;
}

// Inline Buffer data can carry a source format even when the destination
// is a structured buffer whose stride is inferred from its array length.
static void initial_buffer(const Decl &decl,Data &data,u32 count) {
    const auto &s=decl.initial;
    auto &bytes=*(data.bytes=std::make_shared<Bytes>());
    if (s.size()>=2 && s.front()=='"' && s.back()=='"') {
        if (data.format.empty()) data.format="r8_uint";
        if (data.format!="r8_uint" && data.format!="r8_sint") throw Fault{"text buffer format"};
        bytes.assign(s.begin()+1,s.end()-1);
    } else {
        std::istringstream values(s);
        string token,fmt=data.format;
        if (!(values>>token)) throw Fault{"missing buffer data"};
        auto prefix=lower(token);
        take(prefix,"dxgi_format_");
        const bool number=token.front()<'A';
        if (!number && format_width(prefix)) {
            fmt=prefix;
            if (data.format.empty() && !decl.structured) data.format=fmt;
        } else values.seekg(0);
        const auto width=fmt.starts_with("r32")?4:fmt.starts_with("r16")?2:fmt.starts_with("r8")?1:0;
        if (!width) throw Fault{"unsupported initial buffer format"};
        while (values>>token) {
            char *end{};
            u32 bits{};
            if (token.starts_with("0x") || token.starts_with("0X"))
                bits=u32(std::strtoull(token.c_str(),&end,16));
            else if (fmt.ends_with("_float") && width==4)
                bits=std::bit_cast<u32>(std::strtof(token.c_str(),&end));
            else if (fmt.ends_with("_uint") || fmt.ends_with("_sint"))
                bits=u32(std::strtoll(token.c_str(),&end,10));
            else if (width<=2 && (fmt.ends_with("_unorm") || fmt.ends_with("_snorm"))) {
                const bool sign=fmt.ends_with("_snorm");
                const auto n=std::strtof(token.c_str(),&end);
                bits=u32(std::lround(std::clamp(n,sign?-1.f:0.f,1.f)*((1<<(width*8-sign))-1)));
            } else throw Fault{"unsupported initial buffer format"};
            if (end!=token.data()+token.size()) throw Fault{"invalid buffer data"};
            const auto pos=bytes.size();
            bytes.resize(pos+width);
            memcpy(bytes.data()+pos,&bits,width);
        }
    }
    if (decl.structured && !data.stride && count) {
        if (bytes.size()%count) throw Fault{"structured data size"};
        data.stride=u32(bytes.size()/count);
    }
    if (!data.stride) data.stride=format_width(data.format);
    if (count && data.stride && uint64_t(count)*data.stride!=bytes.size())
        throw Fault{"buffer data size"};
}
}
void Machine::texture_desc(Data &data,const Decl &decl) {
    // copy_desc starts with the donor description. Destination overrides
    // take precedence, and size multipliers apply to the resulting extent.
    if (decl.width) data.width=positive(eval(decl.width));
    if (decl.height) data.height=positive(eval(decl.height));
    if (decl.mips) data.mips=positive(eval(decl.mips));
    if (data.image && decl.array) {
        const auto layers=eval(decl.array);
        // A fractional declaration cannot qualify as a single-layer target.
        data.layers=layers==std::trunc(layers)?positive(layers):0;
    }
    if (decl.widthMultiplier) data.width=positive(data.width*eval(decl.widthMultiplier));
    if (decl.heightMultiplier) data.height=positive(data.height*eval(decl.heightMultiplier));
}
// A value that cannot be used keeps the one of the frame before.
void Machine::update_video(const Decl &decl,VideoSource &source) {
    try {
        if (decl.loop) source.loop=eval(decl.loop)!=0;
        if (!decl.time) return;
        if (const double at=eval(decl.time);std::isfinite(at)) source.time=at;
        else if (!source.time) source.time=0;
    } catch (const Fault &e) {record_fault(e.what);}
}
void Machine::init_view(Id id) {
    auto it=program.declarations.find(id);
    if (it==program.declarations.end()) return;
    auto &d=it->second;
    auto &s=program.symbols[id];
    s.assigned=true;
    if (d.video) {
        auto &source=videos[id];
        if (!source) {
            source=std::make_shared<VideoSource>();
            source->file=d.path;
            // Its values belong to the frame, also when a draw asks first.
            const auto *draw=std::exchange(input,nullptr);
            update_video(d,*source);
            input=draw;
        }
        // Without a file, so that nothing takes it for a stored image.
        auto data=std::make_shared<Data>();
        data->image=true;
        data->format="b8g8r8a8_unorm_srgb";
        data->layers=1;
        data->video=source;
        s.resource()={std::move(data)};
        return;
    }
    if (d.path.empty() && !d.array && !d.width && !d.byteWidth && d.initial.empty()) return;
    auto data=std::make_shared<Data>();
    data->file=d.path;
    data->structured=d.structured;
    data->format=d.fmt;
    data->stride=d.stride ? positive(eval(d.stride)) : format_width(d.fmt);
    auto ext=lower(utf(d.path.extension()));
    data->image=d.image;
    for (SV known:{".dds",".png",".jpg",".jpeg",".bmp",".gif",".tif",".tiff"}) data->image|=ext==known;
    if (!data->image && !d.path.empty()) data->fileBuffers=fileBuffers;
    if (d.image && d.path.empty()) data->layers=d.volume?Data::noArray:1;
    texture_desc(*data,d);
    // Only explicit single-layer colour allocations can leave a draw's
    // recording. A copied game description never grants this permission.
    data->privateColor=d.private_color() && data->mips==1 && data->layers==1;
    if (!data->image && data->file.empty() && !d.initial.empty()) {
        initial_buffer(d,*data,d.array?positive(eval(d.array)):0);
    } else if (!data->image && data->file.empty() && (d.array || d.byteWidth)) {
        // An explicit size wins over the element count.
        auto bytes=d.byteWidth?uint64_t(positive(eval(d.byteWidth))):uint64_t(positive(eval(d.array)))*data->stride;
        if (bytes>256ull*1024*1024) throw Fault{"allocation too large"};
        data->bytes=std::make_shared<Bytes>(bytes);
        data->zeroFrom=0;
    }
    if (data->fileBuffers) fileViews.push_back(id);
    s.resource()={std::move(data)};
}

// Visit each file once in 256 frames. Bytes that nothing read for about a
// minute are the second copy of something that already left for the card.
void Machine::rest_files() {
    for (size_t n=(fileViews.size()+255)/256;n;--n) {
        if (restCursor>=fileViews.size()) restCursor=0;
        const auto &binding=program.symbols[fileViews[restCursor++]].binding;
        if (binding && binding->data) binding->data->rest();
    }
}
} // namespace ef::script
