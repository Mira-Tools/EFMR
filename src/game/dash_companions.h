#pragma once
#include "asset.h"
#include "dash_state.h"
#include "engine_link.h"
#include "motion/loop.h"
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

// What comes with a special dash and would be gone with it: the effects, the
// props on the bones and the parts of the model that it shows. The game's
// own performance is only read, and ends when the game ends it. Everything
// that goes on afterwards is a copy or an effect of this module, and the
// parts stay as they are through the game's own stack of requests. Main
// thread only. Managed exceptions reach the caller.
namespace ef::dash {
using il2cpp::Object;
using il2cpp::Weak;
using motion::Transform;

class Companions {
public:
    // Beyond.ObjectPtr<EffectInstance>.
    struct Reference {Object object{};uint32_t uid{},unused{};};
    struct Calls {
        engine::Call<Object(Object)> description; // of a performance
        engine::Call<bool(Object)> visible;       // a prop of it
        engine::Call<asset::Handle(asset::PathHash,Object,uint8_t)> load;
        engine::Call<bool(asset::Handle *)> done,failed;
        engine::Call<void(asset::Handle *)> dispose;
        engine::Call<Object(Object,Object,bool)> copy; // below a transform
        engine::Call<void(Object)> destroy;
        engine::Call<void(Object,bool)> setActive,enable,enableCollider,setKinematic;
        engine::Call<Object(Object,Object,bool)> componentsIn;
        engine::Call<Object(Object)> transform,gameObject,parent,name;
        engine::Call<int32_t(Object)> childCount;
        engine::Call<Object(Object,int32_t)> child;
        engine::Call<void(Object,motion::Vec3 *,motion::Quat *)> getLocal;
        engine::Call<void(Object,motion::Vec3,motion::Quat)> setLocal;
        engine::Call<Reference(Object,Object,Object,bool,motion::Vec3,Object,Object)> effect;
        engine::Call<uint32_t(Object)> uid;
        engine::Call<bool(Object)> pooled,valid,recycled;
        engine::Call<int32_t(Object)> loading; // 0 loading, 1 loaded, 2 failed
        engine::Call<void(Object,bool,bool)> finish;
        engine::Call<bool(Object,bool)> emits; // a particle system that still shows something
        engine::Call<int32_t(Object,int32_t,bool,int32_t)> setPart;
        engine::Call<void(Object,int32_t)> releasePart;
        Object effects{}; // the static field with the manager
        Object prefabType{},animatorType{},colliderType{},bodyType{},particleType{};
        // Classes of the steps of a performance.
        Object effectStep{},propStep{},motionStep{},partStep{};
        std::vector<Object> harmless;
        const char *(*className)(Object){};
    } calls;
    struct Offsets {
        size_t steps[4]{SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX},props=SIZE_MAX,effects=SIZE_MAX;     // in the performance
        size_t cast=SIZE_MAX,file=SIZE_MAX;                                                       // in its description
        size_t devOnly=SIZE_MAX,event=SIZE_MAX,delay=SIZE_MAX,actor=SIZE_MAX;                     // in every step
        size_t effectShown=SIZE_MAX,material=SIZE_MAX,holder=SIZE_MAX,propShown=SIZE_MAX,part=SIZE_MAX,partShown=SIZE_MAX,allParts=SIZE_MAX;
        size_t object=SIZE_MAX;                                                                   // in a prop
        size_t name=SIZE_MAX,body=SIZE_MAX,target=SIZE_MAX,offset=SIZE_MAX,turns=SIZE_MAX,scale=SIZE_MAX,left=SIZE_MAX,loops=SIZE_MAX; // in an effect
    } at;

    void bind(engine::Binder &b);
    const std::string &lacks() const {return missing;}

    // What the game says about a performance of this length.
    Content read(const engine::Live &live,Object performance,float length);
    // Begins with a new dash. `seats` are transforms that stay with the
    // character: its bones, and what the model itself hangs on.
    void begin(const engine::Live &live,std::vector<Object> seats);
    // Once per frame of the dash. Props that appear join the take, and give
    // it their pose when it has opened a frame.
    void watch(const engine::Live &live,Object performance,motion::Take &take,bool opened);
    // From when on everything that shows now was there.
    float since(const motion::Take &take) const;
    // Prepares all that shows now to go on. Refuses when a part of it
    // cannot, and changes nothing then. A lasting reason would be the same
    // after the next dash.
    struct Refusal {std::string why;bool lasting{};};
    std::optional<Refusal> take(const engine::Live &live,Object performance,const motion::Take &take,Object ability,Object model);
    // Once per frame while the motion goes on. `time` is where it stands in
    // the take, `now` the seconds of the game. `performance` is null once
    // the game ended it.
    void step(const engine::Live &live,Object performance,const motion::Take &take,float time,double now);
    // Ends everything at once, in any phase. Without `there` the character
    // is gone and nothing is asked of it.
    void drop(const engine::Live &live,bool there=true);
    // Once per frame. Lets go of files a few frames after the last use.
    void idle();
    bool held() const {return holding;}
    // Nothing is left to do, in this frame or a later one.
    bool empty() const {return !holding && props.empty() && leaving.empty();}
    struct Counts {uint64_t copies{},destroyed{},effects{},ended{},files{},closed{};} counts;
private:
    struct Prop {
        int index{};
        Object owner{},top{};             // the game's record, and its topmost object below a seat
        std::vector<Object> nodes;
        size_t track{};
        bool lost{};
        asset::Handle file{};
        bool open{};
        Object copy{};
        Weak keep{};
        std::vector<Object> copied;
        bool shown{};
    };
    struct Effect {
        int index{};
        Reference now{},before{}; // the one before ends by itself
        bool own{};
        std::string name;
        Object target{},scale{};
        motion::Vec3 offset{};
        bool turns{};
        double made{};
    };
    struct Anchor {Object object{};Weak keep{};};
    struct Timed {int index{};float delay{};bool material{};}; // a step that makes an effect
    struct Leaving {asset::Handle file{};int frames{};};
    Content content;
    std::vector<Timed> effectSteps;
    std::vector<Object> places;
    std::vector<Prop> props;
    std::vector<Effect> effects;
    std::vector<Anchor> anchors;
    struct Part {int number{};bool on{};int32_t request{};};
    std::vector<Part> parts;
    std::vector<Leaving> leaving;
    std::vector<Transform> pose;
    // Managed objects that only this module still refers to would be
    // collected, also while Unity has its own side of them.
    std::vector<Weak> kept;
    Object ability{},model{};
    bool holding{},settledParts{};
    std::string missing;

    // The seat above a transform and the topmost object below it, or null.
    struct Seat {Object seat{},top{};};
    Seat seat_of(Object transform) const;
    std::vector<Object> nodes_of(const engine::Live &live,Object top) const;
    Object copy_below(const engine::Live &live,Object top,Object seat,Weak &keep);
    bool current(const Reference &r) const;
    bool showing(const engine::Live &live,Object effect) const;
    Object keep(const engine::Live &live,Object o);
    void close(Prop &p);
};
}
