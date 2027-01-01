#include "vulkan/runtime_state.h"
#include "vulkan/hooks.h"
#include "frame.h"
#include "menu_input.h"
#include "uid/damage_text.h"
#include "uid/layers.h"
#include "uid/service.h"
#include "game/lod_lock.h"
#include "game/camera.h"
#include "game/cloth_tune.h"
#include "game/voices.h"
#include "game/dance.h"
#include "game/login.h"
#include "game/dash.h"
#include "game/bone_rules.h"
#include "game/sounds.h"
#include "game/phone_layout.h"
#include "game/squad_fx.h"
#include "game/model_nodes.h"
#include "game/engine_material.h"
#include "game/effects.h"
#include "game/ink_look.h"
#include "game/script_state.h"
#include "game/controllers.h"
#include "key_input.h"
#include "cursor_image.h"
#include <algorithm>
#include <cstring>

namespace ef::vk {
void sample_focus(uint64_t now) {
    if (now-rt->lastFocusSample<4) return;
    rt->lastFocusSample=now;
    DWORD owner=0;
    if (auto window=GetForegroundWindow()) GetWindowThreadProcessId(window,&owner);
    rt->transitions.focus(owner==GetCurrentProcessId());
}
static void sample_cursor(HWND hwnd,const RECT &rect,ef::Frame &frame) {
    const auto &stats=rt->scripts.stats();
    CURSORINFO info{sizeof(CURSORINFO)};
    const bool queried=(stats.cursorShowing || stats.cursorHotspot || stats.cursorImages) && GetCursorInfo(&info);
    POINT point=info.ptScreenPos;
    if (!queried && !GetCursorPos(&point)) return;
    auto &cursor=frame.cursor.emplace();
    cursor.screenX=point.x;cursor.screenY=point.y;
    cursor.showing=queried && (info.flags&CURSOR_SHOWING);
    // GetIconInfo allocates bitmaps. Don't request them for ordinary menus.
    if (queried && info.hCursor && stats.cursorHotspot) {
        ICONINFO icon{};
        if (GetIconInfo(info.hCursor,&icon)) {
            cursor.hotspotX=icon.xHotspot;cursor.hotspotY=icon.yHotspot;
            if (icon.hbmColor) DeleteObject(icon.hbmColor);
            if (icon.hbmMask) DeleteObject(icon.hbmMask);
        }
    }
    if (stats.cursorImages) {
        // A new shape arrives with a new handle. Animated ones keep the first
        // frame. A hidden cursor leaves the last images alone.
        static HCURSOR shown{};
        static CursorImages images;
        if (queried && info.hCursor && info.hCursor!=shown) images=cursor_images(shown=info.hCursor);
        cursor.mask=images.mask;cursor.color=images.color;
    }
    if (ScreenToClient(hwnd,&point)) {
        cursor.windowX=point.x;cursor.windowY=point.y;
        frame.cursorX=float(point.x)/rect.right;frame.cursorY=float(point.y)/rect.bottom;
    }
}
static void present_scripts() {
    controllers::connect();
    auto hwnd=GetForegroundWindow();
    DWORD owner=0;
    const auto windowThread=hwnd?GetWindowThreadProcessId(hwnd,&owner):0;
    const bool focused=owner==GetCurrentProcessId();
    rt->metrics.windowThread=focused?windowThread:0;
    if (focused) {
        uid::on_frame();
        damage_text::on_frame();
        layers::on_frame();
        lod::on_frame();
        camera::on_frame();
        squad::on_frame();
        dance::on_frame();
        nodes::on_frame();
        rules::on_frame();
        materials::on_frame();
        effects::on_frame();
        ink::on_frame();
        state::on_frame();
        sounds::on_frame();
        cloth::on_frame();
        voices::on_frame();
        phone::on_frame();
        login::on_frame();
        dash::on_frame();
    }
    const auto now=std::chrono::steady_clock::now();
    ef::Frame f;
    f.focused=focused;
    f.mouseActivity=menu_mouse_activity();
    f.time=std::chrono::duration<float>(now-rt->started).count();
    f.frameTime=rt->frameTimes.seconds;
    f.fps=rt->frameTimes.fps();
    if (focused) {
        RECT rect{};
        if (GetClientRect(hwnd,&rect) && rect.right>0 && rect.bottom>0) {
            rt->windowW=rect.right;rt->windowH=rect.bottom;
            sample_cursor(hwnd,rect,f);
        }
        f.dpi=float(GetDpiForWindow(hwnd));
    }
    f.width=rt->windowW; f.height=rt->windowH;
    // Every chord this frame reads the same latched inputs.
    auto &shortcuts=rt->shortcuts;
    auto &keys=[&]() -> KeyFrame & {
        Timing::Measure timer{rt->metrics.inputCost};
        return sample_keys(hwnd,focused,shortcuts,rt->log);
    }();
    const bool menuEdge=keys.fresh[VK_OEM_2];
    f.pressed=[&keys](std::string_view chord) {return keys.chord(chord);};
    const bool reload=shortcuts.reload.down(keys);
    if (rt->hunting.enabled())
        rt->hunting.advance(rt->frame-1,rt->log,focused,shortcuts.capture.down(keys),shortcuts.skip.down(keys));
    f.hunting=rt->hunting.enabled();
    f.frameAnalysis=rt->hunting.capturing();
    if (rt->scripts.stats().gameState) f.game=state::values();
    // Control requests run here, between frames, on the thread that owns the scripts.
    const bool requested=rt->control.server.waiting() && take_control();
    const auto generation=rt->control.generation;
    reload_scripts(reload,requested);
    // This frame sampled the old bindings. The new ones start held until
    // the first real release. Focus can also change between two frames.
    auto toggles=[](const Frame &input) {
        uid::sample_hud(input);
        rt->mods.sample(input,rt->log);
        squad::sample(input,rt->log);
        rt->perf.sample(input,rt->log);
        phone::sample(input,rt->log);
    };
    if (generation==rt->control.generation) {
        if (keys.interrupted && focused) toggles({});
        toggles(f);
    }
    // Hidden mods keep running and saving, but their keys and menus see no
    // input, so nothing changes out of sight. Held keys release as on focus loss.
    const bool hidden=rt->mods.hidden();
    if (!rt->binds.empty() && generation==rt->control.generation) {
        static const Frame released{};
        rt->binds.sample(hidden || keys.interrupted?released:f,rt->scripts,rt->diagnostics.controls?&rt->log:nullptr);
    }
    if (hidden) f.pressed=[](std::string_view) {return false;};
    f.actions=control_actions(hidden);
    const auto before=rt->scripts.stats().keyActivations;
    {
        Timing::Measure timer{rt->metrics.presentScriptCost};
        dance::Stage stage;
        if (rt->scripts.stats().features.motionClock) {
            stage=dance::stage();
            f.performance={stage.active,stage.time,stage.length,stage.id};
        }
        rt->scripts.present(f);
        uid::script_hud(rt->scripts,hidden);
        nodes::publish(rt->scripts,hidden);
        rules::publish(rt->scripts,hidden);
        materials::publish(rt->scripts,hidden);
        effects::publish(rt->scripts,hidden);
        sounds::publish(rt->scripts,hidden);
    }
    if (!f.actions.empty()) finish_control();
    if (!rt->control.listings.empty()) finish_layers();
    static std::vector<menu::Rect> widgets;
    widgets.clear();
    for (const auto &item:rt->scripts.overlay())
        if (item.widget) widgets.push_back({item.params[0],item.params[1],item.params[2],item.params[3]});
    filter_menu_input(focused && !hidden?hwnd:nullptr,widgets,rt->scripts.gamepad_menu(),rt->log);
    if (menuEdge && rt->diagnostics.enabled && rt->diagnostics.menu) {
        rt->log<<"Menu shortcut frame="<<rt->frame<<" accepted="<<rt->scripts.stats().keyActivations-before<<std::endl;
        rt->traceMenu=3;
    }
    if (rt->traceMenu) {
        --rt->traceMenu;
        rt->log<<"Menu frame="<<rt->frame<<" items="<<rt->scripts.overlay().size()
               <<" owner="<<rt->scripts.value("$\\local\\modularmenufocus\\owner")<<std::endl;
    }
    if (rt->perf.shown()) rt->perf.compose(hidden?nullptr:&rt->scripts.overlay());
    rt->activity.publish(rt->scripts,f.time);
    publish_control();
    if (now-rt->saved>std::chrono::seconds(2)) {
        rt->scripts.persist(rt->base/"efmr-user.ini");
        rt->saved=now;
    }
}

void end_frame(char boundary) {
    rt->watchDepthCopy.store(false,std::memory_order_relaxed);
    const auto now=uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
    const auto last=rt->frameTimes.last;
    if (rt->diagnostics.enabled && rt->diagnostics.slow) {
        ULONG64 cycles{};
        QueryThreadCycleTime(GetCurrentThread(),&cycles);
        rt->metrics.finish_frame(rt->frame,last,now,boundary,rt->transitions.focused(),GetCurrentThreadId(),
                                 cycles,rt->kernels.current_stats());
    } else rt->metrics.finish_pipelines(rt->frame,0);
    rt->frameTimes.note(now);
    if (rt->perf.active()) rt->perf.frame(now,last && now>last?now-last:0);
    std::optional<Timing::Measure> maintenance(std::in_place,rt->metrics.maintenanceCost);
    if (rt->metrics.sampleStart && rt->frame==rt->metrics.sampleStart+1) {
        for (const auto &[key,n]:rt->metrics.samples)
            rt->log<<"passes "<<rt->metrics.sampleStart<<" "<<n[0]<<"/"<<n[1]<<" "<<key<<'\n';
        rt->metrics.samples.clear();
        rt->metrics.sampleStart=0;
        rt->log.flush();
    }
    const bool capture=rt->diagnostics.sampling() && rt->transitions.finish(rt->frame,boundary,[](const auto &s) {
        rt->log<<"transition frame="<<s.frame<<" by="<<s.boundary<<" focus="<<s.focus
               <<" focusChanged="<<s.focusChange<<" multi="<<s.multi<<" rateChanged="<<s.rateChange
               <<" presents="<<s.presents<<" during="<<s.during<<" batches="<<s.batches
               <<" signalled="<<s.signals<<" paired="<<s.paired<<" unmatched="<<s.unpaired
               <<" mismatches="<<s.mismatches<<" example="<<std::hex<<s.example<<std::dec<<'\n';
    });
    if (rt->uiProbe.enabled()) rt->uiProbe.end_frame(rt->frame,rt->log);
    ++rt->frame;
    if (capture && !rt->metrics.sampleStart) rt->metrics.sampleStart=rt->frame;
    rt->meshes.expire(rt->frame);
    rt->uploads.expire(rt->frame,rt->budget.limit && rt->budget.usage>=rt->budget.limit-rt->budget.limit/10);
    rt->kernels.advance_images(GetTickCount64());
    maintenance.reset();
    Timing::Measure timer{rt->metrics.uiCost};
    try { present_scripts(); } catch (...) { rt->log<<"Frame scripts failed"<<std::endl; }
    // Non-indexed draws read this without the guard. The gate follows one frame late.
    rt->scaledVertices.store(rt->watchScaledCommands && rt->scripts.follow_active(),std::memory_order_relaxed);
}
void onSetLatencyMarkerNV(PFN_vkSetLatencyMarkerNV next,VkDevice device,VkSwapchainKHR swapchain,const VkSetLatencyMarkerInfoNV *info) {
    next(device,swapchain,info);
    if (device==active.load() && info && info->marker==VK_LATENCY_MARKER_PRESENT_START_NV) {
        std::unique_lock lock(rt->guard);
        if (rt->clock.marker(info->presentID,GetTickCount64())) end_frame('R');
    }
}
} // namespace ef::vk
