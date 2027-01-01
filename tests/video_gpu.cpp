#include "ttl_device.h"
#include "compute/kernels.h"
#include "efmi/video_source.h"
#include "vulkan/resources/images.h"
#include "video_files.h" // last: COM headers define names like "small"
#include <cmath>
#include <deque>
#include <iostream>
#include <sstream>

// A video texture from the file to its images on the card, without a game:
// what a draw would sample is read back after every step.
namespace {
using namespace ttl_test;
namespace fs=std::filesystem;
constexpr U width=test_video::width,height=test_video::height;

struct Test : Device {
    VkBuffer output{};
    VkDeviceMemory outputMemory{};
    unsigned char *pixels{};

    void create() {
        VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bi.size=width*height*8;bi.usage=VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VK(vkCreateBuffer(d,&bi,nullptr,&output));
        VkMemoryRequirements need{};
        vkGetBufferMemoryRequirements(d,output,&need);
        outputMemory=allocate(need,VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT|VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        VK(vkBindBufferMemory(d,output,outputMemory,0));
        void *p{};
        VK(vkMapMemory(d,outputMemory,0,VK_WHOLE_SIZE,0,&p));
        pixels=static_cast<unsigned char *>(p);
    }
    // One level of an image in the layout that draws use.
    void read(const ef::Texture &t,U level) {
        VK(vkResetCommandPool(d,pool,0));
        VkCommandBufferBeginInfo info{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        VK(vkBeginCommandBuffer(cmd,&info));
        VkBufferImageCopy copy{};
        copy.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,level,0,1};
        copy.imageExtent={std::max(1u,t.width>>level),std::max(1u,t.height>>level),1};
        vkCmdCopyImageToBuffer(cmd,t.image,VK_IMAGE_LAYOUT_GENERAL,output,1,&copy);
        VkMemoryBarrier host{VK_STRUCTURE_TYPE_MEMORY_BARRIER,nullptr,VK_ACCESS_TRANSFER_WRITE_BIT,VK_ACCESS_HOST_READ_BIT};
        vkCmdPipelineBarrier(cmd,VK_PIPELINE_STAGE_TRANSFER_BIT,VK_PIPELINE_STAGE_HOST_BIT,0,1,&host,0,nullptr,0,nullptr);
        VK(vkEndCommandBuffer(cmd));
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount=1;submit.pCommandBuffers=&cmd;
        VK(vkQueueSubmit(queue,1,&submit,nullptr));
        VK(vkQueueWaitIdle(queue));
    }
    // The number of the picture, after a check of its colours.
    int picture(const ef::Texture &t) {
        read(t,0);
        const int number=int(std::lround(pixels[0]/12.));
        for (U y=0;y<height;++y) for (U x=0;x<width;++x) {
            unsigned char want[3];
            test_video::color(U(number),x,y,want);
            const auto *is=pixels+(y*width+x)*4;
            for (int c=0;c<3;++c) CHECK(std::abs(is[c]-want[c])<=1);
            CHECK(is[3]==255);
        }
        return number;
    }
    ~Test() {
        if (!d) return;
        vkDeviceWaitIdle(d);
        vkDestroyBuffer(d,output,nullptr);
        vkFreeMemory(d,outputMemory,nullptr);
    }
};

ef::View video(const fs::path &file) {
    ef::View v{std::make_shared<ef::Data>()};
    v.data->image=true;
    v.data->video=std::make_shared<ef::VideoSource>();
    v.data->video->file=file;
    return v;
}

void run(Test &test) {
    const auto dir=fs::absolute("video-gpu-case");
    fs::create_directories(dir);
    test_video::write_avi(dir/"clip.avi");
    std::ostringstream log;
    ef::Kernels kernels;
    ef::ComputeQueue queue;
    queue.family=test.family;
    queue.families={test.family};
    kernels.start(test.d,test.memory,queue,vkGetDeviceProcAddr,log);

    auto clip=video(dir/"clip.avi"),missing=video(dir/"none.avi");
    auto &source=*clip.data->video;
    source.time=0;
    std::shared_ptr<ef::Texture> now;
    const auto frame=[&] {
        kernels.advance_images(GetTickCount64());
        now=kernels.image(clip);
        CHECK(now && kernels.image(missing));
        Sleep(1);
    };
    // Black until the first picture is there. Nothing waits for it.
    frame();
    CHECK(now->width==1);
    test.read(*now,0);
    CHECK(!test.pixels[0] && !test.pixels[2] && test.pixels[3]==255);
    for (int i=0;i<2000 && now->width==1;++i) frame();
    CHECK(now->width==width && now->height==height && clip.data->width==width && test.picture(*now)==0);
    CHECK(now->sampled(0) && now->sampled(87) && now->sampled(87)!=now->sampled(0) && now->sampled(91)==now->sampled(0));
    // The levels for a distant view are filled as well.
    CHECK(now->mips==6 && clip.data->mips==6);
    test.read(*now,5);
    CHECK(test.pixels[2]>100 && test.pixels[2]<140 && test.pixels[3]==255);
    CHECK(log.str().find("Video left out: none.avi: ")!=std::string::npos);

    // Recordings of the last frames still sample what they were given. An
    // image that one of them holds keeps its picture.
    struct Held {std::shared_ptr<ef::Texture> image;int number;};
    std::deque<Held> held;
    int last=0;
    for (int step=1;step<45;++step) {
        const int wanted=step%int(test_video::count);
        source.time=step*.1+.02;
        for (int i=0;i<400;++i) {
            frame();
            if (test.picture(*now)==wanted) break;
        }
        last=test.picture(*now);
        CHECK(last==wanted);
        held.push_back({now,last});
        if (held.size()>2) held.pop_front();
        for (const auto &h:held) CHECK(test.picture(*h.image)==h.number);
    }
    auto stats=kernels.take_stats();
    CHECK(stats.videos==1 && stats.videoImages>=2 && stats.videoImages<=4 && stats.videoBytes>0 && stats.videoStaging>0);
    CHECK(stats.videoPictures>=40);
    held.clear();

    // Its own clock runs while something shows the texture, and only then.
    source.time.reset();
    source.clock=.5;
    const auto before=source.clock;
    for (int i=0;i<60;++i) frame();
    CHECK(source.clock>before);
    Sleep(300);
    const auto paused=source.clock;
    for (int i=0;i<30;++i) {kernels.advance_images(GetTickCount64()+1000);Sleep(1);}
    CHECK(source.clock==paused);

    // A reload drops the script's resource: decoder and images follow it.
    now.reset();
    clip={};missing={};
    for (int i=0;i<200;++i) {
        kernels.advance_images(GetTickCount64());
        stats=kernels.take_stats();
        if (!stats.videos && !stats.videoImages) break;
        Sleep(2);
    }
    CHECK(!stats.videos && !stats.videoImages && !stats.videoBytes);
    // Or the device goes while a decoder is still at work.
    auto late=video(dir/"clip.avi");
    for (int i=0;i<10;++i) {
        kernels.advance_images(GetTickCount64());
        CHECK(kernels.image(late));
        Sleep(1);
    }
    kernels.stop();
}
}

int main() {
    Diagnostics diagnostics;
    CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    try {
        Test test;
        test.open(diagnostics);
        test.create();
        run(test);
    } catch (const std::exception &e) {
        std::cerr<<"Failed: "<<e.what()<<'\n';
        return 1;
    }
    std::cout<<"Video textures validation="<<diagnostics.errors<<"/"<<diagnostics.warnings<<'\n';
    return diagnostics.errors || diagnostics.warnings;
}
