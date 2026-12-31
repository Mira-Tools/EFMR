#include "lod_lock.h"
#include "actor_lod.h"
#include "il2cpp.h"
#include "model_events.h"
#include <MinHook.h>
#include <windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <ostream>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace ef::lod {
namespace {
using namespace il2cpp;
enum class State { Idle, Pending, Connecting, Unavailable, Conflict, Ready };
constexpr const char *labels[]={"off","waiting for Unity","starting","unavailable","left to another plugin","active"};
// Multiplies the camera distance the game uses for the LOD of an art tag.
constexpr float nearBias=1e-7f;
// Art tags of animated characters, creatures and what they carry.
constexpr const char *tagNames[]={"Character","Actor","Enemy","NPC","Weapon","Animal","Cloth","SceneSkinAnimated","ShadowProxy"};

using Void0=void (*)(Object,const void *);
using SetVisible=void (*)(Object,bool,const void *);
using SceneLoaded=void (*)(int32_t,int32_t,const void *);
using ObjectGetter=Object (*)(Object,const void *);
using GetInt=int32_t (*)(Object,const void *);
using Bool0=bool (*)(Object,const void *);
using SetLod=void (*)(Object,int32_t,const void *);
using Sync=void (*)(Object,Object,const void *);
using TagBias=void (*)(int32_t,float,const void *);

// Weak handles of live objects, so a switch at F10 reaches models that
// were loaded before it. Main thread only.
struct Ring {
    std::array<Weak,256> handles{};
    std::array<Object,256> seen{};
    size_t cursor{};
};

struct Lock {
    uid::UnityApi api;
    Fields fields;
    std::atomic<State> state{State::Idle};
    std::atomic<bool> wanted{};
    std::atomic<unsigned> revision{};
    std::atomic<DWORD> mainThread{};
    // Method infos, passed back to the methods they describe.
    struct {
        Object modelLoaded{},modelSet{},partRecover{},partSet{},npcSetup{},npcSync{},npcSet{},crowdSet{};
        Object weaponLoaded{},weaponAttached{};
        Object uiAwake{},uiVisible{},helperInit{},helperResume{},helperGroup{},gameObject{},artTag{},name{};
        Object groupClass{},children{},length{},valueAt{};
        Object sceneLoaded{},setMesh{},setEnabled{},setHidden{},helperLock{},partLoaded{},partObject{},transform{};
        Object check{},registerBias{},bias{},groupForce{},cloth{},face{},culled{},loaded{};
    } m;
    // Originals, each stored before its hook is enabled.
    Void0 modelLoaded{},partRecover{},weaponLoaded{},npcSetup{},registerBias{};
    Void0 helperResume{};
    SetVisible uiVisible{};
    SceneLoaded sceneLoaded{};
    Sync setMesh{};
    SetVisible setEnabled{},setHidden{};
    SetLod helperLock{};
    Void0 partLoaded{};
    ObjectGetter partObject{},transform{};
    ObjectGetter helperGroup{},gameObject{},name{};
    GetInt artTag{};
    Object (*classType)(Object){};
    Object (*typeObject)(Object){};
    Object (*objectClass)(Object){};
    int32_t characterTag=-1,actorTag=-1;
    SetLod modelSet{},partSet{},npcSet{},crowdSet{},groupForce{};
    Sync npcSync{},weaponAttached{};
    Bool0 check{},cloth{},face{},culled{},loaded{};
    TagBias bias{};
    std::array<int32_t,16> tags{};
    size_t tagCount{};
    std::string tagNote,biasNote;
    size_t cachedPtr=SIZE_MAX;
    std::atomic<unsigned> hooks{};
    // Main thread only.
    unsigned applied{};
    bool everOn{},refreshing{};
    Object pipeline{};
    Ring models,parts,npcs;
    // Scene and UI characters may never acquire a BaseModelComponent.
    struct Group {Object seen;Weak handle;};
    std::vector<Group> groups;
    size_t settledGroups{};
    std::atomic<uint64_t> uiScans{},uiGroups{},actorGroups{};
    bool actorRenderers{};
    std::atomic<uint64_t> pinned{},refreshed{},kept{},failures{};
    std::atomic<uint64_t> weaponRequests{};
    // Calls of each hook.
    struct {
        Probe modelSet{"BaseModelComponent.ForceSetLod"},partSet{"BaseModelViewPart.ForceSetLod"};
        Probe npcSet{"NPCAvatar.ForceSetLod"},crowdSet{"NPCCrowdEntityComponent.ForceSetLod"};
        Probe modelLoaded{"BaseModelComponent.OnModelLoaded"},partRecover{"BaseModelViewPart._RecoverRenderVisibility"};
        Probe weaponLoaded{"WeaponModelViewPart.PostDealLoadedModel"},weaponAttached{"WeaponModelViewPart._AppearOnNodeUnsafe"};
        Probe uiAwake{"CharUIModelMono.OnAwake"},uiVisible{"CharUIModelMono.SetVisible"};
        Probe helperInit{"EntityRenderHelper._InitRenderAndMaterial"},helperResume{"EntityRenderHelper.ResumeLOD"};
        Probe sceneLoaded{"SceneManager.Internal_SceneLoaded"},setMesh{"SkinnedMeshRenderer.set_sharedMesh"};
        Probe setEnabled{"Renderer.set_enabled"},setHidden{"Renderer.set_forceRenderingOff"};
        Probe helperLock{"EntityRenderHelper.LockLOD"},partLoaded{"BaseModelViewPart.PostDealLoadedModel"};
        Probe npcSetup{"NPCAvatar.SetUpLodConfig"},npcSync{"NPCAvatar.SyncLodSetting"};
        Probe registerBias{"HGRenderPipeline.RegisterArtTagLODBias"},check{"HGRenderPipeline.CheckGloablSetting"};
        Probe cloth{"NPCCrowdLOD.CanUpdateBeyondCloth"},face{"NPCCrowdLOD.CanUpdateFace"};
    } probes;
    // Hooked methods whose entry other methods share.
    std::string shared;
    // Render thread only.
    // Focused frames presented since the hooks are active.
    uint64_t readyFrames{};
    State reported=State::Idle;
    unsigned reportedHooks{};
    uint64_t reportedPinned{},reportedRefreshed{},reportedFailures{};
    uint64_t reportedWeapons{};
    uint64_t reportedScans{},reportedUi{},reportedActors{};
    unsigned attempts{};
    uint64_t nextAttempt{};
};
// The loader pins the runtime for the process lifetime: never destroyed.
Lock &lod() {static auto *s=new Lock;return *s;}

bool on_main(const Lock &s) {return s.mainThread.load(std::memory_order_relaxed)==GetCurrentThreadId();}
bool on(const Lock &s) {return s.wanted.load(std::memory_order_relaxed);}

// Calls into managed code that this module starts itself. A managed
// exception must not unwind into the game's caller of the hook.
template<class F,class... A> void invoke(Lock &s,F f,A... args) {
    if (!f) return;
    try {f(args...);} catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);}
}

