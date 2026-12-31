#include "image_file.h"
#include <windows.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <array>
#include <bit>

namespace ef {
using Microsoft::WRL::ComPtr;
namespace {
constexpr u32 four(const char (&code)[5]) {
    return u32(code[0])|u32(code[1])<<8|u32(code[2])<<16|u32(code[3])<<24;
}
// Formats that old headers describe by a code or by their bit masks.
u32 legacy_format(const u32 (&h)[32]) {
    enum : u32 {Alpha=2,Code=4,Rgb=0x40,Luminance=0x20000,Signed=0x80000};
    const u32 flags=h[20],code=h[21],bits=h[22];
    if (flags&Code || code) {
        constexpr struct {u32 code,dxgi;} codes[]={
            {four("DXT1"),71},{four("DXT2"),74},{four("DXT3"),74},{four("DXT4"),77},{four("DXT5"),77},
            {four("ATI1"),80},{four("BC4U"),80},{four("BC4S"),81},{four("ATI2"),83},{four("BC5U"),83},{four("BC5S"),84},
            {36,11},{110,13},{111,54},{112,34},{113,10},{114,41},{115,16},{116,2}
        };
        for (const auto &known:codes) if (known.code==code) return known.dxgi;
        return 0;
    }
    const std::array<u32,4> mask{h[23],h[24],h[25],h[26]};
    constexpr struct {u32 flags,bits;std::array<u32,4> mask;u32 dxgi;} layouts[]={
        {Signed,16,{0xff,0xff00},51},{Signed,32,{0xff,0xff00,0xff0000,0xff000000},31},{Signed,32,{0xffff,0xffff0000},37},
        {Luminance,8,{0xff},61},{Luminance,16,{0xffff},56},{Luminance,16,{0xff,0,0,0xff00},49},
        {Rgb,32,{0xff,0xff00,0xff0000,0xff000000},28},{Rgb,32,{0xff0000,0xff00,0xff,0xff000000},87},
        {Rgb,32,{0xff0000,0xff00,0xff},88},
        // D3DX writes the masks of 10:10:10:2 the wrong way round. Both
        // orders are in use, and both files hold red in the low bits.
        {Rgb,32,{0x3ff00000,0xffc00,0x3ff,0xc0000000},24},{Rgb,32,{0x3ff,0xffc00,0x3ff00000,0xc0000000},24},
        {Rgb,32,{0xffff,0xffff0000},35},{Rgb,32,{0xffffffff},41},
        {Rgb,16,{0xf800,0x7e0,0x1f},85},{Rgb,16,{0x7c00,0x3e0,0x1f,0x8000},86},{Rgb,16,{0xf00,0xf0,0xf,0xf000},115}
    };
    if (flags&Alpha && bits==8) return 65;
    for (const auto &known:layouts) if (flags&known.flags && bits==known.bits && mask==known.mask) return known.dxgi;
    // Some writers leave out the other masks. The red one is enough.
    if (bits!=32 || (flags&Signed)) return 0;
    return mask[0]==0xff?28:mask[0]==0xff0000?87:0;
}

bool read_dds_header(ImageFile &out) {
    auto *f=out.dds.get();
    // The four-byte magic has already been consumed.
    u32 h[32]{};
    constexpr u32 Cube=0x200,Faces=0xfc00,Volume=0x200000,maxLayers=2048;
    if (std::fread(h+1,sizeof(u32),31,f)!=31 || h[1]!=124 || h[19]!=32 ||
        !h[3] || !h[4] || h[3]>16384 || h[4]>16384 || (h[28]&Volume)) return false;
    out.width=h[4];out.height=h[3];
    if (h[21]==four("DX10")) {
        // Format, dimension, flags and array size.
        u32 extra[5]{};
        if (std::fread(extra,sizeof(extra),1,f)!=1 || extra[1]!=3 || !extra[3] || extra[3]>maxLayers) return false;
        out.dxgi=extra[0];
        out.cube=(extra[2]&4)!=0;
        out.layers=extra[3]*(out.cube?6:1);
    } else {
        out.dxgi=legacy_format(h);
        out.cube=(h[28]&Cube)!=0;
        if (out.cube && (h[28]&Faces)!=Faces) return false;
        out.layers=out.cube?6:1;
    }
    if (!out.dxgi || out.layers>maxLayers || (out.cube && out.width!=out.height)) return false;
    out.mips=std::max(1u,h[7]);
    return out.mips<=std::bit_width(std::max(out.width,out.height));
}
}

static bool srgb_png(IWICBitmapFrameDecode *frame) {
    ComPtr<IWICMetadataQueryReader> metadata;
    if (FAILED(frame->GetMetadataQueryReader(&metadata))) return false;
    PROPVARIANT tag{};
    const bool srgb=SUCCEEDED(metadata->GetMetadataByName(L"/sRGB/RenderingIntent",&tag)) && tag.vt==VT_UI1;
    PropVariantClear(&tag);
    if (srgb) return true;
    const bool gamma=SUCCEEDED(metadata->GetMetadataByName(L"/gAMA/ImageGamma",&tag)) &&
        tag.vt==VT_UI4 && tag.ulVal==45455;
    PropVariantClear(&tag);
    return gamma;
}

bool open_image(const std::filesystem::path &file,ImageFile &out,const PixelDestination &pixels) {
    auto f=open_binary(file);
    u32 magic{};
    if (!f || std::fread(&magic,sizeof(magic),1,f.get())!=1) return false;
    if (magic==0x20534444) {
        out.dds=std::move(f);
        return read_dds_header(out);
    }
    f.reset();
    struct Apartment {
        HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
        ~Apartment(){if (SUCCEEDED(hr)) CoUninitialize();}
    } apartment;
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory))) ||
        FAILED(factory->CreateDecoderFromFilename(file.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnDemand,&decoder)) ||
        FAILED(decoder->GetFrame(0,&frame)) || FAILED(frame->GetSize(&out.width,&out.height)) ||
        !out.width || !out.height || out.width>16384 || out.height>16384) return false;
    out.dxgi=magic==0x474e5089 && srgb_png(frame.Get())?29:28;
    if (!pixels) return true;
    const auto size=size_t(out.width)*out.height*4;
    if (size>512ull*1024*1024) return false;
    ComPtr<IWICFormatConverter> converter;
    if (FAILED(factory->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(frame.Get(),GUID_WICPixelFormat32bppRGBA,WICBitmapDitherTypeNone,
            nullptr,0,WICBitmapPaletteTypeCustom))) return false;
    const auto dst=pixels(size);
    return dst.size()>=size && SUCCEEDED(converter->CopyPixels(nullptr,out.width*4,static_cast<UINT>(size),dst.data()));
}
}
