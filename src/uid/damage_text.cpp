#include "damage_text.h"
#include "game/il2cpp.h"
#include <MinHook.h>
#include <array>
#include <ostream>
#include <thread>

namespace ef::damage_text {
namespace {
enum class State { Idle, Pending, Connecting, Unavailable, Ready };
constexpr const char *labels[]={"off","waiting for Unity","starting","unavailable","active"};
// The current panel and the one it replaced, which the game still ships.
constexpr const char *panels[]={"DamageTextCtrlV2","DamageTextCtrl"};
constexpr const char *method="_OnHpChanged";
constexpr size_t count=std::size(panels);
// _OnHpChanged(in EventData<AbilitySystem.Modifier>), passed on as it comes.
using Changed=void (*)(void *self,void *event,const void *info);

struct Text {
    std::atomic<State> state{State::Idle};
    std::atomic<bool> hide{};
    std::atomic<uint64_t> hidden{};
    // Each stored before its hook is enabled.
    std::array<Changed,count> originals{};
    // Written by the connecting thread before it publishes the state.
    unsigned hooks{};
    std::string missing;
    // Render thread only.
    unsigned attempts{};
    uint64_t nextAttempt{},reportedHidden{};
    State reported=State::Idle;
    bool reportedHide{};
};
// The loader pins the runtime for the process lifetime: never destroyed.
Text &text() {static auto *t=new Text;return *t;}

template<size_t I> void changed(void *self,void *event,const void *info) {
    auto &t=text();
    if (t.hide.load(std::memory_order_relaxed)) {
        t.hidden.fetch_add(1,std::memory_order_relaxed);
        return;
    }
    t.originals[I](self,event,info);
}
constexpr std::array<Changed,count> detours{&changed<0>,&changed<1>};

State connect(Text &t) {
    using namespace il2cpp;
    const auto game=GetModuleHandleW(L"GameAssembly.dll");
    if (!game) return State::Pending;
    uid::UnityApi api;
    t.missing.clear();
    if (!api.bind(game)) {
        t.missing="il2cpp exports";
        return State::Unavailable;
    }
    const auto domain=api.domain_get();
    if (!domain) return State::Pending;
    const auto thread=api.thread_attach(domain);
    if (!thread) return State::Unavailable;
    size_t loaded{};
    const auto assemblies=api.domain_get_assemblies(domain,&loaded);
    std::array<void *,count> targets{};
    for (size_t p=0;p<count;++p) {
        Object klass{};
        for (size_t i=0;assemblies && i<loaded && !klass;++i)
            if (const auto image=api.assembly_get_image(assemblies[i])) klass=api.class_from_name(image,"Beyond.UI",panels[p]);
        if (klass) targets[p]=entry(find(api,klass,method,Void,{{GenericInst}}),game);
        if (!targets[p])
            t.missing+=std::string(t.missing.empty()?"":",")+panels[p]+'.'+method+
                       (klass?" ("+signatures(api,klass,method)+')':"");
    }
    api.thread_detach(thread);
    if (!assemblies || !loaded) return State::Pending;
    for (size_t p=0;p<count;++p) {
        if (!targets[p] || t.originals[p]) continue;
        void *next{};
        bool enabled=MH_CreateHook(targets[p],reinterpret_cast<void *>(detours[p]),&next)==MH_OK;
        if (enabled) {
            t.originals[p]=reinterpret_cast<Changed>(next);
            enabled=MH_EnableHook(targets[p])==MH_OK;
            if (!enabled) {
                MH_RemoveHook(targets[p]);
                t.originals[p]=nullptr;
            }
        }
        if (enabled) ++t.hooks;
        else t.missing+=std::string(t.missing.empty()?"":",")+panels[p]+" hook";
    }
    return t.hooks?State::Ready:State::Unavailable;
}
}

void configure(bool shown,std::ostream &log) {
    auto &t=text();
    if (t.hide.exchange(!shown)!=!shown) log<<"Damage text "<<(shown?"shown":"hidden")<<'\n';
    const auto state=t.state.load();
    // Shown, the game is left alone until numbers are hidden for the first time.
    if (!shown && (state==State::Idle || state==State::Unavailable)) {
        t.attempts=0;
        t.nextAttempt=0;
        t.state.store(State::Pending);
    } else if (shown && state==State::Pending) t.state.store(State::Idle);
}

void on_frame() {
    auto &t=text();
    if (t.state.load(std::memory_order_relaxed)!=State::Pending) return;
    // The first frames can predate the managed game code. Leave the launch a
    // few seconds, then retry with backoff.
    const auto now=GetTickCount64();
    if (!t.nextAttempt) {t.nextAttempt=now+3000;return;}
    if (now<t.nextAttempt) return;
    if (t.attempts==6) {t.state.store(State::Unavailable);return;}
    t.nextAttempt=now+(1000ull<<t.attempts++);
    t.state.store(State::Connecting);
    try {
        std::thread([&t] {
            try {t.state.store(connect(t));}
            catch (...) {t.state.store(State::Unavailable);}
        }).detach();
    } catch (...) {t.state.store(State::Unavailable);}
}

void report(std::ostream &log) {
    auto &t=text();
    const auto state=t.state.load();
    const bool hide=t.hide.load();
    const auto hidden=t.hidden.load();
    if (state==t.reported && hide==t.reportedHide && hidden==t.reportedHidden) return;
    t.reported=state;
    t.reportedHide=hide;
    t.reportedHidden=hidden;
    log<<"Damage text "<<labels[unsigned(state)]<<(hide?"":" (shown)");
    if (state==State::Ready || state==State::Unavailable) {
        log<<" hooks="<<t.hooks<<" hidden="<<hidden;
        if (!t.missing.empty()) log<<" missing="<<t.missing;
    }
    log<<std::endl;
}
}
