#include "video.h"
#include "media.h"
#include <emmintrin.h>
#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>

namespace ef::motion {
namespace {
constexpr DWORD video=DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
constexpr double never=std::numeric_limits<double>::infinity();
// How long the decoder goes on after the last look at the texture.
constexpr auto patience=std::chrono::milliseconds(300);
// A step further than this is a jump, not playback.
constexpr double ahead=1;
}

struct VideoDecoder::State {
    struct Picture {ComPtr<IMFSample> sample;double at{};};
    MediaReader source;
    Picture current;
    std::deque<Picture> queue; // read ahead, never empty before the end
    uint32_t width{},height{};
    LONG pitch{}; // negative for rows from bottom to top

    void describe() {
        ComPtr<IMFMediaType> type;
        check(source.reader->GetCurrentMediaType(video,&type),"video format");
        UINT32 w{},h{},stride{};
        check(MFGetAttributeSize(type.Get(),MF_MT_FRAME_SIZE,&w,&h),"video format");
        pitch=SUCCEEDED(type->GetUINT32(MF_MT_DEFAULT_STRIDE,&stride))?LONG(stride):LONG(w*4);
        if (width && (w!=width || h!=height)) throw std::runtime_error("the picture changes its size");
        width=w;
        height=h;
    }
    // Adds one picture, false at the end.
    bool read() {
        for (;;) {
            DWORD flags{};
            LONGLONG time{};
            ComPtr<IMFSample> sample;
            check(source.reader->ReadSample(video,0,nullptr,&flags,&time,&sample),"decode video");
            if (flags&MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED) describe();
            if (sample) {
                queue.push_back({std::move(sample),double(time)/mediaTicks});
                return true;
            }
            if (flags&MF_SOURCE_READERF_ENDOFSTREAM) return false;
        }
    }
};

VideoDecoder::VideoDecoder(const std::filesystem::path &path):state(std::make_unique<State>()) {
    auto &s=*state;
    ComPtr<IMFAttributes> options;
    check(media().attributes(&options,1),"video options");
    // Colour conversion and scaling, in software.
    check(options->SetUINT32(MF_SOURCE_READER_ENABLE_ADVANCED_VIDEO_PROCESSING,TRUE),"video options");
    s.source.open(path,video,options.Get(),"open video");
    ComPtr<IMFMediaType> native,type;
    check(s.source.reader->GetNativeMediaType(video,0,&native),"video format");
    UINT32 w{},h{};
    check(MFGetAttributeSize(native.Get(),MF_MT_FRAME_SIZE,&w,&h),"video format");
    if (!w || !h || w>16384 || h>16384) throw std::runtime_error("unusable picture size");
    check(media().mediaType(&type),"video format");
    check(type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video),"video format");
    check(type->SetGUID(MF_MT_SUBTYPE,MFVideoFormat_RGB32),"video format");
    if (const auto edge=std::max(w,h);edge>longest) {
        const auto fit=[&](UINT32 n) {return std::max(2u,UINT32(std::lround(double(n)*longest/edge))&~1u);};
        check(MFSetAttributeSize(type.Get(),MF_MT_FRAME_SIZE,fit(w),fit(h)),"reduce video");
    }
    check(s.source.reader->SetCurrentMediaType(video,nullptr,type.Get()),"convert video");
    s.describe();
    if (!s.read()) throw std::runtime_error("no picture in the file");
}
VideoDecoder::~VideoDecoder()=default;
uint32_t VideoDecoder::width() const {return state->width;}
uint32_t VideoDecoder::height() const {return state->height;}
double VideoDecoder::seconds() const {return state->source.length;}
double VideoDecoder::following() const {return state->queue.empty()?never:state->queue.front().at;}
bool VideoDecoder::next(double &at) {
    auto &s=*state;
    if (s.queue.empty()) return false;
    s.current=std::move(s.queue.front());
    s.queue.pop_front();
    at=s.current.at;
    if (s.queue.empty()) s.read();
    return true;
}
void VideoDecoder::seek(double seconds) {
    auto &s=*state;
    if (s.source.length>0) seconds=std::min(seconds,std::max(0.,s.source.length-.001));
    s.source.seek(seconds,"seek video");
    s.queue.clear();
    if (!s.read()) return;
    // The reader starts at the key picture in front of the time. Keep the
    // last one that is not too late, and the one after it.
    while (s.read() && s.queue[1].at<=seconds+1e-4) s.queue.pop_front();
}
void VideoDecoder::copy(std::span<uint8_t> bgra) const {
    const auto &s=*state;
    const size_t row=size_t(s.width)*4;
    if (!s.current.sample || bgra.size()<row*s.height) throw std::runtime_error("no room for a picture");
    ComPtr<IMFMediaBuffer> buffer;
    check(s.current.sample->ConvertToContiguousBuffer(&buffer),"decode video");
    ComPtr<IMF2DBuffer> plane;
    BYTE *data{};
    LONG pitch=s.pitch;
    DWORD size{};
    const bool flat=FAILED(buffer.As(&plane)) || FAILED(plane->Lock2D(&data,&pitch));
    if (flat) {
        check(buffer->Lock(&data,nullptr,&size),"decode video");
        if (size<row*s.height) {buffer->Unlock();throw std::runtime_error("short picture");}
        if (pitch<0) data+=row*(s.height-1);
    }
    // The fourth byte of the decoder's format is undefined.
    const auto opaque=_mm_set1_epi32(int(0xff000000));
    for (uint32_t y=0;y<s.height;++y) {
        const auto *from=data+ptrdiff_t(pitch)*ptrdiff_t(y);
        auto *to=bgra.data()+row*y;
        uint32_t x=0;
        for (;x+4<=s.width;x+=4)
            _mm_storeu_si128(reinterpret_cast<__m128i *>(to+x*4),
                _mm_or_si128(_mm_loadu_si128(reinterpret_cast<const __m128i *>(from+x*4)),opaque));
        for (;x<s.width;++x) {
            std::copy_n(from+x*4,3,to+x*4);
            to[x*4+3]=255;
        }
    }
    if (flat) buffer->Unlock();
    else plane->Unlock2D();
}

