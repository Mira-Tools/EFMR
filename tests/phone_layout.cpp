#include "fake_engine.h"
#include "game/phone_layout.cpp"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>

using namespace ef;
using namespace ef::phone;
#define CHECK(...) do {if (!(__VA_ARGS__)) {std::cerr<<"line "<<__LINE__<<": "<<#__VA_ARGS__<<"\n";return __LINE__;}} while(0)
namespace {
// Managed objects as the game has them: two words of header, then fields.
struct Array {
    void *header[3]{};
    size_t length{};
    alignas(8) std::byte data[512]{};
    template<class T> explicit Array(std::initializer_list<T> values):length(values.size()) {
        size_t i=0;
        for (const auto &v:values) std::memcpy(data+sizeof(T)*i++,&v,sizeof v);
    }
};
struct Sized { // List, HashSet
    void *header[2]{};
    Array *items;
    int32_t size;
    Sized(Array *items,size_t n):items(items),size(int32_t(n)) {}
};
Sized *list(std::initializer_list<void *> values) {return new Sized(new Array(values),values.size());}
struct Slot {int32_t hash,next,id;};
struct Dictionary {
    void *header[3]{};
    Array *entries{};
    int32_t count{};
};
Dictionary *dictionary(std::initializer_list<Pair> pairs) {
    auto *d=new Dictionary;
    d->entries=new Array(pairs);
    d->count=int32_t(pairs.size());
    return d;
}
struct Style : fake::Object {
    int32_t type{},forced{};
    bool active{};
};
struct State {void *header[2]{};fake::Object *controller{};std::u16string *name{};};
struct Config {void *header[2]{};int32_t mask{};Sized *states{};};
struct ByState {void *header[2]{};Sized *configs{};};
struct Boxed {void *header[2]{};void *value{};};
struct Variant {void *header[2]{};Style *style{};void *component{};};
struct View {void *header[2]{};Boxed *extra{};void *held{};};
struct Manager {void *header[2]{};Dictionary *actions{};bool changing{};};
struct Handler {void *header[2]{};float radius{};};
struct Skill {void *header[2]{};int32_t kind{};Handler *handler{};};

const std::map<std::string,size_t> offsets{{"_items",16},{"_size",24},{"m_data",16},{"_entries",24},{"_count",32},{"_slots",16},{"_lastIndex",24}};
int device=Keyboard;
std::vector<Style *> styles;
std::vector<ByState *> byState;
std::vector<View *> views;
std::map<void *,std::u16string> stateOf;
std::map<int32_t,Style *> keys; // binding to the control that carries it
Manager manager;
int listeners,messages[6]{},announced;
int announcedInput=-1,pressed;
bool throwing;

// The game's own code, which knows the device in use only.
bool own_valid(Object o,const void *) {
    const auto *s=static_cast<Style *>(static_cast<fake::Object *>(o));
    return s->forced?s->forced==Valid:shows(s->type,device);
}
void own_update(Object o,const void *) {
    const auto *s=static_cast<ByState *>(o);
    for (int32_t i=0;i<s->configs->size;++i) {
        const auto *c=engine::elements<Config *>(s->configs->items)[i];
        if (!matches(c->mask,device)) continue;
        for (int32_t k=0;k<c->states->size;++k) {
            const auto *state=engine::elements<State *>(c->states->items)[k];
            if (state->controller && state->controller->native) stateOf[state->controller]=*state->name;
        }
    }
}
void own_bind(Object o,Object,const void *) {
    auto *v=static_cast<View *>(o);
    v->held=nullptr;
    if (!v->extra) return;
    const auto *controls=static_cast<Dictionary *>(v->extra->value);
    const auto *control=static_cast<Boxed *>(engine::elements<Pair>(controls->entries)[0].value);
    const auto *variants=static_cast<Sized *>(control->value);
    for (int32_t i=0;i<variants->size;++i) {
        const auto *variant=engine::elements<Variant *>(variants->items)[i];
        if (own_valid(variant->style,nullptr)) v->held=variant->component;
    }
}
// Every control asks again, as after a change of the device.
void everybody_asks() {
    for (auto *s:styles) s->active=phone::valid(s,nullptr);
    for (auto *s:byState) phone::update(s,nullptr);
}
void game_changes(int next) {
    device=next;
    everybody_asks();
    for (auto *v:views) phone::bind(v,nullptr,nullptr);
}
void connect_fake(Module &s) {
    fake::bind(s.game.api);
    s.game.cachedPtr=fake::cachedPtr;
    s.game.object_class=[](Object o) {return o;};
    s.game.fields.class_get_field_from_name=[](Object,const char *name)->Object {
        const auto at=offsets.find(name);
        return at==offsets.end()?nullptr:const_cast<size_t *>(&at->second);
    };
    s.game.fields.field_get_offset=[](Object f) {return *static_cast<size_t *>(f);};
    s.game.fields.field_static_get_value=[](Object f,void *out) {
        if (f==&device) *static_cast<int *>(out)=device;
        else *static_cast<void **>(out)=f;
    };
    s.inputType=&device;
    s.changed=&listeners;
    s.messages=&messages;
    s.message=5*sizeof(int);
    messages[5]=77;
    s.inputs=&manager;
    s.actions=offsetof(Manager,actions);
    s.changing=offsetof(Manager,changing);
    s.invoke.fn=[](Object o,const void *) {
        if (throwing) throw 1;
        if (o==&listeners) everybody_asks();
    };
    s.announce.fn=[](int32_t key,int32_t input,const void *) {
        if (key==77) ++announced;
        announcedInput=input;
        // The views that are open find their variants again.
        for (auto *v:views) phone::bind(v,nullptr,nullptr);
    };
    s.setState.fn=[](Object controller,Object name,bool,const void *) {
        stateOf[controller]=*static_cast<std::u16string *>(name);
        return 0.f;
    };
    s.bound.fn=[](Object o,int32_t id,bool,const void *) {return o==&manager && keys.at(id)->active;};
    s.valid=&own_valid;
    s.update=&own_update;
    s.bind=&own_bind;
    s.touch=[](const void *) {return device==Touch;};
    s.type=[](const void *) {return int32_t(device);};
    s.press=[](Object,Object,const void *) {++pressed;};
    s.skill={offsetof(Skill,kind),offsetof(Skill,handler),offsetof(Handler,radius)};
    s.style={offsetof(Style,type),offsetof(Style,forced)};
    s.states={offsetof(ByState,configs),offsetof(Config,mask),offsetof(Config,states),offsetof(State,controller),offsetof(State,name)};
    s.view={offsetof(View,extra),offsetof(Boxed,value),offsetof(Variant,style)};
    s.link.mainThread=GetCurrentThreadId();
    s.link.state=engine::Link::Ready;
}
Style *style(int32_t type,int32_t forced=None) {
    auto *s=new Style;
    s->type=type;
    s->forced=forced;
    styles.push_back(s);
    return s;
}
ByState *by_state(fake::Object *controller,std::initializer_list<std::pair<int,const char16_t *>> options) {
    std::vector<void *> configs;
    for (const auto &[mask,name]:options)
        configs.push_back(new Config{{},mask,list({new State{{},nullptr,new std::u16string(name)},new State{{},controller,new std::u16string(name)}})});
    auto *s=new ByState{{},configs.size()==2?list({configs[0],configs[1]}):list({configs[0]})};
    byState.push_back(s);
    return s;
}
std::string shown_line(std::string_view text) {return std::string(text.substr(text.rfind("Phone layout")));}

int rules() {
    // Against the game's own tests: a type for some inputs, and a mask.
    const bool table[7][3]={{1,1,1},{1,0,0},{0,1,0},{0,0,1},{1,1,0},{1,0,1},{0,1,1}};
    for (int type=0;type<7;++type) for (int input=0;input<3;++input) CHECK(shows(type,input)==table[type][input]);
    for (int input=0;input<3;++input) CHECK(matches(14,input) && matches(2<<input,input) && !matches(14&~(2<<input),input));
    CHECK(layout(true,Keyboard)==Touch && layout(true,Controller)==Controller && layout(true,Touch)==Touch && layout(false,Keyboard)==Keyboard);

    Board b;
    // Off, and nothing was ever asked for.
    CHECK(!b.step(false,By::Settings,Keyboard,false) && b.shown()==Keyboard && b.by==By::Nobody);
    // On and off, once each.
    CHECK(b.step(true,By::Key,Keyboard,false) && b.shown()==Touch && b.by==By::Key && !b.step(true,By::Key,Keyboard,false));
    CHECK(b.step(false,By::Settings,Keyboard,false) && b.shown()==Keyboard && b.by==By::Settings);
    // The game changes the device and lays out itself. The choice stays and
    // is back with the keyboard, once the game is through with its change.
    CHECK(b.step(true,By::Key,Keyboard,false) && !b.step(true,By::Key,Controller,false) && b.shown()==Controller && b.by==By::Game);
    CHECK(!b.step(true,By::Key,Controller,false) && !b.step(true,By::Key,Keyboard,true) && b.shown()==Touch && b.by==By::Game);
    CHECK(b.step(true,By::Key,Keyboard,false) && !b.step(true,By::Key,Keyboard,false));
    // Not if the controller is back before that.
    b.step(true,By::Key,Controller,false);
    CHECK(!b.step(true,By::Key,Keyboard,true) && !b.step(true,By::Key,Controller,false) && !b.step(true,By::Key,Controller,false));
    // Switched with a controller in hand, which has nothing to lay out.
    CHECK(!b.step(false,By::Key,Controller,false) && !b.on && b.shown()==Controller && !b.step(false,By::Key,Keyboard,false));
    b.step(false,By::Key,Controller,false);
    CHECK(!b.step(true,By::Key,Controller,false) && b.on && b.step(true,By::Key,Keyboard,false) && b.shown()==Touch);
    // A change of device under way holds the switch back, not for ever.
    b={};
    CHECK(!b.step(true,By::Key,Keyboard,true) && !b.on && b.step(true,By::Key,Keyboard,false));
    for (unsigned i=0;i<Board::patience;++i) CHECK(!b.step(false,By::Key,Keyboard,true));
    CHECK(b.step(false,By::Key,Keyboard,true) && !b.on);
    // A press that is taken back in the meantime starts the wait anew.
    b.step(true,By::Key,Keyboard,true);
    CHECK(b.waited==1 && !b.step(false,By::Key,Keyboard,true) && !b.waited);

    // A key holds a skill button whatever the pointer does. The next pointer
    // finds the radius as it was.
    for (const float radius:{0.f,1.f,6400.f,1234567.f}) {
        CHECK(press_radius(radius,false)==radius && press_radius(press_radius(radius,true),true)==press_radius(radius,true));
        CHECK(press_radius(press_radius(radius,true),false)==radius && (!radius || press_radius(radius,true)>8192.f*8192*2));
    }

    CHECK(lost_keys({"a","b","d"},{"b","c"})==(std::vector<std::string>{"a","d"}) && lost_keys({},{"a"}).empty());
    return 0;
}

int engine_side() {
    auto &s=mod();
    connect_fake(s);
    made.store(&s);
    std::ostringstream log;
    auto want=[&](bool on,By by) {
        s.asked.store(uint32_t(on)|uint32_t(by)<<1);
        tick(nullptr,0);
    };
    auto *pc=style(1),*phoneOnly=style(2),*pad=style(3),*always=style(0),*kept=style(2,NotValid),*pcAndPad=style(5);
    fake::Object box,plain,gone;
    gone.native=nullptr;
    by_state(&box,{{2|8,u"desk"},{4,u"thumbs"}});
    by_state(&plain,{{2,u"only"}});
    by_state(&gone,{{4,u"never"}});
    Style *variants[]={style(1),style(2)};
    int components[2];
    auto *control=new Boxed{{},list({new Variant{{},variants[0],&components[0]},new Variant{{},variants[1],&components[1]}})};
    views={new View{{},new Boxed{{},dictionary({{1,-1,new std::u16string(u"attack"),control}})},nullptr},new View{}};
    // Three actions: one on a control of both layouts, one for the keyboard only.
    keys={{1,pc},{2,phoneOnly},{3,pc},{4,always}};
    manager.actions=dictionary({{5,-1,new std::u16string(u"both"),new Sized(new Array{Slot{1,0,1},Slot{2,0,2}},2)},
                                {6,-1,new std::u16string(u"desk_only"),new Sized(new Array{Slot{1,0,3}},1)},
                                {-1,-1,new std::u16string(u"free"),nullptr},
                                {7,-1,new std::u16string(u"always"),new Sized(new Array{Slot{-1,0,9},Slot{1,0,4}},2)}});
    auto desk=[&] {
        return pc->active && !phoneOnly->active && !pad->active && always->active && !kept->active && pcAndPad->active &&
            stateOf[&box]==u"desk" && stateOf[&plain]==u"only" && views[0]->held==&components[0];
    };
    auto thumbs=[&] {
        return !pc->active && phoneOnly->active && !pad->active && always->active && !kept->active && !pcAndPad->active &&
            stateOf[&box]==u"thumbs" && stateOf[&plain]==u"only" && views[0]->held==&components[1];
    };
    auto untouched=[&] {return !variants[0]->forced && !variants[1]->forced && kept->forced==NotValid && device!=Touch && !stateOf.contains(&gone);};
    everybody_asks();
    for (auto *v:views) phone::bind(v,nullptr,nullptr);
    CHECK(desk() && untouched());

    // Not asked for: the tick does nothing at all.
    want(false,By::Settings);
    CHECK(!announced && s.shown.load()==Unknown);
    want(true,By::Key);
    CHECK(thumbs() && untouched() && announced==1 && announcedInput==Touch && s.switches.load()==1);
    // The scripts of the interface ask through a delegate, which passes the
    // method along. The engine does not, and sees the real device.
    const int method=0;
    CHECK(using_touch(&method) && input_type(&method)==Touch && !using_touch(nullptr) && input_type(nullptr)==Keyboard);
    // A key on a skill button of the touch layout, then a pointer.
    Handler drag{{},100},hold{{},100};
    Skill touch{{},Touch,&drag},other{{},Keyboard,&hold};
    phone::press_skill(&touch,nullptr,nullptr);
    phone::press_skill(&other,nullptr,nullptr);
    CHECK(pressed==2 && drag.radius>1e9f && hold.radius==100);
    phone::press_skill(&touch,&box,nullptr);
    CHECK(drag.radius==100);
    phone::press_skill(&touch,nullptr,nullptr);
    for (int i=0;i<100;++i) want(true,By::Key);
    CHECK(announced==1 && s.lost.load()==1);
    report(log);
    CHECK(log.str().find("no control on screen takes these keys any more: desk_only\n")!=std::string::npos);
    CHECK(shown_line(log.str())=="Phone layout active wanted=off shown=touch by=key switches=1 keysLost=1 failures=0\n");
    // A view that opens now, as after a change of scene, starts out right.
    View later{{},views[0]->extra,nullptr};
    auto *fresh=style(2);
    fresh->active=phone::valid(fresh,nullptr);
    phone::bind(&later,nullptr,nullptr);
    CHECK(fresh->active && later.held==&components[1] && untouched());

    // A controller takes over and gives back. The game asks by itself.
    game_changes(Controller);
    want(true,By::Key);
    CHECK(!using_touch(&method) && input_type(&method)==Controller);
    CHECK(pad->active && !phoneOnly->active && pcAndPad->active && stateOf[&box]==u"desk" && announced==1);
    CHECK(s.shown.load()==Controller && s.by.load()==By::Game);
    game_changes(Keyboard);
    for (int i=0;i<10;++i) want(true,By::Key);
    CHECK(thumbs() && announced==2 && announcedInput==Touch && s.shown.load()==Touch && s.by.load()==By::Game);

    // Back, complete.
    want(false,By::Key);
    CHECK(desk() && untouched() && announced==3 && announcedInput==Keyboard && s.shown.load()==Keyboard && !s.lost.load());
    CHECK(!using_touch(&method) && input_type(&method)==Keyboard);
    phone::press_skill(&touch,nullptr,nullptr);
    CHECK(drag.radius==100);
    // Off, a change of device is the game's alone.
    game_changes(Controller);
    want(false,By::Key);
    CHECK(s.shown.load()==Controller && s.by.load()==By::Game && announced==3);
    game_changes(Keyboard);
    want(false,By::Key);
    CHECK(desk() && s.shown.load()==Keyboard && announced==3);
    for (int i=0;i<10;++i) want(i&1,By::Key);
    CHECK(thumbs() && untouched());
    want(false,By::Settings);
    CHECK(desk() && untouched() && s.by.load()==By::Settings);

    // Another thread gets the game's own answer.
    want(true,By::Key);
    s.link.mainThread=0;
    CHECK(phone::valid(pc,nullptr) && !phone::valid(phoneOnly,nullptr));
    s.link.mainThread=GetCurrentThreadId();
    // While the game changes the device the switch waits.
    manager.changing=true;
    want(false,By::Key);
    CHECK(thumbs());
    manager.changing=false;
    want(false,By::Key);
    CHECK(desk());
    // An error of the game leaves the switch usable.
    throwing=true;
    want(true,By::Key);
    CHECK(s.failures.load()==1);
    throwing=false;
    want(false,By::Key);
    CHECK(desk() && untouched());
    // Without the optional parts the styles still follow.
    s.announce.fn=nullptr;
    s.bound.fn=nullptr;
    s.changing=s.actions=SIZE_MAX;
    want(true,By::Key);
    CHECK(!pc->active && phoneOnly->active && s.failures.load()==1);
    for (int i=0;i<100;++i) want(true,By::Key);
    CHECK(!s.lost.load());
    want(false,By::Key);
    CHECK(pc->active && !phoneOnly->active);

    // What the game lacks reaches the log and the status.
    s.link.state=engine::Link::Unavailable;
    s.link.missing="UIStyleByState";
    s.note="SendGlobal<InputType>";
    log.str({});
    report(log);
    CHECK(shown_line(log.str()).ends_with(" missing=UIStyleByState (SendGlobal<InputType>)\n"));
    const auto now=status();
    CHECK(now.missing=="UIStyleByState" && std::string_view(now.state)=="unavailable" && std::string_view(now.shown)=="keyboard");
    made.store(nullptr);
    CHECK(status().missing.empty() && std::string_view(status().shown)=="unknown");
    return 0;
}
}

int main() {
    if (const int failed=rules()) return failed;
    return engine_side();
}