bool alive(const Lock &s,Object o) {
    if (!o || s.cachedPtr==SIZE_MAX) return false;
    Object native{};
    std::memcpy(&native,static_cast<char *>(o)+s.cachedPtr,sizeof(native));
    return native!=nullptr;
}

void track(Lock &s,Ring &ring,Object o) {
    if (!o || s.refreshing) return;
    constexpr size_t none=SIZE_MAX;
    for (size_t i=0;i<ring.seen.size();++i)
        if (ring.seen[i]==o && ring.handles[i] && s.api.gchandle_get_target(ring.handles[i])==o) return;
    size_t slot=none;
    for (size_t i=0;i<ring.handles.size() && slot==none;++i) {
        if (ring.handles[i] && !s.api.gchandle_get_target(ring.handles[i])) {
            s.api.gchandle_free(ring.handles[i]);
            ring.handles[i]=0;
        }
        if (!ring.handles[i]) slot=i;
    }
    if (slot==none) {
        slot=ring.cursor++%ring.handles.size();
        s.api.gchandle_free(ring.handles[slot]);
    }
    ring.handles[slot]=s.api.gchandle_new_weakref(o,false);
    ring.seen[slot]=o;
}

void refresh(Lock &s,Ring &ring,SetLod set,Object method,int32_t lod) {
    for (size_t i=0;i<ring.handles.size();++i) {
        auto &h=ring.handles[i];
        if (!h) continue;
        const auto o=s.api.gchandle_get_target(h);
        if (!o) {s.api.gchandle_free(h);h=0;ring.seen[i]=nullptr;continue;}
        invoke(s,set,o,lod,static_cast<const void *>(method));
        s.refreshed.fetch_add(1,std::memory_order_relaxed);
    }
}

void near_bias(Lock &s) {
    for (size_t i=0;i<s.tagCount;++i) invoke(s,s.bias,s.tags[i],nearBias,static_cast<const void *>(s.m.bias));
}

// A Unity wrapper can outlive the native group, even with a live weak handle.
// Reapply after scene setup finishes, then only on a switch or pipeline change.
void refresh_groups(Lock &s,bool lock,bool changed) {
    size_t kept=0;
    for (size_t i=0;i<s.groups.size();++i) {
        const auto item=s.groups[i];
        const auto group=s.api.gchandle_get_target(item.handle);
        if (!alive(s,group)) {s.api.gchandle_free(item.handle);continue;}
        if (changed || (i>=s.settledGroups && lock))
            invoke(s,s.groupForce,group,lock?0:-1,static_cast<const void *>(s.m.groupForce));
        s.groups[kept++]=item;
    }
    s.groups.resize(kept);
    s.settledGroups=kept;
}

bool pin_group(Lock &s,Object group) {
    if (!group || s.objectClass(group)!=s.m.groupClass || !alive(s,group)) return false;
    const auto known=std::find_if(s.groups.begin(),s.groups.end(),[&](const auto &item) {
        return item.seen==group && s.api.gchandle_get_target(item.handle)==group;
    });
    if (known==s.groups.end()) {
        auto &item=s.groups.emplace_back(group,0u);
        item.handle=s.api.gchandle_new_weakref(group,false);
        if (!item.handle) {s.groups.pop_back();return false;}
    }
    if (!on(s)) return false;
    invoke(s,s.groupForce,group,0,static_cast<const void *>(s.m.groupForce));
    return true;
}

