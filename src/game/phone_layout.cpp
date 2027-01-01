#include "phone_layout.h"
#include "engine_link.h"
#include "phone_rules.h"
#include "world_tick.h"
#include "script/options.h"
#include <MinHook.h>
#include <ostream>

namespace ef::phone {
namespace {
using namespace il2cpp;
using engine::Call;
using engine::field;
// Frames until the controls that the game lays out anew have settled.
constexpr unsigned settleFrames=30;
// Beyond.UI.CustomUIStyle.OverrideValidState.
enum Forced : int32_t {None,Valid,NotValid};

int32_t number(Object o,size_t offset) {
    int32_t value{};
    std::memcpy(&value,static_cast<char *>(o)+offset,sizeof value);
    return value;
}
void set_number(Object o,size_t offset,int32_t value) {std::memcpy(static_cast<char *>(o)+offset,&value,sizeof value);}

struct Module {
    engine::Live game;
    engine::Link link;
    Object inputType{},changed{}; // static fields
    Call<void(Object)> invoke;
    Call<float(Object,Object,bool)> setState;
    // A control that is there for some inputs only, the states of a control
    // by input, and the variants of a control that a Lua view may hold.
    struct {size_t type,forced;} style{};
    struct {size_t configs,mask,states,controller,name;} states{};
    struct {size_t extra,styles,style;} view{};
    struct {size_t kind,handler,radius;} skill{};
    // Optional from here on. Views that are open find their variants again
    // when the game announces the device, as it does after a change.
    Call<void(int32_t,int32_t)> announce;
    Object messages{};
    size_t message=SIZE_MAX;
    Object inputs{};
    size_t changing=SIZE_MAX,actions=SIZE_MAX;
    Call<bool(Object,int32_t,bool)> bound;
    std::string note;
    // The originals behind the hooks.
    bool (*valid)(Object,const void *){};
    void (*update)(Object,const void *){};
    void (*bind)(Object,Object,const void *){};
    bool (*touch)(const void *){};
    int32_t (*type)(const void *){};
    void (*press)(Object,Object,const void *){};

    // What the player asked for and where: the switch in bit 0.
    std::atomic<uint32_t> asked{};

    // Main thread only.
    Board board;
    std::vector<std::string> before;
    unsigned settle{};
    engine::Notes notes;

    std::atomic<int> shown{Unknown};
    std::atomic<By> by{};
    std::atomic<unsigned> switches{},lost{},failures{};

    // Render thread only.
    std::filesystem::path base;
    Shortcut shortcut;
    struct Snapshot {
        int state{},shown{Unknown};
        By by{};
        unsigned switches{},lost{},failures{};
        bool operator==(const Snapshot &) const=default;
    } reported;

