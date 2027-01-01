#include "control.h"
#include "game/camera.h"
#include "game/dance.h"
#include "game/phone_layout.h"
#include "game/dash.h"
#include "game/login.h"
#include "game/squad_fx.h"
#include "game/voices.h"
#include "uid/layers.h"
#include "uid/service.h"
#include "vulkan/runtime_state.h"

namespace ef::vk {
using control::Error;
namespace {
void reply(control::Exchange &exchange,std::string text) {rt->control.server.complete(exchange,std::move(text));}

control::Status current() {
    const auto &c=rt->control;
    const auto &stats=rt->scripts.stats();
    return {true,rt->mods.hidden(),rt->scripts.options().menuOnly,rt->scriptReload.active(),c.generation,
            uint32_t(stats.files),uint32_t(stats.nativeEntries),uint32_t(stats.fallbackPacks),c.failures};
}

// What a reload would report about the scripts as they are.
control::Reload loaded() {
    const auto &stats=rt->scripts.stats();
    return {true,{},rt->control.generation,uint32_t(stats.files),uint32_t(stats.nativeEntries),uint32_t(stats.fallbackPacks),
            uint32_t(stats.shaderConflicts),rt->control.failures,uint32_t(stats.unprovided)};
}

void note(const control::Request &request,Error error) {
    if (!rt->diagnostics.controls) return;
    rt->log<<"Control "<<control::command_name(request.command)<<" request="<<request.id
           <<" result="<<(error==Error::None?std::string_view("ok"):control::error_name(error))<<'\n';
}
}

void start_control(const char *version) {
    if (const auto error=rt->control.server.start(control::Server::default_name(),version))
        rt->log<<"Control pipe unavailable error="<<error<<std::endl;
    else rt->log<<"Control pipe EFMR.Control."<<GetCurrentProcessId()<<std::endl;
}

void configure_binds() {
    rt->binds.configure(rt->base,rt->scripts,camera::published_settings(),dance::published_settings(),
                        rt->hunting.enabled(),rt->log);
}

bool take_control() {
    auto &c=rt->control;
    bool reload=false;
    const auto status=current();
    for (const auto &exchange:c.server.take()) {
        if (!c.server.begin(*exchange)) continue;
        const auto &request=exchange->request;
        if (const auto error=control::admit(request,status);error!=Error::None) {
            note(request,error);
            reply(*exchange,control::error_reply(request.id,error));
            continue;
        }
        switch (request.command) {
        case control::Command::Status:
            reply(*exchange,control::status_reply(request.id,c.server.version(),status));
            break;
        case control::Command::Diagnostics: {
            bool ok=false;
            try {
                ok=configure_diagnostics(request.diagnostics);
                // The capture keys come and go with the capture.
                if (!rt->binds.empty()) configure_binds();
            } catch (...) {}
            reply(*exchange,ok?control::done_reply(request.id):control::error_reply(request.id,Error::Failed));
            break;
        }
        case control::Command::Reload:
            if (rt->diagnostics.controls) rt->log<<"Control reload request="<<request.id<<'\n';
            c.reloads.push_back(exchange);
            reload=true;
            break;
        case control::Command::Mods: {
            const bool changed=rt->mods.set(request.alternate,rt->log);
            note(request,Error::None);
            reply(*exchange,control::mods_reply(request.id,rt->mods.hidden(),changed));
            break;
        }
        case control::Command::Files: {
            try {
                reply(*exchange,control::files_reply(request.id,c.generation,request.target,rt->scripts.loaded_files()));
            } catch (...) {reply(*exchange,control::error_reply(request.id,Error::Failed));}
            break;
        }
        case control::Command::Hotkeys: {
            try {
                control::Hotkeys snapshot;
                rt->scripts.hotkeys(snapshot,{uid::hud_shortcut_enabled(),rt->mods.enabled(),squad::shortcut_enabled(),
                                              camera::published_settings(),rt->hunting.enabled(),
                                              rt->shortcuts.capture.code!=0,rt->shortcuts.skip.code!=0,&rt->binds,rt->perf.enabled(),phone::shortcut_enabled()});
                snapshot.outline=squad::outline_shown();
                const auto layout=phone::status();
                snapshot.phone={layout.enabled,layout.state,layout.shown,layout.by,layout.missing,layout.keysLost};
                reply(*exchange,control::hotkeys_reply(request.id,c.generation,rt->mods.hidden(),snapshot));
            } catch (...) {reply(*exchange,control::error_reply(request.id,Error::Failed));}
            break;
        }
        case control::Command::Play:
        case control::Command::Pause:
        case control::Command::Stop:
        case control::Command::Speed: {
            const auto error=control::animate(rt->scripts,request);
            note(request,error);
            reply(*exchange,error==Error::None?control::done_reply(request.id):control::error_reply(request.id,error));
            break;
        }
        case control::Command::Motion: {
            try {
                uint32_t library{};
                const auto sets=dance::library(library);
                auto error=Error::None;
                using enum control::MotionPart;
                switch (request.motion) {
                case Show:break;
                case Play:
                    if (request.generation!=library) error=Error::Stale;
                    else if (!dance::play(request.target)) error=Error::NotFound;
                    break;
                case Stop:dance::stop();break;
                case Pause:dance::pause(true);break;
                case Resume:dance::pause(false);break;
                case Seek:dance::seek(request.value);break;
                case Loop:dance::loop(request.alternate);break;
                case Reload: {
                    const auto keys=dance::published_settings().keys;
                    dance::configure(rt->base,rt->scripts,rt->log,false);
                    if (dance::published_settings().keys!=keys) configure_binds();
                    break;
                }
                case Place:
                    if (!dance::place(request.target,{request.place[0],request.place[1],request.place[2],request.place[3]})) error=Error::Range;
                    break;
                }
                if (request.motion!=Show) note(request,error);
                reply(*exchange,error!=Error::None?control::error_reply(request.id,error):
                    request.motion==Show?control::motion_reply(request.id,library,sets,dance::status()):control::done_reply(request.id));
            } catch (...) {reply(*exchange,control::error_reply(request.id,Error::Failed));}
            break;
        }
        case control::Command::Pack: {
            try {
                if (request.pack==control::PackPart::Show) {
                    reply(*exchange,control::packs_reply(request.id,c.generation,rt->scripts));
                    break;
                }
                auto next=c.packs;
                std::vector<const PackNeed *> blocking;
                const auto error=control::choose_packs(request,rt->scripts,next,blocking);
                note(request,error);
                if (error==Error::Required) {
                    for (const auto *need:blocking)
                        rt->log<<"Pack kept for "<<rt->scripts.packs()[need->user].path<<" name="<<need->name<<'\n';
                    reply(*exchange,control::required_reply(request.id,rt->scripts,blocking));
                } else if (error!=Error::None) reply(*exchange,control::error_reply(request.id,error));
                else if (next==c.loadedPacks && !rt->scriptReload.active()) reply(*exchange,control::reload_reply(request.id,loaded()));
                else {
                    // A folder leaves or joins as if it were renamed, so the
                    // scripts load again and every key and selector is free.
                    c.packs=std::move(next);
                    c.reloads.push_back(exchange);
                    reload=true;
                }
            } catch (...) {reply(*exchange,control::error_reply(request.id,Error::Failed));}
            break;
        }
        case control::Command::Values: {
            try {
                reply(*exchange,request.target>=rt->scripts.packs().size()?control::error_reply(request.id,Error::NotFound):
                    control::values_reply(request.id,c.generation,request.target,rt->scripts.public_values(request.target)));
            } catch (...) {reply(*exchange,control::error_reply(request.id,Error::Failed));}
            break;
        }
        case control::Command::Set: {
            auto error=Error::Failed;
            try {error=control::outcome_error(rt->scripts.assign(request.target,request.values));} catch (...) {}
            note(request,error);
            reply(*exchange,error==Error::None?control::done_reply(request.id):control::error_reply(request.id,error));
            break;
        }
        case control::Command::Perf: {
            const auto now=rt->frameTimes.last;
            using enum control::PerfPart;
            auto error=Error::None;
            if (request.perf==Panel) rt->perf.show(request.alternate,rt->log);
            else if (request.perf==Compare && !rt->perf.compare(now)) error=Error::Unavailable;
            else if (request.perf==Cancel) rt->perf.cancel();
            if (request.perf!=Report) note(request,error);
            reply(*exchange,error!=Error::None?control::error_reply(request.id,error):control::perf_reply(request.id,rt->perf.ask(now)));
            break;
        }
        case control::Command::Layers: {
            auto error=Error::None;
            if (request.layers==control::LayersPart::ShowAll) layers::show_all();
            else if (request.layers==control::LayersPart::Set) {
                if (!layers::set(request.on,false) || !layers::set(request.off,true)) error=Error::NotFound;
            } else if (const auto number=layers::ask()) {
                c.listings.push_back({exchange,number,GetTickCount64()+2000});
                break;
            } else {
                reply(*exchange,control::layers_reply(request.id,layers::listing()));
                break;
            }
            note(request,error);
            reply(*exchange,error==Error::None?control::done_reply(request.id):control::error_reply(request.id,error));
            break;
        }
        case control::Command::Voices: {
            try {reply(*exchange,control::voices_reply(request.id,voices::status()));}
            catch (...) {reply(*exchange,control::error_reply(request.id,Error::Failed));}
            break;
        }
        case control::Command::Dash: {
            try {reply(*exchange,control::dash_reply(request.id,dash::status()));}
            catch (...) {reply(*exchange,control::error_reply(request.id,Error::Failed));}
            break;
        }
        case control::Command::Login: {
            try {reply(*exchange,control::login_reply(request.id,login::status()));}
            catch (...) {reply(*exchange,control::error_reply(request.id,Error::Failed));}
            break;
        }
        case control::Command::List: {
            control::Snapshot snapshot;
            try {
                rt->scripts.describe(snapshot);
                reply(*exchange,control::list_reply(request.id,c.generation,snapshot));
            } catch (...) {reply(*exchange,control::error_reply(request.id,Error::Failed));}
            break;
        }
        default:
            c.actions.push_back(exchange);
            break;
        }
    }
    return reload;
}

std::span<ControlAction> control_actions(bool hidden) {
    auto &c=rt->control;
    c.applied.clear();
    const auto own=rt->binds.actions();
    if (c.actions.empty() && own.empty()) return {};
    // A reload or the mods shortcut since admission also rejects them.
    std::erase_if(c.actions,[&](const auto &exchange) {
        const auto &request=exchange->request;
        const auto error=hidden?Error::ModsHidden:request.generation!=c.generation?Error::Stale:Error::None;
        if (error==Error::None) return false;
        note(request,error);
        reply(*exchange,control::error_reply(request.id,error));
        return true;
    });
    for (const auto &exchange:c.actions) c.applied.push_back(control::action(exchange->request));
    c.applied.insert(c.applied.end(),own.begin(),own.end());
    return c.applied;
}

void finish_control() {
    auto &c=rt->control;
    rt->binds.finish(std::span(c.applied).subspan(std::min(c.actions.size(),c.applied.size())),
                     rt->diagnostics.controls?&rt->log:nullptr);
    size_t kept=0;
    for (size_t i=0;i<c.actions.size();++i) {
        const auto outcome=i<c.applied.size()?c.applied[i].outcome:ControlAction::Pending;
        if (outcome==ControlAction::Pending) {
            if (kept!=i) c.actions[kept]=std::move(c.actions[i]);
            ++kept;
            continue;
        }
        auto &exchange=*c.actions[i];
        const auto error=control::outcome_error(outcome);
        note(exchange.request,error);
        reply(exchange,error==Error::None?control::done_reply(exchange.request.id):
                                          control::error_reply(exchange.request.id,error));
    }
    c.actions.resize(kept);
    c.applied.clear();
}

void finish_layers() {
    std::erase_if(rt->control.listings,[](const ControlState::Listing &item) {
        const auto &id=item.exchange->request.id;
        if (layers::answered(item.number)) reply(*item.exchange,control::layers_reply(id,layers::listing()));
        // No frame of the game's own, for example while it loads.
        else if (GetTickCount64()>=item.until) reply(*item.exchange,control::error_reply(id,Error::Unavailable));
        else return false;
        return true;
    });
}

void control_loaded() {
    auto &c=rt->control;
    ++c.generation;
    c.failures=uint32_t(rt->scripts.failure_count());
}

void control_settled(control::Reload reload) {
    auto &c=rt->control;
    reload.generation=c.generation;
    // A load that failed leaves the folders as they were.
    if (reload.ok) c.loadedPacks=c.packs;
    else c.packs=c.loadedPacks;
    std::string requests;
    for (const auto &exchange:c.reloads) {
        if (!requests.empty()) requests+=',';
        requests+=exchange->request.id;
    }
    rt->log<<control::settled_line(requests,reload)<<std::endl;
    for (const auto &exchange:c.reloads) reply(*exchange,control::reload_reply(exchange->request.id,reload));
    c.reloads.clear();
}

void publish_control() {
    auto &c=rt->control;
    const auto status=current();
    if (status==c.published) return;
    c.published=status;
    c.server.publish(status);
}

void close_control() {
    auto &c=rt->control;
    for (auto *list:{&c.reloads,&c.actions})
        for (const auto &exchange:*list) reply(*exchange,control::error_reply(exchange->request.id,Error::NotReady));
    for (const auto &item:c.listings) reply(*item.exchange,control::error_reply(item.exchange->request.id,Error::NotReady));
    c.reloads.clear();
    c.actions.clear();
    c.listings.clear();
    c.applied.clear();
    // The next device loads every folder.
    c.packs=c.loadedPacks={};
    c.published={};
    c.server.publish(c.published);
}
}