// Applies a switch from F10 on the main thread, and the character bias
// again whenever the game builds a new render pipeline.
void sync(Lock &s,Object pipeline) {
    const auto revision=s.revision.load(std::memory_order_acquire);
    const bool rebuilt=pipeline && pipeline!=s.pipeline;
    if (pipeline) s.pipeline=pipeline;
    if (revision==s.applied && !(rebuilt && on(s))) {
        if (s.settledGroups!=s.groups.size()) refresh_groups(s,on(s),false);
        return;
    }
    s.applied=revision;
    const bool lock=on(s);
    if (!lock && !s.everOn) return;
    s.everOn|=lock;
    s.refreshing=true;
    if (lock) near_bias(s);
    else if (s.pipeline) invoke(s,s.registerBias,s.pipeline,static_cast<const void *>(s.m.registerBias));
    const int32_t lod=lock?0:-1;
    refresh(s,s.models,s.modelSet,s.m.modelSet,lod);
    refresh(s,s.parts,s.partSet,s.m.partSet,lod);
    refresh(s,s.npcs,s.npcSet,s.m.npcSet,lod);
    refresh_groups(s,lock,true);
    s.refreshing=false;
}

// Hooks. A forced LOD that the game asks for becomes LOD0, and models
// that finish loading are forced to LOD0 at once.
void model_set(Object self,int32_t index,const void *method) {
    auto &s=lod();
    s.probes.modelSet.hit();
    if (on_main(s)) track(s,s.models,self);
    if (on(s)) index=0;
    s.modelSet(self,index,method);
}
void part_set(Object self,int32_t index,const void *method) {
    auto &s=lod();
    s.probes.partSet.hit();
    if (on_main(s)) track(s,s.parts,self);
    if (on(s)) index=0;
    s.partSet(self,index,method);
}
void npc_set(Object self,int32_t index,const void *method) {
    auto &s=lod();
    s.probes.npcSet.hit();
    if (on_main(s)) track(s,s.npcs,self);
    if (on(s)) index=0;
    s.npcSet(self,index,method);
}
void crowd_set(Object self,int32_t index,const void *method) {
    auto &s=lod();
    s.probes.crowdSet.hit();
    if (on(s)) index=0;
    s.crowdSet(self,index,method);
}
void model_loaded(Object self,const void *method) {
    auto &s=lod();
    s.probes.modelLoaded.hit();
    s.modelLoaded(self,method);
    if (!self || !on_main(s)) return;
    track(s,s.models,self);
    if (!on(s) || !s.modelSet) return;
    invoke(s,s.modelSet,self,0,static_cast<const void *>(s.m.modelSet));
    s.pinned.fetch_add(1,std::memory_order_relaxed);
}
bool pin_part(Lock &s,Object self) {
    if (!self || !on_main(s)) return false;
    track(s,s.parts,self);
    if (!on(s) || !s.partSet) return false;
    invoke(s,s.partSet,self,0,static_cast<const void *>(s.m.partSet));
    return true;
}
void part_recover(Object self,const void *method) {
    auto &s=lod();
    s.probes.partRecover.hit();
    s.partRecover(self,method);
    pin_part(s,self);
}
// A weapon can finish loading after its owner. The base load populates
// the part's own LOD groups. Both idle and combat reattach through the
// same node method, without necessarily changing renderer visibility.
void weapon_loaded(Object self,const void *method) {
    auto &s=lod();
    s.probes.weaponLoaded.hit();
    s.weaponLoaded(self,method);
    if (pin_part(s,self)) s.weaponRequests.fetch_add(1,std::memory_order_relaxed);
}
void weapon_attached(Object self,Object node,const void *method) {
    auto &s=lod();
    s.probes.weaponAttached.hit();
    s.weaponAttached(self,node,method);
    if (pin_part(s,self)) s.weaponRequests.fetch_add(1,std::memory_order_relaxed);
}

// Only enumerate children of the game's character display component.
// Its root can contain several independently culled groups, including parts
// which are inactive at construction. Never change renderer visibility.
void display_groups(Lock &s,Object self) {
    if (!on_main(s) || s.refreshing || !alive(s,self)) return;
    if (on(s)) actors::observe(self);
    ++s.uiScans;
    try {
        bool inactive=true;
        Object args[]{s.typeObject(s.classType(s.m.groupClass)),&inactive},error{};
        if (!args[0]) return;
        const auto array=s.api.runtime_invoke(s.m.children,self,args,&error);
        if (error || !array) {++s.failures;return;}
        const auto count=s.api.runtime_invoke(s.m.length,array,nullptr,&error);
        if (error || !count) {++s.failures;return;}
        const auto size=static_cast<const int32_t *>(s.api.object_unbox(count));
        if (!size || *size<0 || *size>512) {++s.failures;return;}
        const auto n=*size;
        for (int32_t i=0;i<n;++i) {
            Object arg=&i;
            const auto group=s.api.runtime_invoke(s.m.valueAt,array,&arg,&error);
            if (error) {++s.failures;return;}
            if (pin_group(s,group)) ++s.uiGroups;
        }
    } catch (...) {++s.failures;}
}
void ui_awake(Object self) {
    auto &s=lod();
    s.probes.uiAwake.hit();
    display_groups(s,self);
}
void ui_visible(Object self,bool visible,const void *method) {
    auto &s=lod();
    s.probes.uiVisible.hit();
    s.uiVisible(self,visible,method);
    if (visible) display_groups(s,self);
}