    int input() const {
        int value=Unknown;
        game.fields.field_static_get_value(inputType,&value);
        return value;
    }
    // Whether the layout for touch stands in for the one of the input now.
    bool stands_in() const {return link.on_main() && board.on && layout(true,input())==Touch;}
    void failed() {failures.fetch_add(1,std::memory_order_relaxed);}
};
// The loader pins the runtime for the process lifetime: never destroyed.
Module &mod() {static auto *m=new Module;return *m;}
std::atomic<Module *> made{};

// CustomUIStyle.get_isValid: whether a control is there for the input. It
// shows and hides the control, and picks the variant a view holds.
bool valid(Object self,const void *method) {
    auto &s=mod();
    const bool own=s.valid(self,method);
    // The game can settle it for one control. That stays.
    if (!s.stands_in() || number(self,s.style.forced)!=None) return own;
    return shows(number(self,s.style.type),Touch);
}

// What UIStyleByState.UpdateStyle does, for another input than the one in
// use. False if the control has no state for touch.
bool apply_states(Module &s,Object self) {
    std::vector<Object> configs,states;
    bool found=false;
    s.game.append(field(self,s.states.configs),configs);
    for (const auto config:configs) {
        if (!matches(number(config,s.states.mask),Touch)) continue;
        found=true;
        states.clear();
        s.game.append(field(config,s.states.states),states);
        for (const auto state:states)
            if (const auto controller=field(state,s.states.controller);s.game.alive(controller))
                s.setState(controller,field(state,s.states.name),true);
    }
    return found;
}
void update(Object self,const void *method) {
    auto &s=mod();
    if (s.stands_in()) {
        try {if (apply_states(s,self)) return;}
        catch (...) {s.failed();}
    }
    s.update(self,method);
}

// A field of a generic class, whose offset only its objects know.
size_t place(const Module &s,Object o,const char *name) {
    const auto found=s.game.fields.class_get_field_from_name(s.game.object_class(o),name);
    if (!found) throw std::runtime_error(name);
    return s.game.fields.field_get_offset(found);
}
// The used entries of a System.Collections.Generic.Dictionary.
struct Pair {
    int32_t hash,next;
    Object key,value;
};
template<class F> void each(const Module &s,Object dictionary,F use) {
    if (!dictionary) return;
    const auto entries=field(dictionary,place(s,dictionary,"_entries"));
    const auto count=std::min(engine::length(entries),size_t(std::max(number(dictionary,place(s,dictionary,"_count")),0)));
    for (size_t i=0;i<count;++i)
        if (const auto &pair=engine::elements<Pair>(entries)[i];pair.hash>=0 && pair.key && pair.value) use(pair);
}

// LuaReference._BindSelfReferences gives a view of the interface the
// variants of its controls that are there for the input. The game compiled
// the test into it, which still honours what is settled for one control.
struct Settled {
    Module &s;
    std::vector<std::pair<Object,Forced>> styles;
    void add(Object view) {
        const auto extra=field(view,s.view.extra);
        each(s,extra?field(extra,place(s,extra,"m_data")):nullptr,[&](const Pair &control) {
            std::vector<Object> variants;
            s.game.append(field(control.value,s.view.styles),variants);
            for (const auto variant:variants) {
                const auto style=field(variant,s.view.style);
                if (!s.game.alive(style) || number(style,s.style.forced)!=None) continue;
                styles.emplace_back(style,shows(number(style,s.style.type),Touch)?Valid:NotValid);
                set_number(style,s.style.forced,styles.back().second);
            }
        });
    }
    ~Settled() {
        for (const auto &[style,forced]:styles)
            if (number(style,s.style.forced)==forced) set_number(style,s.style.forced,None);
    }
};
void bind(Object self,Object table,const void *method) {
    auto &s=mod();
    Settled settled{s};
    if (s.stands_in()) {
        try {settled.add(self);}
        catch (...) {s.failed();}
    }
    s.bind(self,table,method);
}

// DeviceInfo.get_usingTouch and get_inputType. The interface is mostly Lua,
// which asks these for its panels. It calls through a delegate and passes the
// method along. The engine calls them directly, without a method, or reads
// the value itself, and has to know the real device for the camera, the
// movement and the timing of commands. What Lua asks in every frame, to read
// the mouse and the keys, is get_usingKeyboard. That stays as it is.
bool using_touch(const void *method) {
    auto &s=mod();
    const bool own=s.touch(method);
    return own || (method && s.stands_in());
}
int32_t input_type(const void *method) {
    auto &s=mod();
    const auto own=s.type(method);
    return method && s.stands_in()?Touch:own;
}

// SkillButton.OnPressSkillStart. The button of the touch layout has the same
// keys as the others, whose presses come without a pointer.
void press_skill(Object self,Object pointer,const void *method) {
    auto &s=mod();
    if (number(self,s.skill.kind)==Touch)
        if (const auto handler=field(self,s.skill.handler)) {
            float radius;
            std::memcpy(&radius,static_cast<char *>(handler)+s.skill.radius,sizeof radius);
            radius=press_radius(radius,!pointer && s.stands_in());
            std::memcpy(static_cast<char *>(handler)+s.skill.radius,&radius,sizeof radius);
        }
    s.press(self,pointer,method);
}

// The actions that have a key at work right now, sorted.
std::vector<std::string> working_keys(const Module &s) {
    std::vector<std::string> out;
    const auto manager=s.bound && s.actions!=SIZE_MAX?s.game.read_static(s.inputs):nullptr;
    struct Slot {int32_t hash,next,id;};
    each(s,manager?field(manager,s.actions):nullptr,[&](const Pair &action) {
        const auto slots=field(action.value,place(s,action.value,"_slots"));
        const auto count=std::min(engine::length(slots),size_t(std::max(number(action.value,place(s,action.value,"_lastIndex")),0)));
        for (size_t i=0;i<count;++i) {
            const auto &slot=engine::elements<Slot>(slots)[i];
            if (slot.hash<0 || !s.bound(manager,slot.id,false)) continue;
            out.push_back(s.game.text(action.key));
            break;
        }
    });
    std::sort(out.begin(),out.end());
    return out;
}
void compare_keys(Module &s) {
    const auto lost=lost_keys(s.before,working_keys(s));
    s.before.clear();
    s.lost.store(unsigned(lost.size()),std::memory_order_relaxed);
    if (lost.empty()) return;
    std::string names;
    for (const auto &name:lost) if (names.size()<600) names+=(names.empty()?"":" ")+name;
    s.notes.add("Phone layout: no control on screen takes these keys any more: "+names);
}

// The end of DeviceInfo.ChangeInputType, without the change before it and
// without its report to the game's servers: every control asks again, and
// the scripts open the panels that go with the layout.
void lay_out(Module &s) {
    s.before.clear();
    s.settle=0;
    s.lost.store(0,std::memory_order_relaxed);
    if (s.board.on) {
        try {
            s.before=working_keys(s);
            s.settle=settleFrames;
        } catch (...) {s.failed();}
    }
    s.switches.fetch_add(1,std::memory_order_relaxed);
    if (const auto listeners=s.game.read_static(s.changed)) s.invoke(listeners);
    const auto messages=s.announce?s.game.read_static(s.messages):nullptr;
    if (messages) s.announce(number(messages,s.message),s.board.shown());
}
bool device_changing(const Module &s) {
    const auto manager=s.changing==SIZE_MAX?nullptr:s.game.read_static(s.inputs);
    return manager && static_cast<const char *>(manager)[s.changing];
}
void tick(void *,float) {
    auto &s=mod();
    const auto asked=s.asked.load(std::memory_order_relaxed);
    // Once it was on it keeps track of the device, for the report.
    if ((!(asked&1) && s.board.input==Unknown) || !s.link.on_main()) return;
    // A managed exception must not unwind into the game's caller.
    try {
        const int input=s.input();
        if (s.board.step(asked&1,By(asked>>1),input,device_changing(s))) lay_out(s);
        else if (s.settle && s.board.shown()!=Touch) s.settle=0;
        else if (s.settle && !--s.settle) compare_keys(s);
    } catch (...) {s.failed();}
    s.shown.store(s.board.shown(),std::memory_order_relaxed);
    s.by.store(s.board.by,std::memory_order_relaxed);
}

template<class F> void hook(engine::Binder &b,const Call<void()> &method,const char *name,F detour,F &original) {
    if (original || !method) return;
    const auto target=reinterpret_cast<void *>(method.fn);
    void *next{};
    if (MH_CreateHook(target,reinterpret_cast<void *>(detour),&next)==MH_OK) {
        original=reinterpret_cast<F>(next);
        if (MH_EnableHook(target)==MH_OK) return;
        MH_RemoveHook(target);
        original=nullptr;
    }
    b.lack(std::string(name)+" hook");
}
Object nested(engine::Binder &b,Object klass,const char *name) {
    Object (*types)(Object,Object *){};
    const char *(*called)(Object){};
    if (!klass || !b.exported(types,"il2cpp_class_get_nested_types") || !b.exported(called,"il2cpp_class_get_name")) return nullptr;
    Object iter{};
    while (const auto inner=types(klass,&iter)) if (!std::strcmp(called(inner),name)) return inner;
    b.lack(name);
    return nullptr;
}
// The instance field of Beyond.Singleton, a static of the parent class.
Object instance(engine::Binder &b,Object klass) {return b.statics(klass?b.api.class_get_parent(klass):nullptr,"s_instance");}

// EventManager.SendGlobal<InputType>. The metadata lists the open form
// only. Reflection closes it, which finds the code the game calls itself.
void bind_announcement(engine::Binder &b,Module &s,Object device) {
    const auto events=b.type("Beyond","EventManager"),messages=b.type("Beyond","PredefinedEventKeys"),type=b.type("System","Type");
    const auto input=b.type_object(nested(b,device,"InputType"));
    s.messages=instance(b,messages);
    s.message=b.offset(messages,"ON_INPUT_DEVICE_TYPE_CHANGED");
    constexpr int methodParameter=30,array=29; // Il2CppTypeEnum
    const auto open=events?find(b.api,events,"SendGlobal",Void,{{ValueType},{methodParameter}},true):nullptr;
    if (!open) b.lack("SendGlobal");
    Object (*reflect)(Object,Object){};
    Object (*method)(Object){};
    Object (*create)(Object,uintptr_t){};
    Call<Object(Object,Object)> close;
    b.exported(reflect,"il2cpp_method_get_object");
    b.exported(method,"il2cpp_method_get_from_reflection");
    b.exported(create,"il2cpp_array_new");
    b.call(close,b.type("System.Reflection","RuntimeMethodInfo"),"MakeGenericMethod",Class,{{array}});
    if (!input || !open || !reflect || !method || !create || !close || !s.messages || s.message==SIZE_MAX) return;
    try {
        const auto types=create(type,1);
        const_cast<Object &>(engine::elements<Object>(types)[0])=input;
        const auto closed=close(reflect(open,events),types);
        s.announce.info=closed?method(closed):nullptr;
        s.announce.fn=reinterpret_cast<decltype(s.announce.fn)>(entry(s.announce.info,b.game));
    } catch (...) {}
    if (!s.announce) b.lack("SendGlobal<InputType>");
}
bool discover(engine::Binder &b) {
    auto &s=mod();
    s.note.clear();
    b.optional=&s.note;
    s.game.bind(b);
    const auto device=b.type("Beyond","DeviceInfo"),style=b.type("Beyond.UI","CustomUIStyle"),states=b.type("Beyond.UI","UIStyleByState");
    const auto view=b.type("Beyond.Lua","LuaReference");
    s.inputType=b.statics(device,"<inputType>k__BackingField");
    s.changed=b.statics(device,"onInputTypeChanged");
    b.call(s.invoke,b.type("Beyond","MultiAction"),"Invoke",Void,{});
    b.call(s.setState,b.type("Beyond.UI.UIState","UIStateController"),"SetState",Float,{{String},{Boolean}});
    s.style={b.offset(style,"inputValidType"),b.offset(style,"m_overrideValidState")};
    const auto config=nested(b,states,"StyleConfig"),state=nested(b,states,"StateConfig");
    s.states={b.offset(states,"styleConfigs"),b.offset(config,"inputValidType"),b.offset(config,"stateConfigs"),
              b.offset(state,"stateController"),b.offset(state,"stateName")};
    const auto extra=nested(b,view,"RefExtraInfo"),variant=nested(b,extra,"CustomUIStyleInfo");
    s.view={b.offset(view,"refExtraInfoDict"),b.offset(extra,"customUIStyles"),b.offset(variant,"style")};
    const auto skill=b.type("Beyond.UI","SkillButton");
    s.skill={b.offset(skill,"m_panelType"),b.offset(skill,"m_pressHandler"),b.offset(nested(b,skill,"PressHandlerDrag"),"m_cancelRadiusSqr")};
    Call<void()> valid,update,bind,touch,type,press;
    b.call(valid,style,"get_isValid",Boolean,{});
    b.call(update,states,"UpdateStyle",Void,{});
    b.call(bind,view,"_BindSelfReferences",Void,{{Class}});
    b.call(touch,device,"get_usingTouch",Boolean,{},true);
    b.call(type,device,"get_inputType",ValueType,{},true);
    b.call(press,skill,"OnPressSkillStart",Void,{{Class}});
    Call<void(Object,float)> late;
    b.call(late,b.type("Beyond.Gameplay.View","CameraManager"),"TailLateTick",Void,{{Float}});
    Call<void(Object)> frame;
    {
        const engine::Binder::Part part(b);
        const auto input=b.type("Beyond.Input","InputManager");
        s.inputs=instance(b,input);
        s.changing=b.offset(input,"<inChangingInputDevice>k__BackingField");
        s.actions=b.offset(input,"m_action2BindingDic");
        b.call(s.bound,input,"IsBindingEnabled",Boolean,{{Int32},{Boolean}});
        if (!s.announce) bind_announcement(b,s,device);
        b.call(frame,b.type("Beyond","TailGameLoop"),"LateUpdate",Void,{});
    }
    // Half a layout is worse than none: all of it or nothing.
    if (!b.missing->empty()) return false;
    hook(b,valid,"get_isValid",&phone::valid,s.valid);
    hook(b,update,"UpdateStyle",&phone::update,s.update);
    hook(b,bind,"_BindSelfReferences",&phone::bind,s.bind);
    hook(b,touch,"get_usingTouch",&using_touch,s.touch);
    hook(b,type,"get_inputType",&input_type,s.type);
    hook(b,press,"OnPressSkillStart",&press_skill,s.press);
    if (b.missing->empty() && !world::attach(reinterpret_cast<void *>(late.fn),world::Phone,&tick)) b.lack("TailLateTick hook");
    // Without this the layout waits while the world stands still.
    if (b.missing->empty() && frame && !world::attach_paused(reinterpret_cast<void *>(frame.fn),world::Phone)) {
        const engine::Binder::Part part(b);
        b.lack("LateUpdate hook");
    }
    return b.missing->empty();
}

void ask(Module &s,By by) {
    const bool on=s.shortcut.on();
    s.asked.store(uint32_t(on)|uint32_t(by)<<1,std::memory_order_relaxed);
    // Once connected it stays, for the way back.
    if (on || !s.link.ready()) s.link.request(on);
}
}

void configure(const std::filesystem::path &base,const Scripts &scripts,std::ostream &log) {
    Shortcut next;
    next.configure(scripts,log);
    if (!made.load() && !next.on() && !next.enabled()) return;
    auto &s=mod();
    made.store(&s);
    s.base=base;
    s.shortcut=std::move(next);
    ask(s,By::Settings);
}
void sample(const Frame &input,std::ostream &log) {
    auto *s=made.load();
    if (!s || !s->shortcut.sample(input)) return;
    const bool on=s->shortcut.on(),saved=save_option(s->base,"phone_layout",on?"on":"off");
    log<<"Phone layout "<<(on?"on":"off")<<(saved?"":", not saved: efmr-options.ini cannot be updated")<<'\n';
    ask(*s,By::Key);
    // The game is long past its launch: connect at once.
    if (s->link.state.load()==engine::Link::Pending && !s->link.nextAttempt) s->link.nextAttempt=GetTickCount64();
}
void on_frame() {
    if (auto *s=made.load()) s->link.on_frame(s->game.api,s->game.fields,&discover);
}
bool shortcut_enabled() noexcept {
    const auto *s=made.load();
    return s && s->shortcut.enabled();
}
Status status() {
    const auto *s=made.load();
    if (!s) return {};
    return {s->shortcut.on(),engine::label(s->link.state.load()),layout_name(s->shown.load()),by_name(s->by.load()),
            s->lost.load(),s->link.settled()?std::string_view(s->link.missing):std::string_view()};
}
void report(std::ostream &log) {
    auto *m=made.load();
    if (!m) return;
    auto &s=*m;
    s.notes.write(log);
    const Module::Snapshot now{s.link.state.load(),s.shown.load(),s.by.load(),s.switches.load(),s.lost.load(),s.failures.load()};
    if (now==s.reported) return;
    s.reported=now;
    log<<"Phone layout "<<engine::label(now.state)<<" wanted="<<(s.shortcut.on()?"on":"off")<<" shown="<<layout_name(now.shown)
       <<" by="<<by_name(now.by)<<" switches="<<now.switches<<" keysLost="<<now.lost<<" failures="<<now.failures;
    if (s.link.settled()) {
        if (!s.link.missing.empty()) log<<" missing="<<s.link.missing;
        if (!s.note.empty()) log<<" ("<<s.note<<')';
    }
    log<<std::endl;
}
}