PictureLevels::PictureLevels(uint32_t width,uint32_t height) {
    for (;count<levels.size();++count) {
        levels[count]={width,height,bytes};
        bytes+=size_t(width)*height*4;
        if (width==1 && height==1) {++count;break;}
        width=std::max(1u,width/2);
        height=std::max(1u,height/2);
    }
}
// The mean of the stored bytes. Done in linear light, a dark edge next to
// a bright one would differ a little, at many times the cost.
void PictureLevels::reduce(std::span<uint8_t> bgra) const {
    for (uint32_t i=1;i<count;++i) {
        const auto &from=levels[i-1],&to=levels[i];
        for (uint32_t y=0;y<to.height;++y) {
            const auto *a=bgra.data()+from.offset+size_t(from.width)*4*std::min(y*2,from.height-1);
            const auto *b=bgra.data()+from.offset+size_t(from.width)*4*std::min(y*2+1,from.height-1);
            auto *out=bgra.data()+to.offset+size_t(to.width)*4*y;
            uint32_t x=0;
            if (from.width>1) for (;x+4<=to.width;x+=4) {
                const auto at=[&](const uint8_t *row,int n) {
                    return _mm_loadu_si128(reinterpret_cast<const __m128i *>(row+x*8+n*16));
                };
                const auto first=_mm_avg_epu8(at(a,0),at(b,0)),second=_mm_avg_epu8(at(a,1),at(b,1));
                const auto even=_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(first),_mm_castsi128_ps(second),0x88));
                const auto odd=_mm_castps_si128(_mm_shuffle_ps(_mm_castsi128_ps(first),_mm_castsi128_ps(second),0xdd));
                _mm_storeu_si128(reinterpret_cast<__m128i *>(out+x*4),_mm_avg_epu8(even,odd));
            }
            for (;x<to.width;++x) {
                const auto left=std::min(x*2,from.width-1),right=std::min(x*2+1,from.width-1);
                for (uint32_t c=0;c<4;++c)
                    out[x*4+c]=uint8_t((a[left*4+c]+a[right*4+c]+b[left*4+c]+b[right*4+c]+2)/4);
            }
        }
    }
}

Video::Video(std::filesystem::path file,Storage memory):path(std::move(file)),storage(std::move(memory)) {
    worker=std::thread([this] {
        SetThreadPriority(GetCurrentThread(),THREAD_PRIORITY_BELOW_NORMAL);
        const Apartment apartment;
        std::string why;
        try {decode();}
        catch (const std::exception &e) {why=e.what();}
        catch (const DeviceLost &) {why="unreadable";}
        {
            std::lock_guard lock(guard);
            now.problem=std::move(why);
            now.working=false;
        }
        done.store(true,std::memory_order_release);
    });
}
Video::~Video() {
    finish();
    if (worker.joinable()) worker.join();
}
void Video::finish() {
    {
        std::lock_guard lock(guard);
        quit=true;
    }
    wake.notify_all();
}
bool Video::idle() const {return !asked || std::chrono::steady_clock::now()-last>patience;}