// Render helpers also belong to props and scenery. Only accept the helper's
// own typed LOD group on a character-tagged object or a character prefab.
void helper_group(Lock &s,Object self) {
    if (!on_main(s) || s.refreshing || !alive(s,self)) return;
    try {
        const auto group=s.helperGroup(self,s.m.helperGroup);
        const auto go=s.gameObject(self,s.m.gameObject);
        if (!alive(s,go)) return;
        const int tag=s.artTag?s.artTag(go,s.m.artTag):-1;
        if (tag<=0) {
            const auto name=s.name?s.name(go,s.m.name):nullptr;
            if (!name) return;
            const auto length=s.api.string_length(name);
            if (length<=0) return;
            const std::u16string_view text{s.api.string_chars(name),size_t(length)};
            if (!text.starts_with(u"chr_") && !text.starts_with(u"SK_actor_") && !text.starts_with(u"sk_actor_")) return;
        } else if (tag!=s.characterTag && tag!=s.actorTag) return;
        if (on(s)) actors::observe(self);
        if (pin_group(s,group)) ++s.actorGroups;
    } catch (...) {++s.failures;}
}
void helper_init(Object self) {
    auto &s=lod();
    s.probes.helperInit.hit();
    helper_group(s,self);
}
void helper_resume(Object self,const void *method) {
    auto &s=lod();
    s.probes.helperResume.hit();
    s.helperResume(self,method);
    helper_group(s,self);
}

// Some displays reconfigure the group's renderer list itself. Constrain
// that choice before the game deactivates the other levels.
void helper_lock(Object self,int32_t index,const void *method) {
    auto &s=lod();
    s.probes.helperLock.hit();
    if (index>0 && on(s) && on_main(s) && alive(s,self)) {
        try {
            const auto group=s.helperGroup(self,s.m.helperGroup);
            if (group && std::any_of(s.groups.begin(),s.groups.end(),[&](const auto &item) {
                return item.seen==group && s.api.gchandle_get_target(item.handle)==group;
            })) index=0;
        } catch (...) {++s.failures;}
    }
    s.helperLock(self,index,method);
}
void part_loaded(Object self,const void *method) {
    auto &s=lod();
    s.probes.partLoaded.hit();
    s.partLoaded(self,method);
    if (!self || !on(s) || !on_main(s) || s.refreshing) return;
    try {
        const auto go=s.partObject(self,s.m.partObject);
        if (alive(s,go)) actors::observe(s.transform(go,s.m.transform));
    } catch (...) {++s.failures;}
}
void scene_loaded(int32_t scene,int32_t mode,const void *method) {
    auto &s=lod();
    s.probes.sceneLoaded.hit();
    s.sceneLoaded(scene,mode,method);
    if (on_main(s)) actors::scene_changed();
}
void set_mesh(Object self,Object mesh,const void *method) {
    auto &s=lod();
    s.setMesh(self,mesh,method);
    if (on(s) && on_main(s)) actors::mesh_changed(self);
}
void set_enabled(Object self,bool enabled,const void *method) {
    auto &s=lod();
    s.setEnabled(self,enabled,method);
    if (on(s) && on_main(s)) actors::renderer_changed(self,true,enabled);
}
void set_hidden(Object self,bool hidden,const void *method) {
    auto &s=lod();
    s.setHidden(self,hidden,method);
    if (on(s) && on_main(s)) actors::renderer_changed(self,false,hidden);
}

