#include "vulkan/resources/images.h"
#include "compute/texel_format.h"
#include "efmi/formats.h"
#include "image_container.h"
#include <iostream>
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while (0)

int main() {
    using namespace ef;
    const std::filesystem::path file="image-file-case.dds";
    const auto opened=[&](const dds::Header &header,size_t bytes=1024)->ImageFile {
        dds::write(file,header,std::string(bytes,'x'));
        ImageFile image;
        if (!open_image(file,image)) image.dxgi=0;
        image.dds.reset(); // the next case rewrites the file
        return image;
    };
    // Numbers, names and sizes of the format table.
    CHECK(dxgi_code("r8g8b8a8_snorm")==31 && dxgi_code("28")==28 && dxgi_code("b4g4r4a4_unorm")==115 && dxgi_code("r9g9b9e5_sharedexp")==67);
    CHECK(!dxgi_code("unknown") && !dxgi_code("101") && !dxgi_code("28x") && !dxgi_code("r8g8b8"));
    CHECK(dxgi_info(34)->name=="r16g16_float" && dxgi_info(34)->bytes==4 && dxgi_info(99)->block && dxgi_info(99)->bytes==16);
    CHECK(dxgi_info(88)->name=="b8g8r8x8_unorm" && dxgi_info(61)->bytes==1 && !dxgi_info(114));
    // The view of a typed buffer follows its storage and the shader's type.
    const auto view=[](const char *format,bool uint=false,bool sint=false) {
        Data data;Register r{};
        data.format=format;r.uintImage=uint;r.sintImage=sint;
        return compute_texel_format(data,r);
    };
    CHECK(view("r8g8b8a8_snorm")==VK_FORMAT_R8G8B8A8_SNORM && view("r16g16_float")==VK_FORMAT_R16G16_SFLOAT);
    CHECK(view("r8g8_uint",true)==VK_FORMAT_R8G8_UINT && view("r16g16_uint",false,true)==VK_FORMAT_R16G16_SINT);
    CHECK(view("r32_float",true)==VK_FORMAT_R32_UINT && view("r32g32_uint")==VK_FORMAT_R32G32_SFLOAT);
    CHECK(view("r8g8b8a8_unorm",true)==VK_FORMAT_UNDEFINED && view("r16_uint")==VK_FORMAT_UNDEFINED && view("")==VK_FORMAT_UNDEFINED);

    // Headers without a DX10 block, by code and by bit masks.
    constexpr struct {const char *code;u32 dxgi;} codes[]={{"DXT1",71},{"DXT2",74},{"DXT4",77},{"DXT5",77},{"ATI2",83},
        {"BC4S",81},{"BC5S",84},{"BC4U",80}};
    for (auto [code,dxgi]:codes) CHECK(opened(dds::coded(code)).dxgi==dxgi);
    for (auto [code,dxgi]:{std::pair{113u,10u},{116u,2u},{112u,34u},{114u,41u}}) CHECK(opened(dds::coded(code)).dxgi==dxgi);
    using Mask=std::array<u32,4>;
    constexpr u32 Rgb=0x41,Luminance=0x20000,Alpha=2,Signed=0x80000;
    const struct {u32 flags,bits;Mask mask;u32 dxgi;} layouts[]={
        {Rgb,32,{0xff,0xff00,0xff0000,0xff000000},28},{Rgb,32,{0xff0000,0xff00,0xff,0xff000000},87},
        {Rgb,32,{0xff0000,0xff00,0xff,0},88},{Rgb,32,{0x3ff00000,0xffc00,0x3ff,0xc0000000},24},
        {Rgb,32,{0x3ff,0xffc00,0x3ff00000,0xc0000000},24},{Rgb,32,{0xff,0xff00,0xff0000,0},28},
        {Rgb,16,{0xf800,0x7e0,0x1f,0},85},{Rgb,16,{0x7c00,0x3e0,0x1f,0x8000},86},
        {Luminance,8,{0xff,0,0,0},61},{Luminance|1,16,{0xff,0,0,0xff00},49},{Alpha,8,{0,0,0,0xff},65},
        {Signed,32,{0xff,0xff00,0xff0000,0xff000000},31},{Rgb,32,{0x1f,0x3e0,0x7c00,0},0},{Rgb,24,{0xff0000,0xff00,0xff,0},0}
    };
    for (const auto &l:layouts) CHECK(opened(dds::masked(l.flags,l.bits,l.mask)).dxgi==l.dxgi);

    // Layers follow each other, each with its own mip chain.
    auto array=dds::extended(28,3);
    array.words[7]=2;
    auto image=opened(array);
    CHECK(image.dxgi==28 && image.layers==3 && image.mips==2 && !image.cube);
    std::string pixels;
    for (int layer=0;layer<3;++layer) for (int level=0;level<2;++level)
        pixels.append(level?4:16,char(layer*16+level));
    dds::write(file,array,pixels);
    ImagePixels out;
    CHECK(read_pixels(file,out) && out.layers==3 && out.levels.size()==6 && out.bytes.size()==60);
    for (u32 i=0;i<6;++i) {
        const auto &level=out.levels[i];
        CHECK(level.imageSubresource.baseArrayLayer==i/2 && level.imageSubresource.mipLevel==i%2);
        CHECK(out.bytes[level.bufferOffset]==i/2*16+i%2);
    }
    // A reduced copy would have to skip a level in every layer.
    CHECK(!skipped_levels(file,1));
    image=opened(dds::extended(98,2,4));
    CHECK(image.cube && image.layers==12);
    auto cube=dds::coded("DXT1");
    cube.words[28]=0x200|0xfc00;
    CHECK(opened(cube).layers==6 && opened(cube).cube);
    cube.words[28]=0x200|0x400;
    CHECK(!opened(cube).dxgi);
    // Volumes would show one slice. Report them as unreadable instead.
    cube.words[28]=0x200000;
    CHECK(!opened(cube).dxgi && !opened(dds::extended(28,1,0,4)).dxgi && !opened(dds::extended(28,0)).dxgi);

    // Channels that the Vulkan storage does not have.
    dds::write(file,dds::masked(Alpha,8,{0,0,0,0xff}),std::string(4,'a'));
    out={};
    CHECK(read_pixels(file,out) && out.format==VK_FORMAT_R8_UNORM && out.components.a==VK_COMPONENT_SWIZZLE_R &&
          out.components.r==VK_COMPONENT_SWIZZLE_ZERO);
    dds::write(file,dds::masked(Rgb,32,{0xff0000,0xff00,0xff,0}),std::string(16,'a'));
    out={};
    CHECK(read_pixels(file,out) && out.format==VK_FORMAT_B8G8R8A8_UNORM && out.components.a==VK_COMPONENT_SWIZZLE_ONE);
    Texture texture;
    texture.format=VK_FORMAT_R16G16_UINT;
    CHECK(texture.compatible(true) && !texture.compatible() && !texture.compatible(false,true));
    texture.format=VK_FORMAT_R16G16_SNORM;
    CHECK(texture.compatible() && dxgi_format(texture.format)==37 && dxgi_format(VK_FORMAT_B8G8R8A8_UNORM)==87);
    return 0;
}
