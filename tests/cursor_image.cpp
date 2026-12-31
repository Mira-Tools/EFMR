#include "vulkan/frame/cursor_image.h"
#include "vulkan/resources/images.h"
#include <iostream>
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while (0)

int main() {
    using namespace ef;
    // A colour cursor of 32 by 32 whose top row is red.
    constexpr int size=32;
    std::vector<u32> color(size*size,0xff00ff00);
    std::fill_n(color.begin(),size,0xffff0000);
    std::vector<unsigned char> bits(size*size/8*2);
    std::fill_n(bits.begin(),4,(unsigned char)0xff);
    ICONINFO info{};
    info.fIcon=FALSE;info.xHotspot=3;info.yHotspot=4;
    info.hbmColor=CreateBitmap(size,size,1,32,color.data());
    info.hbmMask=CreateBitmap(size,size,1,1,bits.data());
    const auto cursor=reinterpret_cast<HCURSOR>(CreateIconIndirect(&info));
    DeleteObject(info.hbmMask);
    CHECK(cursor);
    auto images=vk::cursor_images(cursor);
    DestroyCursor(cursor);
    CHECK(images.color && images.mask && images.color->width==size && images.mask->height==size);
    CHECK(images.color->format=="b8g8r8a8_unorm_srgb" && images.color->ownPixels && images.color->gamePixels(nullptr));
    ImagePixels pixels;
    CHECK(images.color->gamePixels(&pixels) && pixels.format==VK_FORMAT_B8G8R8A8_SRGB && pixels.levels.size()==1);
    const auto at=[&](int row) {return reinterpret_cast<const u32 *>(pixels.bytes.data())[row*size];};
    CHECK(at(size-1)==0xffff0000 && at(0)==0xff00ff00); // from the bottom up
    CHECK(images.mask->gamePixels(&pixels) && (at(size-1)&0xffffff)==0xffffff && !(at(0)&0xffffff));
    // Every copy shares one upload.
    const View view{images.color};
    CHECK(view.copy().data==view.data && view.record().data==view.record().data);

    // Black and white: the mask holds both halves.
    info.hbmColor=nullptr;
    info.hbmMask=CreateBitmap(size,size*2,1,1,bits.data());
    const auto plain=reinterpret_cast<HCURSOR>(CreateIconIndirect(&info));
    DeleteObject(info.hbmMask);
    images=vk::cursor_images(plain);
    DestroyCursor(plain);
    CHECK(!images.color && images.mask && images.mask->height==size*2);
    images=vk::cursor_images(nullptr);
    return images.mask || images.color;
}