void npc_setup(Object self,const void *method) {
    auto &s=lod();
    s.probes.npcSetup.hit();
    s.npcSetup(self,method);
    if (!self || !on_main(s)) return;
    track(s,s.npcs,self);
    if (!on(s) || !s.npcSet) return;
    invoke(s,s.npcSet,self,0,static_cast<const void *>(s.m.npcSet));
    s.pinned.fetch_add(1,std::memory_order_relaxed);
}
void npc_sync(Object self,Object group,const void *method) {
    auto &s=lod();
    s.probes.npcSync.hit();
    s.npcSync(self,group,method);
    if (!self || !on_main(s)) return;
    track(s,s.npcs,self);
    if (!on(s)) return;
    if (alive(s,group)) invoke(s,s.groupForce,group,0,static_cast<const void *>(s.m.groupForce));
    invoke(s,s.npcSet,self,0,static_cast<const void *>(s.m.npcSet));
}
bool check_setting(Object self,const void *method) {
    auto &s=lod();
    s.probes.check.hit();
    const bool result=s.check(self,method);
    if (on_main(s) && !s.refreshing) {
        sync(s,self);
        actors::update(on(s));
    }
    return result;
}
void register_bias(Object self,const void *method) {
    auto &s=lod();
    s.probes.registerBias.hit();
    s.registerBias(self,method);
    if (!on_main(s) || s.refreshing || !on(s)) return;
    if (self) s.pipeline=self;
    s.refreshing=true;
    near_bias(s);
    s.refreshing=false;
}
// Far crowd NPCs keep their cloth and faces moving while they are visible.
bool keep_moving(Lock &s,Object self) {
    if (!self || !on(s) || !on_main(s) || !s.culled || !s.loaded) return false;
    try {
        if (s.culled(self,s.m.culled) || !s.loaded(self,s.m.loaded)) return false;
    } catch (...) {s.failures.fetch_add(1,std::memory_order_relaxed);return false;}
    s.kept.fetch_add(1,std::memory_order_relaxed);
    return true;
}
bool can_cloth(Object self,const void *method) {
    auto &s=lod();
    s.probes.cloth.hit();
    return s.cloth(self,method) || keep_moving(s,self);
}
bool can_face(Object self,const void *method) {
    auto &s=lod();
    s.probes.face.hit();
    return s.face(self,method) || keep_moving(s,self);
}

