#pragma once
#include "login_settings.h"
#include "login_stage.h"
#include "stand_ins.h"
#include <functional>
#include <string>
#include <vector>

// Another character in the place of the administrator on the title screen: a
// copy of the game's own model with one of its own motions. The title screen
// belongs to the game, which may load slowly or take the scene away at any
// moment, so everything here can be called off in every phase. Main thread
// only.
namespace ef::login {
using engine::Live;
using il2cpp::Object;
using il2cpp::Weak;

// UnityEngine.Playables.PlayableGraph, PlayableHandle and
// PlayableOutputHandle are the same 16 bytes. The playable and the output for
// animations hold nothing but their handle.
struct Graph {void *handle{};uint32_t version{};};
struct Playable {void *handle{};uint32_t version{};};
struct Output {void *handle{};uint32_t version{};};
static_assert(sizeof(Graph)==16 && sizeof(Playable)==16 && sizeof(Output)==16);

// The motions of one character, from the animator controllers the game has
// for it.
class Repertoire {
public:
    enum State : uint8_t {Empty,Loading,Ready,Failed};
    // The controller for the world, then the one of the model for menus.
    enum Source : uint8_t {World,Menu,SourceCount};
    struct Calls {
        engine::Call<bool(Object,int32_t,Object,Object *)> entity;
        engine::Call<Object(Object,Object)> component;
        engine::Call<Object(Object,asset::PathHash)> config;
        engine::Call<asset::PathHash(Object)> controllerPath;
        engine::Call<Object(Object)> controllerOf,clips,name;
        engine::Call<float(Object)> length;
        engine::Call<bool(Object)> loops,human;
        Object data{},animations{};           // static fields with the managers
        Object componentType{},controllerType{};
        size_t configPath=SIZE_MAX;
    } calls;
    State state{};
    Source source{};
    const char *why="";
    std::vector<Clip> clips;
    uint64_t patience=120000,loads{},released{};

    void bind(engine::Binder &b);
    void call(const Live &live,const stand_ins::Calls &files,const std::string &character,Source from,uint64_t now);
    // Once per frame. Lets go of a file some frames after the last use.
    void step(const Live &live,const stand_ins::Calls &files,uint64_t now);
    void release(const Live &live);
    bool empty() const {return state!=Loading && state!=Ready && leaving.empty();}
    Object controller(const Live &live) const;
    Object clip(const Live &live,size_t i) const;
private:
    struct Leaving {asset::Handle file{};int frames{};};
    std::vector<Leaving> leaving;
    asset::Handle file{};
    bool open{};
    uint64_t since{};
    Weak held{},array{};
    void fail(const Live &live,const char *reason);
    void read(const Live &live,const stand_ins::Calls &files);
};

class Understudy {
public:
    enum Phase : uint8_t {Away,Waiting,Loading,Trying,Shown,Kept};
    struct Calls {
        engine::Call<int32_t()> state;        // of the whole game
        engine::Call<Object(Object,int32_t)> findAll,child;
        engine::Call<int32_t(Object)> children,culling;
        engine::Call<Object(Object)> transform,name;
        engine::Call<bool(Object)> inScene,rendererOn;
        engine::Call<void(Object,bool)> showRenderer,events;
        engine::Call<void(Object,Object,bool)> setParent;
        engine::Call<Vec3(Object)> position;
        engine::Call<Quat(Object)> rotation,turn;
        engine::Call<void(Object,float)> update;
        engine::Call<Graph(Object)> graph;
        engine::Call<void(Graph *,int32_t)> clock;
        engine::Call<void(Graph *,float)> evaluate;
        engine::Call<void(Graph *)> play,destroy;
        engine::Call<bool(Graph *)> valid;
        engine::Call<Playable(Graph,Object)> playable;
        engine::Call<Output(Graph,Object,Object)> output;
        engine::Call<void(Output *,Playable,int32_t)> feed;
        engine::Call<double(Playable *)> time;
        engine::Call<void(Playable *,double)> setTime;
        // The game's table of characters: a flat map behind a class.
        engine::Call<int32_t(const void *)> count;
        engine::Call<Object(const void *,int32_t)> key;
        Object table{};                       // static field
        size_t tableReady=SIZE_MAX;
        Object rootType{},transformType{};
    } calls;
    stand_ins::Troupe troupe;
    Repertoire repertoire;
    // For a tool and the log.
    struct Facts {
        Phase phase{};
        std::string character,motion;         // on the screen now
        bool automatic{};                     // the motion was not named
        std::string problem;                  // why the administrator stays
        uint64_t choices{};                   // counts the changes of Choice
        bool operator==(const Facts &) const=default;
    } facts;
    struct Choice {
        std::vector<std::string> characters;  // whose model this computer has
        std::string motionsOf;
        std::vector<std::string> motions;
    } choice;
    struct Counts {
        uint64_t shown{},hidden{},restored{},failures{};
        bool operator==(const Counts &) const=default;
    } counts;
    std::function<void(std::string)> note=[](std::string) {};

    void bind(engine::Binder &b);
    // Once per frame. `revision` changes whenever the settings were read.
    // `asked` tells that a tool wants to know the motions to choose from.
    void tick(const Live &live,const Settings &settings,uint64_t revision,double now,bool asked=false);
    // The administrator returns and every copy goes, at once.
    void clear(const Live &live);
    // Nothing is held, so without a wish tick has no work.
    bool idle() const {return !root && troupe.empty() && repertoire.empty();}
private:
    enum Attempt : uint8_t {Named,Idle,Default,AttemptCount};
    struct Actor {
        Weak object{},animator{};
        int32_t culling=-1;
        std::vector<Weak> hidden;             // renderers that were on
        Weak pelvis{};
        std::array<Weak,2> thigh{},foot{},toe{};
    } actor;
    struct Copy {
        Weak animator{};
        std::vector<Weak> renderers;          // on once the motion is there
        std::array<Weak,2> upperArm{},hand{},thigh{};
    } copy;
    Settings wish;
    uint64_t seen{},nextLook{},nextList{},entered{},sought{};
    double last{},since{};
    Weak root{};
    std::string chosen;
    Follower follower;
    Graph graph{};
    Playable playing{};
    bool running{};                           // the graph exists
    int clip=-1,frames{};
    uint8_t attempt{};
    Limbs built;
    bool acting{};                            // an attempt is on
    bool listed{},asking{},looking{};

    Object of(const Live &live,Weak handle) const;
    void drop(const Live &live,Weak &handle) const;
    bool ready(const Live &live,int32_t state) const;
    void list(const Live &live);
    void find(const Live &live);
    bool meet(const Live &live);
    void begin(const Live &live,uint64_t now);
    void load(const Live &live,double now);
    void rehearse(const Live &live,double now);
    bool next(const Live &live,double now);
    void start(const Live &live,int index);
    void stop(const Live &live);
    void judge(const Live &live,double now);
    void reveal(const Live &live);
    void hold(const Live &live,bool all);
    void follow(const Live &live,float seconds);
    void keep(const Live &live,std::string reason);
    void look_up(const Live &live,uint64_t now);
    void tell_motions();
    Limbs limbs(const Live &live) const;
};
std::string_view phase_name(Understudy::Phase phase);
}
