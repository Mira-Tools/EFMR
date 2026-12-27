#include "steam_mapping.h"
#include "il2cpp.h"
#include <MinHook.h>
#include <atomic>

namespace ef::triton {
namespace {
using namespace il2cpp;
using Tick=void (*)(Object,const void *);
using ButtonCheck=bool (*)(Object,int,int,const void *);
using GetField=void (*)(Object,Object,void *);
struct Event { Object field{},invoke{}; };
struct Panel {
    uid::UnityApi api;
    GetField get{},set{};
    Event start,move,end;
    Object swiping{},sony{},pad{};
    Tick checkInput{},tick{};
    ButtonCheck key{};
    std::atomic<bool> ready{};

    Object read(Object input,Object field) const {
        Object value{};
        get(input,field,&value);
        return value;
    }
    void send(Object input,const Event &event,void **args) const {
        const auto action=read(input,event.field);
        Object exception{};
        if (action) api.runtime_invoke(event.invoke,action,args,&exception);
    }
};
Panel panel;
// An input update can ask for the same key more than once. Latch edges
// and the touch coordinate together, on the game's own input thread.
thread_local Touch frame;
thread_local Swipe swipe;

void check_input(Object input,const void *method) {
    if (panel.ready.load(std::memory_order_acquire)) {
        frame=read_touch();
        if (frame.active && (!panel.read(input,panel.pad) || panel.read(input,panel.sony))) frame={};
    }
    panel.checkInput(input,method);
}

bool button(Object input,int code,int phase,const void *method) {
    if (frame.active && frame.steamInput) {
        if (const auto value=steam_button(frame,code,phase)) return *value;
    }
    return panel.key(input,code,phase,method);
}

void touch_tick(Object input,const void *method) {
    auto event=swipe.update(frame);
    if (event==Swipe::None) return panel.tick(input,method);
    if (event==Swipe::Move) {
        void *args[]={&swipe.delta,&swipe.position};
        panel.send(input,panel.move,args);
        return;
    }
    bool active=event==Swipe::Start;
    panel.set(input,panel.swiping,&active);
    if (active) {
        void *args[]={&swipe.position};
        panel.send(input,panel.start,args);
    } else {
        panel.send(input,panel.end,nullptr);
        panel.tick(input,method);
    }
}

bool bind(const uid::UnityApi &api,HMODULE game,Object klass,void **targets) {
    Fields fields;
    if (!fields.bind(game)) return false;
    panel.api=api;
    panel.get=reinterpret_cast<GetField>(GetProcAddress(game,"il2cpp_field_get_value"));
    panel.set=reinterpret_cast<GetField>(GetProcAddress(game,"il2cpp_field_set_value"));
    auto fromType=reinterpret_cast<Object (*)(Object)>(GetProcAddress(game,"il2cpp_class_from_type"));
    if (!panel.get || !panel.set || !fromType) return false;
    auto field=[&](const char *name,int type) -> Object {
        auto f=fields.class_get_field_from_name(klass,name);
        return f && api.type_get_type(fields.field_get_type(f))==type?f:nullptr;
    };
    panel.swiping=field("<isSwipingTouchPanel>k__BackingField",Boolean);
    panel.sony=field("<gamepadDualShock4Extension>k__BackingField",Class);
    panel.pad=field("<gamepadTemplate>k__BackingField",Class);
    if (!panel.swiping || !panel.sony || !panel.pad) return false;
    auto event=[&](Event &e,const char *name,std::initializer_list<Param> params) {
        e.field=field(name,params.size()?GenericInst:Class);
        if (!e.field) return false;
        const auto action=fromType(fields.field_get_type(e.field));
        e.invoke=find(api,action,"Invoke",Void,params);
        return e.invoke!=nullptr;
    };
    if (!event(panel.start,"onStartSwipeTouchPanel",{{ValueType}}) ||
        !event(panel.move,"onSwipeTouchPanel",{{ValueType},{ValueType}}) ||
        !event(panel.end,"onEndSwipeTouchPanel",{})) return false;
    const Object methods[]={
        find(api,klass,"_CheckInput",Void,{}),
        find(api,klass,"_ControllerTouchPanelTick",Void,{}),
        find(api,klass,"_CheckGamepadKeyCode",Boolean,{{ValueType},{ValueType}})};
    for (int i=0;i<3;++i) {
        if (!methods[i] || !sharers(api,methods[i],game).empty()) return false;
        targets[i]=entry(methods[i],game);
        if (!targets[i]) return false;
    }
    return true;
}
}

bool install_panel(const uid::UnityApi &api,HMODULE game,void *domain) {
    size_t count{};
    const auto assemblies=api.domain_get_assemblies(domain,&count);
    Object klass{};
    for (size_t i=0;assemblies && i<count && !klass;++i) {
        const auto image=api.assembly_get_image(assemblies[i]);
        if (image) klass=api.class_from_name(image,"Beyond.Input","InputManager");
    }
    void *targets[3]{},*next[3]{};
    if (!klass || !bind(api,game,klass,targets)) return false;
    void *hooks[]={reinterpret_cast<void *>(check_input),reinterpret_cast<void *>(touch_tick),reinterpret_cast<void *>(button)};
    int n=0;
    for (;n<3;++n) if (MH_CreateHook(targets[n],hooks[n],&next[n])!=MH_OK) break;
    if (n==3) {
        panel.checkInput=reinterpret_cast<Tick>(next[0]);
        panel.tick=reinterpret_cast<Tick>(next[1]);
        panel.key=reinterpret_cast<ButtonCheck>(next[2]);
        if (MH_EnableHook(targets[1])==MH_OK && MH_EnableHook(targets[2])==MH_OK && MH_EnableHook(targets[0])==MH_OK) {
            panel.ready.store(true,std::memory_order_release);
            return true;
        }
    }
    while (n) MH_RemoveHook(targets[--n]);
    return false;
}
}