bool discover(Lock &s,Object domain) {
    auto &api=s.api;
    size_t count{};
    auto assemblies=api.domain_get_assemblies(domain,&count);
    if (!assemblies || !count) return false;
    auto type=[&](const char *ns,const char *name)->Object {
        for (size_t i=0;i<count;++i)
            if (auto image=api.assembly_get_image(assemblies[i]))
                if (auto klass=api.class_from_name(image,ns,name)) return klass;
        return nullptr;
    };
    auto &m=s.m;
    const auto model=type("Beyond.Gameplay.View","BaseModelComponent");
    const auto part=type("Beyond.Gameplay.View","BaseModelViewPart");
    const auto weapon=type("Beyond.Gameplay.View","WeaponModelViewPart");
    const auto npc=type("Beyond.NPC.Avatar","NPCAvatar");
    const auto crowd=type("Beyond.NPC","NPCCrowdEntityComponent");
    const auto crowdLod=type("Beyond.NPC.Lod","NPCCrowdLOD");
    const auto pipeline=type("HG.Rendering.Runtime","HGRenderPipeline");
    const auto culling=type("UnityEngine.HyperGryph","HGCullingSystem");
    const auto tags=type("HG.Rendering.Runtime","ArtTags");
    const auto group=type("UnityEngine","LODGroup");
    const auto object=type("UnityEngine","Object");
    const auto component=type("UnityEngine","Component");
    const auto ui=type("Beyond.Gameplay.View","CharUIModelMono");
    const auto helper=type("Beyond.Gameplay.View","EntityRenderHelper");
    auto component_method=[&](Object klass,const char *name,std::initializer_list<Param> params) -> Object {
        // A missing override must not attach to the base behaviour of all objects.
        auto parent=klass;
        while (parent && parent!=component) parent=api.class_get_parent(parent);
        if (!parent || klass==component) return nullptr;
        const auto method=find(api,klass,name,Void,params);
        return method==find(api,api.class_get_parent(klass),name,Void,params)?nullptr:method;
    };
    m.uiAwake=component_method(ui,"OnAwake",{});
    m.uiVisible=component_method(ui,"SetVisible",{{Boolean}});
    m.helperInit=component_method(helper,"_InitRenderAndMaterial",{});
    m.helperResume=component_method(helper,"ResumeLOD",{});
    m.helperLock=component_method(helper,"LockLOD",{{Int32}});
    m.partLoaded=find(api,part,"PostDealLoadedModel",Void,{});
    m.partObject=find(api,part,"get_model",Class,{});
    m.transform=find(api,type("UnityEngine","GameObject"),"get_transform",Class,{});
    m.sceneLoaded=find(api,type("UnityEngine.SceneManagement","SceneManager"),"Internal_SceneLoaded",Void,{{ValueType},{ValueType}},true);
    m.setMesh=find(api,type("UnityEngine","SkinnedMeshRenderer"),"set_sharedMesh",Void,{{Class}});
    const auto renderer=type("UnityEngine","Renderer");
    m.setEnabled=find(api,renderer,"set_enabled",Void,{{Boolean}});
    m.setHidden=find(api,renderer,"set_forceRenderingOff",Void,{{Boolean}});
    m.helperGroup=find(api,helper,"get_lodGroup",Class,{});
    m.gameObject=find(api,component,"get_gameObject",Class,{});
    m.artTag=find(api,type("UnityEngine","GameObject"),"get_artTag",Int32,{});
    m.name=find(api,object,"get_name",String,{});
    const auto array=type("System","Array");
    constexpr int objectType=28,arrayType=29;
    m.groupClass=group;
    m.children=find(api,component,"GetComponentsInChildren",arrayType,{{Class},{Boolean}});
    m.length=find(api,array,"get_Length",Int32,{});
    m.valueAt=find(api,array,"GetValue",objectType,{{Int32}});
    if (model) {
        m.modelLoaded=find(api,model,"OnModelLoaded",Void,{});
        m.modelSet=find(api,model,"ForceSetLod",Void,{integer});
    }
    if (part) {
        m.partRecover=find(api,part,"_RecoverRenderVisibility",Void,{});
        m.partSet=find(api,part,"ForceSetLod",Void,{integer});
        // Only call the base setter on a verified subclass. find() also
        // searches ancestors, so never bind a missing override to its base.
        auto base=weapon;
        while (base && base!=part) base=api.class_get_parent(base);
        if (base==part) {
            auto declared=[&](const char *name,std::initializer_list<Param> params) {
                const auto method=find(api,weapon,name,Void,params);
                return method==find(api,api.class_get_parent(weapon),name,Void,params)?nullptr:method;
            };
            m.weaponLoaded=declared("PostDealLoadedModel",{});
            m.weaponAttached=declared("_AppearOnNodeUnsafe",{{Class}});
        }
    }
    if (npc) {
        m.npcSetup=find(api,npc,"SetUpLodConfig",Void,{});
        m.npcSync=find(api,npc,"SyncLodSetting",Void,{{Class}});
        m.npcSet=find(api,npc,"ForceSetLod",Void,{integer});
    }
    if (crowd) m.crowdSet=find(api,crowd,"ForceSetLod",Void,{integer});
    if (crowdLod) {
        m.cloth=find(api,crowdLod,"CanUpdateBeyondCloth",Boolean,{});
        m.face=find(api,crowdLod,"CanUpdateFace",Boolean,{});
        m.culled=find(api,crowdLod,"get_isCulled",Boolean,{});
        m.loaded=find(api,crowdLod,"get_isLoadedModel",Boolean,{});
    }
    if (pipeline) {
        m.check=find(api,pipeline,"CheckGloablSetting",Boolean,{});
        m.registerBias=find(api,pipeline,"RegisterArtTagLODBias",Void,{});
    }
    s.biasNote.clear();
    if (!culling) s.biasNote="no HGCullingSystem";
    else {
        m.bias=find(api,culling,"SetArtTagLODBias",Void,{anyInteger,{Float}},true);
        if (!m.bias) s.biasNote=signatures(api,culling,"SetArtTagLODBias");
    }
    if (group) m.groupForce=find(api,group,"ForceLOD",Void,{integer});
    if (object)
        if (auto field=s.fields.class_get_field_from_name(object,"m_CachedPtr")) s.cachedPtr=s.fields.field_get_offset(field);
    s.tagCount=0;
    s.tagNote.clear();
    if (!tags) s.tagNote="no ArtTags";
    else {
        // ArtTags is an enum: its members are static literal fields of the
        // enum type itself, so accept the enum and every integer type up to
        // eight bytes, read into a zeroed 64-bit buffer.
        Object iter{};
        while (auto field=s.fields.class_get_fields(tags,&iter)) {
            const auto name=s.fields.field_get_name(field);
            if (!name) continue;
            for (const auto *wanted:tagNames) {
                if (std::strcmp(name,wanted)) continue;
                const int kind=api.type_get_type(s.fields.field_get_type(field));
                s.tagNote+=std::string(s.tagNote.empty()?"":",")+name+':';
                if (!((kind>=4 && kind<=11) || kind==ValueType)) {s.tagNote+="type"+std::to_string(kind);continue;}
                uint64_t value{};
                s.fields.field_static_get_value(field,&value);
                s.tagNote+=std::to_string(value);
                if (value<128 && s.tagCount<s.tags.size()) s.tags[s.tagCount++]=int32_t(value);
                if (value<128 && !std::strcmp(name,"Character")) s.characterTag=int32_t(value);
                if (value<128 && !std::strcmp(name,"Actor")) s.actorTag=int32_t(value);
            }
        }
        if (s.tagNote.empty()) s.tagNote="no tag names";
    }
    return m.modelSet || m.partSet || m.npcSet || (m.bias && s.tagCount);
}

