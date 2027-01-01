#include "understudy.h"
#include "live_scene.h"
#include "motion/cast.h"
#include <algorithm>
#include <cmath>
#include <utility>

namespace ef::login {
using namespace il2cpp;
namespace {
constexpr const char *menuFolder="assets/beyond/dynamicassets/gameplay/prefabs/uimodels/";
constexpr std::string_view worldSuffix="_postmodel",actorPrefix="sk_actor_";
constexpr uint8_t mainCategory=0;
constexpr int32_t characterKind=8; // Beyond.Gameplay.Core.ObjectType.Character
// Beyond.GameState. The title screen stays while the main resources load, so
// this waits for the tables that come with them.
constexpr int32_t loginState=10,preloadState=20,mainState=40;
constexpr int32_t unscaledTime=2;  // DirectorUpdateMode
constexpr int32_t alwaysAnimate=0; // AnimatorCullingMode
constexpr uint64_t lookInterval=250,actorPatience=10000;
// On the way back from the game the tables are still there from before, but
// the files behind them are opened anew. Nobody is missing before that.
constexpr uint64_t filePatience=20000;
// Renderers and playables of the last picture may still use a file.
constexpr int lingerFrames=5;
// Cloth settles before the model shows. A motion that has not reached the
// bones after the second limit never will.
constexpr int settleFrames=8;
constexpr double motionPatience=1;
constexpr int32_t maxCharacters=512,maxClips=4096;

std::string lower(std::string_view s) {
    std::string out(s);
    for (auto &c:out) if (c>='A' && c<='Z') c=char(c+32);
    return out;
}
// Characters are named with or without the ending of their model.
std::string plain(std::string_view character) {
    auto out=lower(character);
    if (out.ends_with(worldSuffix)) out.resize(out.size()-worldSuffix.size());
    return out;
}
template<class F> void each(Object array,F visit) {
    for (size_t i=0;i<engine::length(array);++i) if (const auto o=engine::elements<Object>(array)[i]) visit(o);
}
}

std::string_view phase_name(Understudy::Phase phase) {
    constexpr std::string_view names[]={"away","waiting","loading","loading","shown","kept"};
    return names[size_t(phase)];
}

void Repertoire::bind(engine::Binder &b) {
    auto &c=calls;
    const auto instance=b.type("Beyond.Gameplay","GameInstance"),managers=b.type("Beyond.Gameplay","DataManager");
    const auto assets=b.type("Beyond.Gameplay.View","AnimationAssetManager"),entity=b.type("Beyond.Gameplay","EntityTemplateData");
    const auto animated=b.type("Beyond.Gameplay.View","ComplexAnimatorComponentData");
    const auto config=b.type("Beyond.Gameplay.View.Animation","AnimationConfigJson");
    const auto controller=b.type("UnityEngine","RuntimeAnimatorController"),clip=b.type("UnityEngine","AnimationClip");
    b.call(c.entity,managers,"_TryGetEntityTemplateById",Boolean,{{ValueType},{String},{Class}});
    b.call(c.component,entity,"FindComponentData",Class,{{Class}});
    b.call(c.config,assets,"LoadAnimationConfigJson",Class,{{ValueType}});
    b.call(c.controllerPath,config,"GetControllerPathHash",ValueType,{});
    b.call(c.controllerOf,b.type("UnityEngine","Animator"),"get_runtimeAnimatorController",Class,{});
    b.call(c.clips,controller,"get_animationClips",29,{});
    b.call(c.name,b.type("UnityEngine","Object"),"get_name",String,{});
    b.call(c.length,clip,"get_length",Float,{});
    b.call(c.loops,b.type("UnityEngine","Motion"),"get_isLooping",Boolean,{});
    b.call(c.human,clip,"get_humanMotion",Boolean,{});
    c.data=b.statics(instance,"dataManager");
    c.animations=b.statics(instance,"animationAssetManager");
    c.componentType=b.type_object(animated);
    c.controllerType=b.type_object(controller);
    c.configPath=b.offset(animated,"_animCfgPath");
}
Object Repertoire::controller(const Live &live) const {return held?live.api.gchandle_get_target(held):nullptr;}
Object Repertoire::clip(const Live &live,size_t i) const {
    const auto all=array?live.api.gchandle_get_target(array):nullptr;
    return i<engine::length(all)?engine::elements<Object>(all)[i]:nullptr;
}
void Repertoire::release(const Live &live) {
    for (auto *h:{&held,&array}) {
        if (*h) live.api.gchandle_free(*h);
        *h=0;
    }
    if (open) leaving.push_back({file,lingerFrames});
    open=false;
    file={};
    clips.clear();
    state=Empty;
}
void Repertoire::fail(const Live &live,const char *reason) {
    release(live);
    state=Failed;
    why=reason;
}
// The way of the game: the character's entity names a configuration, and that
// names the controller. Both are read at once, only the controller is large.
void Repertoire::call(const Live &live,const stand_ins::Calls &files,const std::string &character,Source from,uint64_t now) {
    release(live);
    source=from;
    since=now;
    why="";
    try {
        asset::PathHash path{};
        if (from==World) {
            const auto data=live.read_static(calls.data),manager=live.read_static(calls.animations);
            Object entity{};
            if (!data || !manager || !calls.entity(data,characterKind,live.api.string_new(character.c_str()),&entity) || !entity)
                return fail(live,"the game has no entity for it");
            const auto component=calls.component(entity,calls.componentType);
            const auto config=component?engine::field(component,calls.configPath):nullptr;
            const auto loaded=config && live.api.string_length(config)>0?calls.config(manager,files.hash(config)):nullptr;
            if (!loaded) return fail(live,"no animation configuration");
            path=calls.controllerPath(loaded);
            if (!path.hash) return fail(live,"no animator controller");
        } else {
            const auto name=live.api.string_new((menuFolder+character+"_uimodel.prefab").c_str());
            if (!name || !files.exists(name,mainCategory)) return fail(live,"no model for menus");
            path=files.hash(name);
        }
        file=files.load(path,from==World?calls.controllerType:files.prefabType,mainCategory);
        open=true;
        ++loads;
        state=Loading;
    } catch (...) {fail(live,"its motions cannot be read");}
}
void Repertoire::read(const Live &live,const stand_ins::Calls &files) {
    const auto loaded=files.get(&file);
    Object from{};
    if (live.alive(loaded) && source==World) from=loaded;
    // The prefab is only read.
    else if (live.alive(loaded)) each(files.componentsIn(loaded,files.animatorType,true),[&](Object animator) {
        if (!from && live.alive(animator)) from=calls.controllerOf(animator);
    });
    const auto all=live.alive(from)?calls.clips(from):nullptr;
    if (!engine::length(all)) return fail(live,"no motions in its controller");
    held=live.keep(from,false);
    array=live.keep(all,false);
    for (size_t i=0;i<std::min<size_t>(engine::length(all),maxClips);++i) {
        // The index is the one in the array, so an empty place keeps its own.
        Clip c;
        if (const auto clip=engine::elements<Object>(all)[i];live.alive(clip))
            c={live.text(calls.name(clip)),calls.length(clip),calls.loops(clip),calls.human(clip)};
        clips.push_back(std::move(c));
    }
    state=Ready;
}
void Repertoire::step(const Live &live,const stand_ins::Calls &files,uint64_t now) {
    std::erase_if(leaving,[&](Leaving &l) {
        if (--l.frames>0) return false;
        ++released;
        try {files.dispose(&l.file);} catch (...) {}
        return true;
    });
    if (state!=Loading) return;
    try {
        if (files.failed(&file)) fail(live,"its motions could not be loaded");
        else if (files.done(&file)) read(live,files);
        else if (now-since>patience) fail(live,"its motions took too long to load");
    } catch (...) {fail(live,"its motions could not be loaded");}
}

void Understudy::bind(engine::Binder &b) {
    auto &c=calls;
    troupe.bind(b);
    if (!troupe.lacks().empty()) b.lack(troupe.lacks());
    // The title screen loads the whole game at the same time.
    troupe.patience=repertoire.patience;
    repertoire.bind(b);
    const auto object=b.type("UnityEngine","Object"),component=b.type("UnityEngine","Component"),transform=b.type("UnityEngine","Transform");
    const auto renderer=b.type("UnityEngine","Renderer"),animator=b.type("UnityEngine","Animator");
    const auto player=b.type("UnityEngine.Playables","PlayableGraph"),handle=b.type("UnityEngine.Playables","PlayableHandle");
    const auto map=b.type("Beyond.SparkBuffer.Runtime","Map"),scene=b.type("Beyond.Login","LoginSceneRoot");
    b.call(c.state,b.type("Beyond.Gameplay","GameInstance"),"get_curState",ValueType,{},true);
    b.call(c.findAll,object,"FindObjectsByType",29,{{Class},{ValueType}},true);
    b.call(c.name,object,"get_name",String,{});
    b.call(c.transform,component,"get_transform",Class,{});
    b.call(c.children,transform,"get_childCount",Int32,{});
    b.call(c.child,transform,"GetChild",Class,{{Int32}});
    b.call(c.setParent,transform,"SetParent",Void,{{Class},{Boolean}});
    b.call(c.position,transform,"get_position",ValueType,{});
    b.call(c.rotation,transform,"get_rotation",ValueType,{});
    b.call(c.turn,transform,"get_localRotation",ValueType,{});
    b.call(c.inScene,b.type("UnityEngine","GameObject"),"get_activeInHierarchy",Boolean,{});
    b.call(c.rendererOn,renderer,"get_enabled",Boolean,{});
    b.call(c.showRenderer,renderer,"set_enabled",Void,{{Boolean}});
    b.call(c.culling,animator,"get_cullingMode",ValueType,{});
    b.call(c.update,animator,"Update",Void,{{Float}});
    b.call(c.graph,player,"Create",ValueType,{{String}},true);
    b.call(c.clock,player,"SetTimeUpdateMode",Void,{{ValueType}});
    b.call(c.evaluate,player,"Evaluate",Void,{{Float}});
    b.call(c.play,player,"Play",Void,{});
    b.call(c.destroy,player,"Destroy",Void,{});
    b.call(c.valid,player,"IsValid",Boolean,{});
    b.call(c.playable,b.type("UnityEngine.Animations","AnimationClipPlayable"),"Create",ValueType,{{ValueType},{Class}},true);
    b.call(c.output,b.type("UnityEngine.Animations","AnimationPlayableOutput"),"Create",ValueType,{{ValueType},{String},{Class}},true);
    b.call(c.feed,b.type("UnityEngine.Playables","PlayableOutputHandle"),"SetSourcePlayable",Void,{{ValueType},{Int32}});
    b.call(c.time,handle,"GetTime",13,{});
    b.call(c.setTime,handle,"SetTime",Void,{{13}});
    b.call(c.count,map,"get_count",Int32,{});
    b.call(c.key,map,"GetStringKeyByIndex",String,{{Int32}});
    c.table=b.statics(b.type("Beyond.Cfg","Tables"),"s_characterTable");
    c.tableReady=b.offset(b.type("Beyond.Cfg","SparkTable"),"m_isInit");
    c.rootType=b.type_object(scene);
    c.transformType=b.type_object(transform);
    // Steps and voices of a motion are events for a character that is not
    // there.
    b.want(c.events,animator,"set_fireEvents",Void,{{Boolean}});
}

Object Understudy::of(const Live &live,Weak handle) const {
    const auto o=handle?live.api.gchandle_get_target(handle):nullptr;
    return live.alive(o)?o:nullptr;
}
void Understudy::drop(const Live &live,Weak &handle) const {
    if (handle) live.api.gchandle_free(handle);
    handle=0;
}

bool Understudy::ready(const Live &live,int32_t state) const {
    if (state<preloadState) return false;
    const auto table=live.read_static(calls.table);
    return table && *(static_cast<const bool *>(table)+calls.tableReady);
}
// Everyone in the game's table whose model is on this computer.
void Understudy::list(const Live &live) {
    const auto table=live.read_static(calls.table);
    const auto field=live.fields.class_get_field_from_name(live.object_class(table),"m_map");
    if (!field) return;
    const void *map=static_cast<const char *>(table)+live.fields.field_get_offset(field);
    std::vector<std::string> out;
    for (int32_t i=0,n=std::min(calls.count(map),maxCharacters);i<n;++i) {
        auto name=live.text(calls.key(map,i));
        if (name.empty()) continue;
        const auto path=live.api.string_new(stand_ins::path_of(motion::prefab_of(name)).c_str());
        if (path && troupe.calls.exists(path,mainCategory)) out.push_back(std::move(name));
    }
    if (out.empty()) return;
    listed=true;
    std::sort(out.begin(),out.end());
    choice.characters=std::move(out);
    ++facts.choices;
}
void Understudy::find(const Live &live) {
    each(calls.findAll(calls.rootType,0),[&](Object o) {
        if (!root && live.alive(o)) root=live.keep(o,false);
    });
}
// The game puts one actor below the root of the scene when it opens: the
// woman, the man, or somebody unknown as long as the account has not chosen.
bool Understudy::meet(const Live &live) {
    const auto parent=calls.transform(of(live,root));
    for (int32_t i=0,n=calls.children(parent);i<n;++i) {
        const auto object=troupe.calls.gameObject(calls.child(parent,i));
        if (!live.alive(object) || !calls.inScene(object) || !lower(live.text(calls.name(object))).starts_with(actorPrefix)) continue;
        actor.object=live.keep(object,false);
        each(troupe.calls.componentsIn(object,troupe.calls.animatorType,true),[&](Object o) {
            if (!actor.animator && live.alive(o)) actor.animator=live.keep(o,false);
        });
        const std::pair<std::string_view,Weak *> bones[]={{"Bip001_Pelvis",&actor.pelvis},
            {"Bip001_L_Thigh",&actor.thigh[0]},{"Bip001_R_Thigh",&actor.thigh[1]},{"Bip001_L_Foot",&actor.foot[0]},
            {"Bip001_R_Foot",&actor.foot[1]},{"Bip001_L_Toe0",&actor.toe[0]},{"Bip001_R_Toe0",&actor.toe[1]}};
        each(troupe.calls.componentsIn(object,calls.transformType,true),[&](Object o) {
            const auto name=live.text(calls.name(o));
            for (const auto &[bone,slot]:bones) if (!*slot && name==bone) *slot=live.keep(o,false);
        });
        return true;
    }
    return false;
}

void Understudy::tick(const Live &live,const Settings &settings,uint64_t revision,double now,bool asked) {
    const auto ms=uint64_t(now*1000);
    const float seconds=float(std::clamp(now-last,0.,.1));
    last=now;
    asking|=asked;
    try {
        troupe.step(live,ms);
        repertoire.step(live,troupe.calls,ms);
        if (revision!=seen) {
            seen=revision;
            // Only a new choice disturbs who already stands there. One that
            // failed is tried again.
            if (settings!=wish || facts.phase!=Shown) {
                clear(live);
                wish=settings;
                facts.phase=root?Waiting:Away;
                facts.problem.clear();
                entered=ms;
                nextLook=0;
            }
        }
        if (!wish.active()) {
            drop(live,root);
            facts.phase=Away;
            return;
        }
        if (root && !of(live,root)) {
            clear(live);
            drop(live,root);
            facts.phase=Away;
            facts.problem.clear();
        }
        const auto state=calls.state();
        if (!root && state>=loginState && state<mainState && ms>=nextLook) {
            nextLook=ms+lookInterval;
            find(live);
            if (root) {
                clear(live);
                facts.phase=Waiting;
                entered=ms;
                nextLook=0;
            }
        }
        if (!listed && ms>=nextList && ready(live,state)) try {
            nextList=ms+4*lookInterval;
            list(live);
        } catch (...) {++counts.failures;}
        if (!root) {
            if ((asking || looking) && ready(live,state)) look_up(live,ms);
            return;
        }
        switch (facts.phase) {
        case Waiting:
            if (!actor.object && ms>=nextLook) {
                nextLook=ms+lookInterval;
                if (!meet(live)) {
                    if (ms-entered>actorPatience && facts.problem.empty()) note(facts.problem="no administrator on this title screen");
                    return;
                }
                facts.problem.clear();
                nextLook=0;
            }
            if (!actor.object) return;
            if (wish.character.empty()) facts.phase=Kept;
            else if (ms>=nextLook && ready(live,state)) {
                nextLook=ms+lookInterval;
                begin(live,ms);
            }
            break;
        case Loading:load(live,now);break;
        case Trying:
            follow(live,seconds);
            judge(live,now);
            break;
        case Shown:
            if (!of(live,actor.object)) {
                // The game exchanged its actor.
                clear(live);
                facts.phase=Waiting;
                entered=ms;
                nextLook=0;
            } else if (troupe.actors().empty() || !live.alive(troupe.actors()[0].object)) keep(live,"the game removed the model");
            else {
                follow(live,seconds);
                // Parts that were not there before are looked for now and then.
                const bool all=ms>=nextLook;
                if (all) nextLook=ms+lookInterval;
                hold(live,all);
                if (running && clip>=0 && !repertoire.clips[size_t(clip)].loops &&
                    calls.time(&playing)>=repertoire.clips[size_t(clip)].length) calls.setTime(&playing,0);
            }
            break;
        case Kept:
            if ((asking || looking) && ready(live,state)) look_up(live,ms);
            break;
        default:break;
        }
    } catch (...) {
        ++counts.failures;
        keep(live,"an error of the game");
    }
}

void Understudy::begin(const Live &live,uint64_t now) {
    chosen=plain(wish.character);
    // Tables and files of entities keep the case.
    for (const auto &c:choice.characters) if (lower(c)==chosen) chosen=c;
    const std::string prefabs[]={motion::prefab_of(chosen)};
    if (!sought) sought=now;
    const auto path=live.api.string_new(stand_ins::path_of(prefabs[0]).c_str());
    if (now-sought<filePatience && !(path && troupe.calls.exists(path,mainCategory))) return;
    stand_ins::Look look;
    each(troupe.calls.componentsIn(of(live,actor.object),troupe.calls.rendererType,true),[&](Object r) {
        if (look.layer<0 && live.alive(r) && calls.rendererOn(r)) look=troupe.look(r);
    });
    troupe.call(live,prefabs,look,now);
    if (troupe.actors()[0].phase==stand_ins::Troupe::Failed) return keep(live,troupe.actors()[0].why);
    repertoire.call(live,troupe.calls,chosen,Repertoire::World,now);
    facts.phase=Loading;
}
void Understudy::load(const Live &live,double now) {
    const auto &model=troupe.actors()[0];
    if (model.phase==stand_ins::Troupe::Failed) return keep(live,model.why);
    if (repertoire.state==Repertoire::Failed) {
        if (repertoire.source==Repertoire::Menu) return keep(live,repertoire.why);
        note("no motions of "+chosen+" for the world: "+repertoire.why);
        repertoire.call(live,troupe.calls,chosen,Repertoire::Menu,uint64_t(now*1000));
        return;
    }
    if (repertoire.state!=Repertoire::Ready || model.phase!=stand_ins::Troupe::Standing) return;
    tell_motions();
    rehearse(live,now);
}
void Understudy::tell_motions() {
    std::vector<std::string> names;
    for (const auto &c:repertoire.clips) if (!c.name.empty() && !c.human) names.push_back(c.name);
    std::sort(names.begin(),names.end());
    names.erase(std::unique(names.begin(),names.end()),names.end());
    choice.motionsOf=chosen;
    choice.motions=std::move(names);
    ++facts.choices;
    asking=false;
}
// While nobody is to be shown, the motions are read only for a tool that
// asks, and let go of at once.
void Understudy::look_up(const Live &live,uint64_t now) {
    const auto name=plain(wish.character);
    if (!looking) {
        asking=false;
        if (name.empty() || lower(choice.motionsOf)==name) return;
        chosen=name;
        for (const auto &c:choice.characters) if (lower(c)==name) chosen=c;
        looking=true;
        repertoire.call(live,troupe.calls,chosen,Repertoire::World,now);
    }
    if (repertoire.state==Repertoire::Loading) return;
    if (repertoire.state==Repertoire::Failed && repertoire.source==Repertoire::World) {
        repertoire.call(live,troupe.calls,chosen,Repertoire::Menu,now);
        return;
    }
    looking=false;
    tell_motions();
    repertoire.release(live);
}

// The copy comes to where the actor is, still dark. Its animator runs there
// until the motion shows in the bones.
void Understudy::rehearse(const Live &live,double now) {
    const auto object=troupe.actors()[0].object;
    // The scene takes the copy along when the game unloads it.
    calls.setParent(troupe.calls.transform(object),calls.transform(of(live,root)),false);
    each(troupe.calls.componentsIn(object,troupe.calls.rendererType,true),[&](Object r) {
        if (!live.alive(r) || !calls.rendererOn(r)) return;
        copy.renderers.push_back(live.keep(r,false));
        calls.showRenderer(r,false);
    });
    each(troupe.calls.componentsIn(object,troupe.calls.animatorType,true),[&](Object o) {
        if (calls.events) calls.events(o,false);
        if (!copy.animator && live.alive(o)) copy.animator=live.keep(o,false);
    });
    const std::pair<std::string_view,Weak *> bones[]={{"Bip001_L_UpperArm",&copy.upperArm[0]},{"Bip001_R_UpperArm",&copy.upperArm[1]},
        {"Bip001_L_Hand",&copy.hand[0]},{"Bip001_R_Hand",&copy.hand[1]},{"Bip001_L_Thigh",&copy.thigh[0]},{"Bip001_R_Thigh",&copy.thigh[1]}};
    each(troupe.calls.componentsIn(object,calls.transformType,true),[&](Object o) {
        const auto name=live.text(calls.name(o));
        for (const auto &[bone,slot]:bones) if (!*slot && name==bone) *slot=live.keep(o,false);
    });
    if (!copy.upperArm[0] || !copy.upperArm[1]) return keep(live,"its skeleton has no arms to check");
    // The actor's own animator stops with its renderers otherwise, and the
    // place to stand is read from its bones.
    if (const auto animator=of(live,actor.animator)) {
        actor.culling=calls.culling(animator);
        troupe.calls.setCulling(animator,alwaysAnimate);
    }
    // A motion that was given up leaves its pose, so every one is compared
    // with the pose the model was built in.
    built=limbs(live);
    follower.reset();
    follow(live,0);
    troupe.show(live,0);
    attempt=Named;
    facts.phase=Trying;
    judge(live,now);
}
// The next motion worth a try: the one of the settings, an idle one, and what
// the controller does by itself, from either controller.
bool Understudy::next(const Live &live,double now) {
    while (attempt<AttemptCount) {
        const auto kind=Attempt(attempt++);
        int index=-1;
        if (kind==Named) {
            if (wish.motion.empty()) continue;
            index=named(repertoire.clips,wish.motion);
            if (index<0) note(chosen+" has no motion "+wish.motion);
        } else if (kind==Idle) index=standing(repertoire.clips);
        if (index<0 && kind!=Default) continue;
        try {
            start(live,index);
            facts.automatic=kind!=Named;
            since=now;
            frames=0;
            acting=true;
            return true;
        } catch (...) {
            ++counts.failures;
            stop(live);
        }
    }
    return false;
}
void Understudy::start(const Live &live,int index) {
    stop(live);
    const auto animator=of(live,copy.animator);
    clip=index;
    if (index<0) {
        troupe.calls.setController(animator,repertoire.controller(live));
        calls.update(animator,0);
        return;
    }
    troupe.calls.setController(animator,nullptr);
    const auto name=live.api.string_new("EFMR title");
    graph=calls.graph(name);
    running=true;
    calls.clock(&graph,unscaledTime);
    playing=calls.playable(graph,repertoire.clip(live,size_t(index)));
    auto output=calls.output(graph,name,animator);
    calls.feed(&output,playing,0);
    calls.play(&graph);
    calls.evaluate(&graph,0);
}
void Understudy::stop(const Live &) {
    if (std::exchange(running,false)) try {
        if (calls.valid(&graph)) calls.destroy(&graph);
    } catch (...) {++counts.failures;}
    graph={};
    playing={};
}
Limbs Understudy::limbs(const Live &live) const {
    Limbs out;
    for (const auto &pair:{copy.upperArm,copy.thigh}) for (const auto h:pair) if (const auto o=of(live,h)) out.turns.push_back(calls.turn(o));
    out.arms=true;
    for (size_t side=0;side<2;++side) {
        const auto shoulder=of(live,copy.upperArm[side]),hand=of(live,copy.hand[side]);
        out.arms&=shoulder && hand;
        if (!out.arms) break;
        out.shoulder[side]=calls.position(shoulder);
        out.hand[side]=calls.position(hand);
    }
    return out;
}
void Understudy::judge(const Live &live,double now) {
    // The controller of the menu model may be on its way.
    if (repertoire.state==Repertoire::Loading) return;
    if (!live.alive(troupe.actors()[0].object)) return keep(live,"the game removed the model");
    if (repertoire.state!=Repertoire::Ready) return keep(live,repertoire.why);
    if (acting) {
        ++frames;
        if (posed(built,limbs(live))) {
            if (frames>=settleFrames) reveal(live);
            return;
        }
        if (frames<settleFrames || now-since<motionPatience) return;
        note("motion "+(clip<0?std::string("of its controller"):repertoire.clips[size_t(clip)].name)+" does not move "+chosen);
    }
    acting=false;
    if (next(live,now)) return;
    stop(live);
    clip=-1;
    if (repertoire.source==Repertoire::Menu) return keep(live,"none of its motions moves the model");
    troupe.calls.setController(of(live,copy.animator),nullptr);
    repertoire.call(live,troupe.calls,chosen,Repertoire::Menu,uint64_t(now*1000));
    attempt=Named;
}
// Both changes fall into one frame.
void Understudy::reveal(const Live &live) {
    for (const auto h:copy.renderers) if (const auto r=of(live,h)) calls.showRenderer(r,true);
    hold(live,true);
    facts.phase=Shown;
    facts.character=chosen;
    facts.motion=clip<0?std::string():repertoire.clips[size_t(clip)].name;
    facts.problem.clear();
    ++counts.shown;
    const auto place=calls.position(troupe.calls.transform(troupe.actors()[0].object)),own=calls.position(troupe.calls.transform(of(live,actor.object)));
    const auto number=[](float v) {return std::to_string(int(std::lround(v*100)));};
    note(chosen+" shown motion="+(clip<0?"controller":facts.motion)+" source="+(repertoire.source==Repertoire::World?"world":"menu")+
         " beside the actor's origin by "+number(place.x-own.x)+','+number(place.y-own.y)+','+number(place.z-own.z)+" cm");
}
// The administrator stays dark even if the game switches a part on.
void Understudy::hold(const Live &live,bool all) {
    if (!all) {
        for (const auto h:actor.hidden) if (const auto r=of(live,h);r && calls.rendererOn(r)) calls.showRenderer(r,false);
        return;
    }
    each(troupe.calls.componentsIn(of(live,actor.object),troupe.calls.rendererType,true),[&](Object r) {
        if (!live.alive(r) || !calls.rendererOn(r)) return;
        if (std::none_of(actor.hidden.begin(),actor.hidden.end(),[&](Weak h) {return of(live,h)==r;})) {
            actor.hidden.push_back(live.keep(r,false));
            ++counts.hidden;
        }
        calls.showRenderer(r,false);
    });
}
void Understudy::follow(const Live &live,float seconds) {
    const auto object=of(live,actor.object);
    if (!object) return;
    const auto at=[&](Weak h)->std::optional<Vec3> {
        if (const auto o=of(live,h)) return calls.position(o);
        return {};
    };
    Body body;
    const auto transform=troupe.calls.transform(object);
    body.root=calls.position(transform);
    body.yaw=camera::angles(calls.rotation(transform)).yaw;
    body.pelvis=at(actor.pelvis);
    for (size_t i=0;i<2;++i) {
        body.thigh[i]=at(actor.thigh[i]);
        body.foot[i]=at(actor.foot[i]);
        body.toe[i]=at(actor.toe[i]);
    }
    troupe.place(live,0,follower.step(place_of(body),seconds));
}

void Understudy::clear(const Live &live) {
    // The administrator first, whatever else goes wrong.
    for (auto &h:actor.hidden) {
        if (const auto r=of(live,h)) for (int tries=0;tries<2;++tries) try {
            calls.showRenderer(r,true);
            ++counts.restored;
            break;
        } catch (...) {++counts.failures;}
        drop(live,h);
    }
    if (actor.culling>=0) if (const auto animator=of(live,actor.animator)) try {
        troupe.calls.setCulling(animator,actor.culling);
    } catch (...) {++counts.failures;}
    stop(live);
    // Unity destroys at the end of the frame, after it has drawn it.
    if (!copy.renderers.empty() && !troupe.actors().empty())
        if (const auto object=troupe.actors()[0].object;live.alive(object)) try {
            troupe.calls.setActive(object,false);
        } catch (...) {++counts.failures;}
    troupe.dismiss(live);
    repertoire.release(live);
    for (auto *h:{&actor.object,&actor.animator,&actor.pelvis,&copy.animator}) drop(live,*h);
    for (auto *pair:{&actor.thigh,&actor.foot,&actor.toe,&copy.upperArm,&copy.hand,&copy.thigh}) for (auto &h:*pair) drop(live,h);
    for (auto &h:copy.renderers) drop(live,h);
    actor={};
    copy={};
    follower.reset();
    clip=-1;
    attempt=0;
    acting=false;
    looking=false;
    sought=0;
    facts.character.clear();
    facts.motion.clear();
    facts.automatic=false;
}
void Understudy::keep(const Live &live,std::string reason) {
    clear(live);
    facts.phase=root?Kept:Away;
    facts.problem=std::move(reason);
    note((chosen.empty()?wish.character:chosen)+" does not come: "+facts.problem);
}
}
