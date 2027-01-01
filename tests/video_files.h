#pragma once
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

// Videos for the tests, made here. Every picture tells its number.
namespace test_video {
constexpr uint32_t width=48,height=32,rate=10,count=20;
// Blue is the number of the picture, green the column, red the half.
inline void color(uint32_t picture,uint32_t x,uint32_t y,uint8_t *bgr,uint32_t tall=height) {
    bgr[0]=uint8_t(picture*12);
    bgr[1]=uint8_t(x*5);
    bgr[2]=y<tall/2?200:40;
}
// An uncompressed AVI: exact values, and every picture is a key picture.
inline void write_avi(const std::filesystem::path &path,uint32_t width=test_video::width,uint32_t height=test_video::height,
                      uint32_t count=test_video::count) {
    std::vector<char> out;
    const auto put=[&](auto v) {const auto *p=reinterpret_cast<const char *>(&v);out.insert(out.end(),p,p+sizeof v);};
    const auto tag=[&](const char *name) {out.insert(out.end(),name,name+4);};
    const auto open=[&](const char *kind,const char *name=nullptr) {
        tag(kind);
        const auto at=out.size();
        put(uint32_t(0));
        if (name) tag(name);
        return at;
    };
    const auto close=[&](size_t at) {
        const auto size=uint32_t(out.size()-at-4);
        std::copy_n(reinterpret_cast<const char *>(&size),4,out.begin()+ptrdiff_t(at));
    };
    const uint32_t row=(width*3+3)&~3u,bytes=row*height;
    const auto riff=open("RIFF","AVI ");
    const auto header=open("LIST","hdrl");
    auto at=open("avih");
    for (const uint32_t v:{1000000/rate,bytes*rate,0u,0x10u,count,0u,1u,bytes,width,height,0u,0u,0u,0u}) put(v);
    close(at);
    const auto stream=open("LIST","strl");
    at=open("strh");
    tag("vids");tag("DIB ");
    for (const uint32_t v:{0u,0u,0u,1u,rate,0u,count,bytes,0xffffffffu,0u}) put(v);
    for (const int16_t v:{int16_t(0),int16_t(0),int16_t(width),int16_t(height)}) put(v);
    close(at);
    at=open("strf");
    put(uint32_t(40));put(int32_t(width));put(int32_t(height));put(uint16_t(1));put(uint16_t(24));
    for (const uint32_t v:{0u,bytes,0u,0u,0u,0u}) put(v);
    close(at);
    close(stream);close(header);
    const auto movie=open("LIST","movi");
    std::vector<uint32_t> places;
    for (uint32_t i=0;i<count;++i) {
        places.push_back(uint32_t(out.size()-movie-4));
        at=open("00db");
        const auto base=out.size();
        out.resize(base+bytes);
        // The format stores its rows from the bottom.
        for (uint32_t y=0;y<height;++y) for (uint32_t x=0;x<width;++x)
            color(i,x,y,reinterpret_cast<uint8_t *>(out.data())+base+(height-1-y)*row+x*3,height);
        close(at);
    }
    close(movie);
    at=open("idx1");
    for (const auto place:places) {tag("00db");put(uint32_t(0x10));put(place);put(bytes);}
    close(at);
    close(riff);
    std::ofstream(path,std::ios::binary).write(out.data(),std::streamsize(out.size()));
}

// H.264 in MP4 with few key pictures, by the encoder of Windows. False
// where there is none. The brightness tells the number of the picture.
constexpr uint32_t side=128,frames=60,speed=30;
inline bool write_mp4(const std::filesystem::path &path) {
    using Microsoft::WRL::ComPtr;
    if (FAILED(MFStartup(MF_VERSION,MFSTARTUP_LITE))) return false;
    ComPtr<IMFSinkWriter> writer;
    ComPtr<IMFMediaType> coded,plain;
    DWORD stream{};
    if (FAILED(MFCreateSinkWriterFromURL(path.c_str(),nullptr,nullptr,&writer)) ||
        FAILED(MFCreateMediaType(&coded)) || FAILED(MFCreateMediaType(&plain))) return false;
    const auto describe=[](IMFMediaType *type,const GUID &format) {
        type->SetGUID(MF_MT_MAJOR_TYPE,MFMediaType_Video);
        type->SetGUID(MF_MT_SUBTYPE,format);
        type->SetUINT32(MF_MT_INTERLACE_MODE,MFVideoInterlace_Progressive);
        MFSetAttributeSize(type,MF_MT_FRAME_SIZE,side,side);
        MFSetAttributeRatio(type,MF_MT_FRAME_RATE,speed,1);
        MFSetAttributeRatio(type,MF_MT_PIXEL_ASPECT_RATIO,1,1);
    };
    describe(coded.Get(),MFVideoFormat_H264);
    coded->SetUINT32(MF_MT_AVG_BITRATE,2'000'000);
    coded->SetUINT32(MF_MT_MAX_KEYFRAME_SPACING,30);
    describe(plain.Get(),MFVideoFormat_RGB32);
    if (FAILED(writer->AddStream(coded.Get(),&stream)) ||
        FAILED(writer->SetInputMediaType(stream,plain.Get(),nullptr)) || FAILED(writer->BeginWriting())) return false;
    for (uint32_t i=0;i<frames;++i) {
        ComPtr<IMFMediaBuffer> buffer;
        ComPtr<IMFSample> sample;
        BYTE *data{};
        constexpr DWORD bytes=side*side*4;
        if (FAILED(MFCreateMemoryBuffer(bytes,&buffer)) || FAILED(buffer->Lock(&data,nullptr,nullptr))) return false;
        std::fill_n(data,bytes,BYTE(20+i*3));
        buffer->Unlock();
        buffer->SetCurrentLength(bytes);
        constexpr LONGLONG step=10'000'000/speed;
        if (FAILED(MFCreateSample(&sample)) || FAILED(sample->AddBuffer(buffer.Get())) || FAILED(sample->SetSampleTime(i*step)) ||
            FAILED(sample->SetSampleDuration(step)) || FAILED(writer->WriteSample(stream,sample.Get()))) return false;
    }
    return SUCCEEDED(writer->Finalize());
}
}