unsigned install(Lock &s,HMODULE game) {
    // Identical method bodies may share one entry: hook it once, and give
    // every method that shares it the same original.
    struct Created {void *target,*next;Probe *probe;};
    std::vector<Created> created;
    s.shared.clear();
    auto share=[&](const Probe &probe,const std::string &with) {
        s.shared+=std::string(s.shared.empty()?"":",")+probe.name+'='+with;
    };
    auto hook=[&](Object method,auto detour,auto &original,Probe &probe) {
        auto target=entry(method,game);
        if (!target) return;
        for (const auto &c:created)
            if (c.target==target) {
                original=reinterpret_cast<std::remove_reference_t<decltype(original)>>(c.next);
                share(probe,c.probe->name);
                return;
            }
        void *next{};
        if (MH_CreateHook(target,reinterpret_cast<void *>(detour),&next)!=MH_OK) return;
        original=reinterpret_cast<std::remove_reference_t<decltype(original)>>(next);
        created.push_back({target,next,&probe});
        if (const auto with=sharers(s.api,method,game);!with.empty()) share(probe,with);
    };
    // Entries that other modules follow too.
    unsigned enabled=0;
    auto follow=[&](Object method,models::Event event,models::Listener listener,Probe &probe) {
        if (!models::attach(entry(method,game),event,models::After,models::Lod,listener)) return;
        ++enabled;
        probe.hooked.store(true,std::memory_order_release);
        if (const auto with=sharers(s.api,method,game);!with.empty()) share(probe,with);
    };
    auto &m=s.m;
    auto &p=s.probes;
    hook(m.modelSet,&model_set,s.modelSet,p.modelSet);
    hook(m.partSet,&part_set,s.partSet,p.partSet);
    hook(m.npcSet,&npc_set,s.npcSet,p.npcSet);
    hook(m.crowdSet,&crowd_set,s.crowdSet,p.crowdSet);
    if (s.modelSet) hook(m.modelLoaded,&model_loaded,s.modelLoaded,p.modelLoaded);
    if (s.partSet) {
        hook(m.partRecover,&part_recover,s.partRecover,p.partRecover);
        hook(m.weaponLoaded,&weapon_loaded,s.weaponLoaded,p.weaponLoaded);
        hook(m.weaponAttached,&weapon_attached,s.weaponAttached,p.weaponAttached);
    }
    if (s.npcSet) {
        hook(m.npcSetup,&npc_setup,s.npcSetup,p.npcSetup);
        hook(m.npcSync,&npc_sync,s.npcSync,p.npcSync);
    }
    if (m.bias && s.tagCount) {
        s.bias=reinterpret_cast<TagBias>(entry(m.bias,game));
        if (!s.bias) s.biasNote="entry outside GameAssembly";
        hook(m.registerBias,&register_bias,s.registerBias,p.registerBias);
    }
    s.groupForce=reinterpret_cast<SetLod>(entry(m.groupForce,game));
    s.objectClass=reinterpret_cast<decltype(s.objectClass)>(GetProcAddress(game,"il2cpp_object_get_class"));
    if (s.groupForce && s.objectClass && s.cachedPtr!=SIZE_MAX) {
        s.classType=reinterpret_cast<decltype(s.classType)>(GetProcAddress(game,"il2cpp_class_get_type"));
        s.typeObject=reinterpret_cast<decltype(s.typeObject)>(GetProcAddress(game,"il2cpp_type_get_object"));
        if (s.classType && s.typeObject && m.children && m.length && m.valueAt) {
            follow(m.uiAwake,models::UiAwake,&ui_awake,p.uiAwake);
            hook(m.uiVisible,&ui_visible,s.uiVisible,p.uiVisible);
        }
        s.helperGroup=reinterpret_cast<ObjectGetter>(entry(m.helperGroup,game));
        s.gameObject=reinterpret_cast<ObjectGetter>(entry(m.gameObject,game));
        s.artTag=reinterpret_cast<GetInt>(entry(m.artTag,game));
        s.name=reinterpret_cast<ObjectGetter>(entry(m.name,game));
        if (s.helperGroup && s.gameObject && (s.artTag || s.name)) {
            follow(m.helperInit,models::HelperInit,&helper_init,p.helperInit);
            hook(m.helperResume,&helper_resume,s.helperResume,p.helperResume);
            hook(m.helperLock,&helper_lock,s.helperLock,p.helperLock);
        }
        if (s.actorRenderers) {
            s.partObject=reinterpret_cast<ObjectGetter>(entry(m.partObject,game));
            s.transform=reinterpret_cast<ObjectGetter>(entry(m.transform,game));
            if (s.partObject && s.transform) hook(m.partLoaded,&part_loaded,s.partLoaded,p.partLoaded);
            hook(m.sceneLoaded,&scene_loaded,s.sceneLoaded,p.sceneLoaded);
            hook(m.setMesh,&set_mesh,s.setMesh,p.setMesh);
            hook(m.setEnabled,&set_enabled,s.setEnabled,p.setEnabled);
            hook(m.setHidden,&set_hidden,s.setHidden,p.setHidden);
        }
    }
    s.culled=reinterpret_cast<Bool0>(entry(m.culled,game));
    s.loaded=reinterpret_cast<Bool0>(entry(m.loaded,game));
    if (s.culled && s.loaded) {
        hook(m.cloth,&can_cloth,s.cloth,p.cloth);
        hook(m.face,&can_face,s.face,p.face);
    }
    // The per-frame entry that applies switches comes last.
    hook(m.check,&check_setting,s.check,p.check);
    for (const auto &c:created) {
        if (MH_EnableHook(c.target)!=MH_OK) continue;
        ++enabled;
        c.probe->hooked.store(true,std::memory_order_release);
    }
    return enabled;
}

