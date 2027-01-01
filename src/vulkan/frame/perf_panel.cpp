#include "perf_panel.h"
#include "vulkan/runtime_state.h"
#include "vulkan/resources/images.h"
#include "uid/service.h"
#include <algorithm>
#include <cmath>

namespace ef::vk {
namespace {
constexpr uint64_t second=perf::second,pause=second/4;
// Costs are averaged over this long. A tool that stops asking ends it all.
constexpr uint64_t averaged=2*second,leased=10*second;
// Codes of a menu font: a grid of 16 by 6 cells from the space on. The last
// cell holds the widths, one texel for each character.
constexpr int columns=16,rows=6,firstCode=32,maxCharacters=95;

uint64_t spent() {
    const auto &m=rt->metrics;
    return m.hashCost.total()+m.prepareCost.total()+m.scriptCost.total()+m.bindCost.total()+m.presentScriptCost.total();
}
}

void PerfMonitor::configure(const Scripts &scripts,std::ostream &log) {
    const auto &o=scripts.options();
    held=true;
    key=o.perfKey;
    if (key.empty()) return;
    if (o.reloadKey==key || scripts.uses_single_key(key) || o.hudKey==key || o.modsKey==key || o.outlineKey==key) {
        log<<"Performance panel conflict key="<<key<<'\n';
        key.clear();
    } else log<<"Performance panel toggle key="<<key<<'\n';
}

void PerfMonitor::sample(const Frame &input,std::ostream &log) {
    if (!enabled()) return;
    // Require a fresh press after focus returns.
    if (!input.focused || !input.pressed) {held=true;return;}
    const bool down=input.pressed(key);
    if (down && !held && input.pressed(key+" no_modifiers")) show(!panel,log);
    held=down;
}

void PerfMonitor::show(bool on,std::ostream &log) {
    if (panel==on) return;
    log<<"Performance panel "<<(on?"on":"off")<<'\n';
    panel=on;
    if (on) wake();
    else {
        lines.clear();
        composed.clear();
        font={};
    }
}

void PerfMonitor::wake() {
    if (running) return;
    running=true;
    chinese=PRIMARYLANGID(GetUserDefaultUILanguage())==LANG_CHINESE;
    refreshed=0;
}

void PerfMonitor::rest() {
    running=false;
    frames.clear();
    totals.clear();
    bindings.clear();
    last={};
    rt->scripts.measure(false);
}

void PerfMonitor::close() {
    // The image belongs to the device.
    const auto shortcut=std::move(key);
    *this={};
    key=shortcut;
}

void PerfMonitor::hide_mods(std::optional<bool> hidden) {
    if (hidden) rt->mods.set(*hidden,rt->log);
}

bool PerfMonitor::compare(uint64_t now) {
    if (!rt->transitions.focused()) return false;
    if (comparison.running()) return true;
    wake();
    rt->log<<"Performance comparison started\n";
    hide_mods(comparison.start(rt->mods.hidden(),rt->control.generation,now));
    return true;
}

void PerfMonitor::cancel() {hide_mods(comparison.stop("cancelled"));}

const perf::Report &PerfMonitor::ask(uint64_t now) {
    lease=now+leased;
    wake();
    last.compare=comparison.view(now);
    last.hidden=rt->mods.hidden();
    last.panel=panel;
    return last;
}

void PerfMonitor::frame(uint64_t now,uint64_t ns) {
    const bool comparing=comparison.running();
    hide_mods(comparison.frame(rt->mods.hidden(),rt->transitions.focused(),rt->control.generation,now,ns));
    if (comparing && !comparison.running()) {
        const auto view=comparison.view(now);
        rt->log<<"Performance comparison ";
        if (view.state==perf::Comparison::Done) {
            auto part=[&](const char *name,const perf::FrameStats &s) {
                rt->log<<' '<<name<<" frames="<<s.frames<<" medianMs="<<s.median<<" low1Fps="<<s.low1;
            };
            rt->log<<"done";
            part("shown",*view.shown);
            part("hidden",*view.hidden);
            rt->log<<std::endl;
        } else rt->log<<"stopped reason="<<view.reason<<std::endl;
    }
    if (!panel && !comparison.running() && now>=lease) return rest();
    frames.add(now,ns);
    if (!rt->scripts.measured() || generation!=rt->control.generation) {
        // Another set of scripts numbers its packs anew.
        generation=rt->control.generation;
        totals.clear();
        bindings.assign(rt->scripts.packs().size(),0);
        rt->scripts.measure(true);
    }
    if (now-refreshed>=pause) {
        refreshed=now;
        refresh(now);
    }
}

void PerfMonitor::refresh(uint64_t now) {
    Totals sum{now,spent(),rt->frame,{}};
    const auto costs=rt->scripts.pack_costs();
    sum.packs.assign(costs.begin(),costs.end());
    for (size_t i=0;i<sum.packs.size() && i<bindings.size();++i) sum.packs[i].ns+=bindings[i];
    totals.push_back(std::move(sum));
    while (totals.size()>2 && now-totals[1].at>=averaged) totals.pop_front();
    perf::Report r;
    r.panel=panel;
    r.hidden=rt->mods.hidden();
    r.frames=frames.stats();
    r.seconds=frames.seconds();
    r.hitch=frames.hitch(now);
    r.used=rt->budget.usage;
    r.budget=rt->budget.limit;
    r.peak=rt->budget.peak;
    r.compare=comparison.view(now);
    const auto &a=totals.front(),&b=totals.back();
    if (b.frame!=a.frame) {
        const double n=b.frame-a.frame;
        r.modMs=double(b.mods-a.mods)/1e6/n;
        for (size_t i=0;i<b.packs.size();++i) {
            const auto ns=b.packs[i].ns-a.packs[i].ns,draws=b.packs[i].draws-a.packs[i].draws;
            r.modDraws+=double(draws)/n;
            if (ns) r.packs.push_back({rt->scripts.packs()[i].path,double(ns)/1e6/n,double(draws)/n});
        }
        std::sort(r.packs.begin(),r.packs.end(),[](const auto &x,const auto &y) {return x.ms>y.ms;});
    }
    last=std::move(r);
    if (panel) draw_lines();
}

bool PerfMonitor::Font::draw(const std::u16string &wanted,int pixels) {
    if (pixels==size && std::all_of(wanted.begin(),wanted.end(),[&](char16_t c) {return characters.find(c)!=characters.npos;}))
        return bool(image);
    // Keep what was needed before, as long as there is room. The names of
    // the costliest Mods change places all the time.
    auto set=wanted;
    if (pixels==size) for (const auto c:characters)
        if (set.size()<size_t(maxCharacters) && set.find(c)==set.npos) set+=c;
    if (set.size()>size_t(maxCharacters)) set.resize(maxCharacters);
    *this={};
    characters=set;
    size=pixels;
    const auto dc=CreateCompatibleDC(nullptr);
    if (!dc) return false;
    const auto face=CreateFontW(-pixels,0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,
                                ANTIALIASED_QUALITY,DEFAULT_PITCH|FF_DONTCARE,L"Microsoft YaHei UI");
    const auto oldFace=SelectObject(dc,face);
    TEXTMETRICW metric{};
    GetTextMetricsW(dc,&metric);
    width=columns;
    height=std::max<int>(metric.tmHeight,2*rows);
    for (size_t i=0;i<set.size();++i) {
        SIZE extent{};
        GetTextExtentPoint32W(dc,reinterpret_cast<const wchar_t *>(&set[i]),1,&extent);
        widths[i]=(unsigned char)(std::clamp<LONG>(extent.cx,0,255));
        width=std::max(width,int(widths[i]));
    }
    const int w=width*columns,h=height*rows;
    BITMAPINFO info{};
    info.bmiHeader={sizeof info.bmiHeader,w,-h,1,32,BI_RGB};
    void *bits{};
    const auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    auto pixelsOut=std::make_shared<Bytes>();
    if (bitmap && bits) {
        const auto oldBitmap=SelectObject(dc,bitmap);
        SetTextColor(dc,RGB(255,255,255));
        SetBkMode(dc,TRANSPARENT);
        for (size_t i=0;i<set.size();++i)
            TextOutW(dc,int(i%columns)*width,int(i/columns)*height,reinterpret_cast<const wchar_t *>(&set[i]),1);
        GdiFlush();
        const auto *first=static_cast<const unsigned char *>(bits);
        pixelsOut->assign(first,first+size_t(w)*h*4);
        for (int code=firstCode;code<firstCode+maxCharacters;++code) {
            const int x=(columns-1)*width+code%columns,y=(rows-1)*height+2*(code/columns-2);
            auto *texel=pixelsOut->data()+(size_t(y)*w+x)*4;
            texel[0]=texel[1]=texel[2]=texel[3]=widths[code-firstCode];
        }
        SelectObject(dc,oldBitmap);
    }
    if (bitmap) DeleteObject(bitmap);
    SelectObject(dc,oldFace);
    DeleteObject(face);
    DeleteDC(dc);
    if (pixelsOut->empty()) return false;
    auto data=std::make_shared<Data>();
    data->image=true;
    data->width=u32(w);data->height=u32(h);
    data->format="r8g8b8a8_unorm";
    // The upload path of game images takes pixels from memory. Afterwards the
    // texture is an ordinary one of the runtime's own.
    data->gamePixels=[pixelsOut,w,h](ImagePixels *out) {
        if (!out) return true;
        out->format=VK_FORMAT_R8G8B8A8_UNORM;
        out->width=u32(w);out->height=u32(h);
        out->bytes=*pixelsOut;
        VkBufferImageCopy level{};
        level.imageSubresource={VK_IMAGE_ASPECT_COLOR_BIT,0,0,1};
        level.imageExtent={u32(w),u32(h),1};
        out->levels={level};
        return true;
    };
    View view;
    view.data=data;
    const auto texture=rt->kernels.image(view);
    data->gamePixels={};
    if (!texture || !data->texture) return false;
    image=view;
    return true;
}

void PerfMonitor::draw_lines() {
    lines.clear();
    const auto text=perf::panel_lines(last,chinese);
    std::u16string characters=u"0123456789.%/~ -";
    for (const auto &line:text) for (const auto c:line.text)
        if (characters.find(c)==characters.npos) characters+=c;
    const float w=float(rt->windowW),h=float(rt->windowH);
    if (w<64 || h<64 || font.failed) return;
    if (!font.draw(characters,std::clamp(int(h*15/1080+.5f),12,40))) {
        font.failed=true;
        rt->log<<"Performance panel text unavailable"<<std::endl;
        return;
    }
    const auto line_height=float(font.height),margin=line_height,inset=std::floor(line_height*.5f);
    auto advance=[&](char16_t c) {
        const auto i=font.characters.find(c);
        return i==font.characters.npos?0.f:float(font.widths[i]);
    };
    float widest=0;
    for (const auto &line:text) {
        float width=0;
        for (const auto c:line.text) width+=advance(c);
        widest=std::max(widest,width);
    }
    // The origin is a whole pixel, and a texel covers one.
    const float left=-1+2*margin/w,top=1-2*margin/h;
    for (size_t i=0;i<text.size();++i) {
        const auto &line=text[i];
        auto &item=lines.emplace_back();
        item.image=font.image;
        item.count=4;
        const auto n=std::min<size_t>(line.text.size(),64);
        item.textInstances=u32(n+1);
        auto &p=item.params;
        p={};
        const std::array<float,4> white{.95f,.97f,1,1},amber{1,.72f,.38f,1};
        std::copy_n((line.warn?amber:white).begin(),4,p.begin());
        p[7]=.62f; // black behind all lines, drawn with the first
        p[8]=left;p[9]=top;
        p[10]=left+2*(widest+2*inset)/w;
        p[11]=top-2*(line_height*float(text.size())+inset)/h;
        p[12]=left+2*inset/w;
        p[13]=top-2*(line_height*float(i)+std::floor(inset*.5f))/h;
        p[14]=2/w;p[15]=2/h;
        p[16]=i==0;
        for (size_t j=0;j<n;++j) {
            const auto at=font.characters.find(line.text[j]);
            p[20+j]=float(firstCode+(at==font.characters.npos?0:at));
        }
    }
}

void PerfMonitor::compose(const std::vector<OverlayItem> *items) {
    composed.clear();
    if (items) composed=*items;
    composed.insert(composed.end(),lines.begin(),lines.end());
}

const std::vector<OverlayItem> &window_overlay() {
    static const std::vector<OverlayItem> none;
    if (uid::hud_hidden()) return none;
    if (rt->perf.shown()) return rt->perf.overlay();
    return rt->mods.hidden()?none:rt->scripts.overlay();
}
}
