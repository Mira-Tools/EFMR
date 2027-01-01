#pragma once
#include "asset.h"
#include "engine_link.h"
#include "motion/vmd.h"
#include <span>
#include <string>
#include <vector>

// Characters that are not in the squad and come only for a dance: copies of
// the game's own models. They have no entity, so nothing of the game knows
// them, and nothing about them leaves this computer. Main thread only.
namespace ef::stand_ins {
using il2cpp::Object;
using il2cpp::Weak;
// How a character of the squad is drawn.
struct Look {int32_t layer=-1;uint32_t mask{};};

// The game's file of a prefab such as chr_0003_example_postmodel.
std::string path_of(std::string_view prefab);

struct Calls {
    engine::Call<bool(Object,uint8_t)> exists;
    engine::Call<asset::PathHash(Object)> hash;
    engine::Call<asset::Handle(asset::PathHash,Object,uint8_t)> load;
    engine::Call<Object(asset::Handle *)> get;
    engine::Call<bool(asset::Handle *)> done,failed;
    engine::Call<void(asset::Handle *)> dispose;
    engine::Call<Object(Object,motion::Vec3,motion::Quat)> copy;
    engine::Call<void(Object)> destroy;
    engine::Call<void(Object,bool)> setActive;
    engine::Call<Object(Object,Object,bool)> componentsIn;
    engine::Call<Object(Object)> transform,gameObject;
    engine::Call<void(Object,motion::Vec3,motion::Quat)> setPose;
    engine::Call<void(Object,bool)> enableCollider,enable,setKinematic,setRootMotion;
    engine::Call<void(Object,Object)> setController;
    engine::Call<void(Object,int32_t)> setCulling,setLayer,forceLod;
    engine::Call<int32_t(Object)> layer;
    engine::Call<uint32_t(Object)> mask;
    engine::Call<void(Object,uint32_t)> setMask;
    Object prefabType{},colliderType{},bodyType{},animatorType{},rendererType{},groupType{};
    std::vector<Object> solverTypes;
};

class Troupe {
public:
    enum Phase : uint8_t {Loading,Loaded,Standing,Failed};
    struct Actor {
        std::string prefab;
        Phase phase{};
        const char *why=""; // for a failure
        Object object{};    // the copy, hidden until it is shown
    private:
        friend class Troupe;
        asset::Handle file{};
        bool open{};
        Weak keep{};
        uint64_t since{};
    };
    Calls calls;
    uint64_t patience=30000; // milliseconds for a file to load
    struct Counts {uint64_t loads{},copies{},destroyed{},released{},failures{};} counts;

    // What is missing switches stand-ins off and is named by `lacks`.
    void bind(engine::Binder &b);
    const std::string &lacks() const {return missing;}
    Look look(Object renderer) const;
    // Brings in these prefabs, after those of the last call are gone.
    void call(const engine::Live &live,std::span<const std::string> prefabs,const Look &look,uint64_t now);
    // Once per frame. Makes one copy at most, and lets go of a model's file a
    // few frames after the last use of it.
    void step(const engine::Live &live,uint64_t now);
    // Everyone stands or cannot come.
    bool settled() const;
    // Nothing is held, so step has no work.
    bool empty() const {return cast.empty() && leaving.empty();}
    std::span<const Actor> actors() const {return cast;}
    void show(const engine::Live &live,size_t i);
    void place(const engine::Live &live,size_t i,const motion::Transform &pose);
    // Destroys every copy at once. Safe in every phase and after the game
    // destroyed them itself with their scene.
    void dismiss(const engine::Live &live);
private:
    std::vector<Actor> cast;
    struct Leaving {asset::Handle file{};int frames{};};
    std::vector<Leaving> leaving;
    Look style;
    std::string missing;
    void fail(Actor &a,const char *why);
    bool prepare(const engine::Live &live,Object object);
    void close(asset::Handle &file);
};
}