State connect(Lock &s) {
    if (GetModuleHandleW(L"hide_uid.dll") || GetModuleHandleW(L"EFMI-ForceLOD0.dll")) return State::Conflict;
    const auto game=GetModuleHandleW(L"GameAssembly.dll");
    if (!game) return State::Pending;
    if (!s.api.bind(game) || !s.fields.bind(game)) return State::Unavailable;
    const auto domain=s.api.domain_get();
    if (!domain) return State::Pending;
    const auto thread=s.api.thread_attach(domain);
    if (!thread) return State::Unavailable;
    const bool found=discover(s,domain);
    if (found && s.m.check && s.m.groupForce)
        s.actorRenderers=actors::connect(s.api,game,domain,s.cachedPtr,[](Object group) {
            auto &state=lod();
            if (state.groupForce && state.objectClass) pin_group(state,group);
        });
    s.api.thread_detach(thread);
    if (!found) return State::Unavailable;
    const auto main=game_thread();
    if (!main) return State::Pending;
    s.mainThread.store(main);
    s.hooks.store(install(s,game));
    // Without the per-frame entry an F10 switch waits for newly loaded models.
    return s.hooks.load()?State::Ready:State::Unavailable;
}
}

void configure(bool enabled,std::ostream &log) {
    auto &s=lod();
    if (s.wanted.exchange(enabled)!=enabled) {
        s.revision.fetch_add(1,std::memory_order_release);
        log<<"LOD0 lock "<<(enabled?"requested":"released")<<'\n';
    }
    const auto state=s.state.load();
    if (enabled && (state==State::Idle || state==State::Unavailable || state==State::Conflict)) {
        s.attempts=0;
        s.nextAttempt=0;
        s.state.store(State::Pending);
    } else if (!enabled && state==State::Pending) s.state.store(State::Idle);
}

void on_frame() {
    auto &s=lod();
    const auto state=s.state.load();
    if (state==State::Ready) ++s.readyFrames;
    if (state!=State::Pending || !on(s)) return;
    // The device and the first frames can predate the managed game code.
    // Leave the launch handshake a few seconds, then retry with backoff.
    const auto now=GetTickCount64();
    if (!s.nextAttempt) {s.nextAttempt=now+3000;return;}
    if (now<s.nextAttempt) return;
    if (s.attempts==6) {s.state.store(State::Unavailable);return;}
    s.nextAttempt=now+(1000ull<<s.attempts++);
    s.state.store(State::Connecting);
    try {
        std::thread([&s] {
            try {s.state.store(connect(s));}
            catch (...) {s.state.store(State::Unavailable);}
        }).detach();
    } catch (...) {s.state.store(State::Unavailable);}
}

void report(std::ostream &log) {
    auto &s=lod();
    // The render pipeline checks its settings on every frame, title and
    // loading screens included.
    il2cpp::report_quiet(log,"LOD0 lock",s.probes.check,s.readyFrames,"frames");
    const auto state=s.state.load();
    const auto hooks=s.hooks.load();
    if (state==State::Ready && s.actorRenderers) actors::report(log);
    const auto pinned=s.pinned.load(),refreshed=s.refreshed.load(),failures=s.failures.load();
    const auto weapons=s.weaponRequests.load();
    const auto scans=s.uiScans.load(),ui=s.uiGroups.load(),actors=s.actorGroups.load();
    if (state==s.reported && hooks==s.reportedHooks && pinned==s.reportedPinned &&
        scans==s.reportedScans && ui==s.reportedUi && actors==s.reportedActors &&
        refreshed==s.reportedRefreshed && failures==s.reportedFailures && weapons==s.reportedWeapons) return;
    s.reportedScans=scans;s.reportedUi=ui;s.reportedActors=actors;
    s.reportedWeapons=weapons;
    s.reported=state;s.reportedHooks=hooks;
    s.reportedPinned=pinned;s.reportedRefreshed=refreshed;s.reportedFailures=failures;
    log<<"LOD0 lock "<<labels[unsigned(state)]<<(on(s)?"":" (switched off)")<<" hooks="<<hooks;
    // Written by the connecting thread before it publishes the state.
    if (state==State::Ready || state==State::Unavailable)
    {
        log<<" tags="<<s.tagCount<<" ("<<s.tagNote<<") distanceBias="<<bool(s.bias);
        if (!s.bias && !s.biasNote.empty()) log<<" ("<<s.biasNote<<')';
        log<<" frameEntry="<<bool(s.check)<<" actorRenderers="<<(s.actorRenderers && s.probes.check.hooked.load());
        const auto weaponHooks=unsigned(s.probes.weaponLoaded.hooked.load())+unsigned(s.probes.weaponAttached.hooked.load());
        log<<" weaponHooks="<<weaponHooks
           <<" weaponLoaded="<<s.probes.weaponLoaded.count()<<" weaponAttached="<<s.probes.weaponAttached.count()
           <<" weaponRequests="<<weapons;
        log<<" uiHooks="<<unsigned(s.probes.uiAwake.hooked.load())+unsigned(s.probes.uiVisible.hooked.load())
           <<" uiScans="<<scans<<" uiGroups="<<ui
           <<" helperHooks="<<unsigned(s.probes.helperInit.hooked.load())+unsigned(s.probes.helperResume.hooked.load())
           <<" actorGroups="<<actors;
        if (!s.shared.empty()) log<<" shared=("<<s.shared<<')';
    }
    log<<" pinned="<<pinned<<" refreshed="<<refreshed<<" keptMoving="<<s.kept.load()<<" failures="<<failures<<std::endl;
}
}