// A loop that wraps continues on the next lap, so that time only runs on
// and the decoder can prepare the first pictures before the last is gone.
void Video::place(double seconds) {
    if (!std::isfinite(seconds)) seconds=0;
    const double length=now.length;
    if (!loop || length<=0) {
        target=previous=length>0?std::clamp(seconds,0.,length):std::max(seconds,0.);
        lap=0;
        return;
    }
    const double t=seconds-std::floor(seconds/length)*length;
    if (!asked) lap=0;
    else if (t<previous-length/2) ++lap;
    else if (t>previous+length/2) --lap;
    previous=t;
    target=double(lap)*length+t;
}
void Video::want(double seconds,bool repeat) {
    {
        std::lock_guard lock(guard);
        loop=repeat;
        place(seconds);
        asked=true;
        last=std::chrono::steady_clock::now();
    }
    wake.notify_one();
}
std::optional<Video::Picture> Video::take() {
    std::lock_guard lock(guard);
    Held *best{};
    for (auto &h:held) if (h.state==Slot::Ready && h.at<=target+1e-4 && (!best || h.at>best->at)) best=&h;
    // Something has to show before the first picture is due.
    if (!best && first) for (auto &h:held) if (h.state==Slot::Ready && (!best || h.at<best->at)) best=&h;
    if (!best) return {};
    for (auto &h:held) if (h.state==Slot::Ready && h.at<best->at) h.state=Slot::Free;
    best->state=Slot::Taken;
    first=false;
    shown=best->at;
    return Picture{size_t(best-held.data()),best->at};
}
void Video::release(size_t slot) {
    {
        std::lock_guard lock(guard);
        held.at(slot).state=Slot::Free;
    }
    wake.notify_one();
}
Video::Status Video::status() const {
    std::lock_guard lock(guard);
    return now;
}

void Video::decode() {
    VideoDecoder decoder(path);
    const PictureLevels levels(decoder.width(),decoder.height());
    for (size_t i=0;i<slots;++i) {
        const auto memory=storage(i,levels.bytes);
        if (memory.size()<levels.bytes) throw std::runtime_error("no memory for its pictures");
        std::lock_guard lock(guard);
        held[i].memory=memory;
    }
    {
        std::lock_guard lock(guard);
        now.length=decoder.seconds();
        now.levels=levels;
        place(previous); // the first call came before the length
    }
    double at=-1;     // of the last picture, counted over the laps
    int64_t round=0;
    bool over{};      // the last picture of a video that does not loop
    unsigned late{};
    for (;;) {
        double time{},length{};
        bool jump{},repeat{};
        Held *room{};
        {
            std::unique_lock lock(guard);
            now.working=false;
            const auto due=[&] {
                if (quit) return true;
                if (idle()) return false;
                length=now.length;
                repeat=loop && length>0;
                time=target;
                jump=time+1e-4<(first?0.:shown) || time>std::max(at,0.)+ahead;
                room=nullptr;
                for (auto &h:held) if (h.state==Slot::Free) room=&h;
                // Pictures of another place are no use.
                if (jump) for (auto &h:held) if (h.state==Slot::Ready) {h.state=Slot::Free;room=&h;}
                return room && (jump || !over || repeat);
            };
            wake.wait(lock,due);
            if (quit) return;
            now.working=true;
            if (jump) {
                ++now.seeks;
                first=true; // whatever comes first is the picture to show
                shown=time;
            }
        }
        if (jump) {
            round=repeat?int64_t(std::floor(time/length)):0;
            decoder.seek(time-double(round)*length);
            over=false;
        }
        double start{};
        if (!decoder.next(start)) {
            if (!repeat) {over=true;continue;}
            ++round;
            decoder.seek(0);
            if (!decoder.next(start)) throw std::runtime_error("no picture after a loop");
        }
        at=(repeat?double(round)*length:0)+start;
        const double following=(repeat?double(round)*length:0)+decoder.following();
        if (following<=time && ++late<8) {
            // The next one is due already. A decoder that never keeps up
            // still has to show something.
            std::lock_guard lock(guard);
            ++now.skipped;
            continue;
        }
        late=0;
        decoder.copy(room->memory);
        levels.reduce(room->memory);
        std::lock_guard lock(guard);
        ++now.decoded;
        room->at=at;
        room->state=Slot::Ready;
    }
}
}
