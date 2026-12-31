#include "cursor_image.h"
#include "vulkan/resources/images.h"

namespace ef::vk {
namespace {
std::shared_ptr<Data> image(HDC dc,HBITMAP bitmap) {
    BITMAP info{};
    if (!bitmap || !GetObjectW(bitmap,sizeof(info),&info) || info.bmWidth<=0 || info.bmHeight<=0 ||
        info.bmWidth>1024 || info.bmHeight>2048) return {};
    auto pixels=std::make_shared<ImagePixels>();
    pixels->format=VK_FORMAT_B8G8R8A8_SRGB;
    pixels->width=u32(info.bmWidth);pixels->height=u32(info.bmHeight);
    if (!plan_levels(*pixels,1)) return {};
    BITMAPINFO layout{};
    auto &h=layout.bmiHeader;
    h.biSize=sizeof(h);h.biWidth=info.bmWidth;h.biHeight=info.bmHeight;h.biPlanes=1;h.biBitCount=32;h.biCompression=BI_RGB;
    if (GetDIBits(dc,bitmap,0,UINT(info.bmHeight),pixels->bytes.data(),&layout,DIB_RGB_COLORS)!=info.bmHeight) return {};
    auto data=std::make_shared<Data>();
    data->image=data->fileInspected=data->ownPixels=true;
    data->width=pixels->width;data->height=pixels->height;data->layers=1;
    data->format="b8g8r8a8_unorm_srgb";
    data->gamePixels=[pixels](ImagePixels *out) {
        if (out) *out=*pixels;
        return true;
    };
    return data;
}
}

CursorImages cursor_images(HCURSOR cursor) {
    CursorImages out;
    ICONINFO icon{};
    if (!cursor || !GetIconInfo(cursor,&icon)) return out;
    if (const auto dc=GetDC(nullptr)) {
        out.mask=image(dc,icon.hbmMask);
        out.color=image(dc,icon.hbmColor);
        ReleaseDC(nullptr,dc);
    }
    for (auto bitmap:{icon.hbmMask,icon.hbmColor}) if (bitmap) DeleteObject(bitmap);
    return out;
}
}
