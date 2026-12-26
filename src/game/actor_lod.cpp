#include "actor_lod_state.h"

namespace ef::lod::actors {
using namespace il2cpp;
namespace {
using detail::State;
using detail::Stats;
State &state() {static auto *s=new State;return *s;}
} // namespace

bool connect(const uid::UnityApi &api,HMODULE game,Object domain,size_t cachedPtr,Pin pin) {
    auto &s=state();
    auto bind=[&](auto &fn,const char *name) {
        fn=reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(game,name));
        return fn!=nullptr;
    };
    if (cachedPtr==SIZE_MAX || !bind(s.classType,"il2cpp_class_get_type") ||
        !bind(s.typeObject,"il2cpp_type_get_object") || !bind(s.objectClass,"il2cpp_object_get_class")) return false;
    size_t count{};
    const auto assemblies=api.domain_get_assemblies(domain,&count);
    auto type=[&](const char *name,const char *ns="UnityEngine")->Object {
        for (size_t i=0;assemblies && i<count;++i)
            if (auto image=api.assembly_get_image(assemblies[i]))
                if (auto klass=api.class_from_name(image,ns,name)) return klass;
        return nullptr;
    };
    const auto object=type("Object"),comp=type("Component"),go=type("GameObject"),transform=type("Transform");
    const auto array=type("Array","System"),r=type("Renderer"),sk=type("SkinnedMeshRenderer");
    s.renderer=r;s.skinned=sk;s.rigid=type("MeshRenderer");s.filter=type("MeshFilter");s.animator=type("Animator");
    constexpr int arrayType=29,objectType=28;
    s.children=find(api,comp,"GetComponentsInChildren",arrayType,{{Class},{Boolean}});
    s.all=find(api,object,"FindObjectsByType",arrayType,{{Class},{ValueType},{ValueType}},true);
    if (!s.animator || !sk || !r || !s.children ||
        !s.length.bind(game,find(api,array,"get_Length",Int32,{})) ||
        !s.valueAt.bind(game,find(api,array,"GetValue",objectType,{{Int32}})) ||
        !s.ancestor.bind(game,find(api,comp,"GetComponentInParent",Class,{{Class},{Boolean}})) ||
        !s.name.bind(game,find(api,object,"get_name",String,{})) ||
        !s.gameObject.bind(game,find(api,comp,"get_gameObject",Class,{})) ||
        !s.transform.bind(game,find(api,comp,"get_transform",Class,{})) ||
        !s.parent.bind(game,find(api,transform,"get_parent",Class,{})) ||
        !s.childCount.bind(game,find(api,transform,"get_childCount",Int32,{})) ||
        !s.rootBone.bind(game,find(api,sk,"get_rootBone",Class,{})) ||
        !s.skinMesh.bind(game,find(api,sk,"get_sharedMesh",Class,{})) ||
        !s.vertexCount.bind(game,find(api,type("Mesh"),"get_vertexCount",Int32,{})) ||
        !s.active.bind(game,find(api,go,"get_activeInHierarchy",Boolean,{})) ||
        !s.activeSelf.bind(game,find(api,go,"get_activeSelf",Boolean,{})) ||
        !s.setActive.bind(game,find(api,go,"SetActive",Void,{{Boolean}})) ||
        !s.enabled.bind(game,find(api,r,"get_enabled",Boolean,{})) ||
        !s.setEnabled.bind(game,find(api,r,"set_enabled",Void,{{Boolean}})) ||
        !s.hidden.bind(game,find(api,r,"get_forceRenderingOff",Boolean,{})) ||
        !s.setHidden.bind(game,find(api,r,"set_forceRenderingOff",Void,{{Boolean}})) ||
        !s.shadowMode.bind(game,find(api,r,"get_shadowCastingMode",ValueType,{})) ||
        !s.group.bind(game,find(api,r,"get_LODGroup",Class,{}))) return false;
    s.filterMesh.bind(game,find(api,s.filter,"get_sharedMesh",Class,{}));
    s.component.bind(game,find(api,comp,"GetComponent",Class,{{Class}}));
    s.occlusion.bind(game,find(api,r,"get_allowOcclusionWhenDynamic",Boolean,{}));
    s.setOcclusion.bind(game,find(api,r,"set_allowOcclusionWhenDynamic",Void,{{Boolean}}));
    s.getBox.bind(game,find(api,r,"get_localBounds_Injected",Void,{{ValueType}}));
    s.setBox.bind(game,find(api,r,"set_localBounds_Injected",Void,{{ValueType}}));
    s.inverse.bind(game,find(api,r,"get_worldToLocalMatrix_Injected",Void,{{ValueType}}));
    s.cached=cachedPtr;s.pin=pin;s.api=&api;
    return true;
}

void observe(Object root) {
    auto &s=state();
    if (!s.api || s.busy || !s.alive(root)) return;
    s.busy=true;
    try {s.collect(root);} catch (...) {++s.errors;}
    s.busy=false;
}
void scene_changed() {state().discover=true;}
void renderer_changed(Object r,bool isEnabled,bool value) {
    auto &s=state();
    if (!s.api || s.busy) return;
    s.visibility(r,isEnabled,value);
}
void mesh_changed(Object r) {
    auto &s=state();
    if (!s.api || s.busy) return;
    s.busy=true;
    Object lastGroup{};
    try {s.see(r,s.managed_type(s.animator),lastGroup);} catch (...) {++s.errors;}
    s.busy=false;
}
void update(bool enabled) {
    auto &s=state();
    if (!s.api || s.busy) return;
    s.busy=true;
    try {
        if (!enabled) {
            if (!s.parts.empty()) s.clear();
            s.discover=true;
        } else {
            const auto now=GetTickCount64();
            if (s.all && s.discover && now>=s.nextSceneScan) {
                s.nextSceneScan=now+2000;
                s.discover=false;
                s.collect(nullptr);
            }
            if (s.changed()) s.enforce();
            if (!s.incomplete.empty() && now>=s.retryAt) {
                s.retryAt=now+1000;
                s.recover();
                if (s.dirty) s.enforce();
            }
        }
    } catch (...) {++s.errors;}
    s.busy=false;
}
void report(std::ostream &log) {
    auto &s=state();
    const Stats now{s.tracked.load(),s.paired.load(),s.muted.load(),s.promoted.load(),s.eyes.load(),s.missing.load(),s.ambiguous.load()};
    const auto errors=s.errors.load();
    if (now==s.reported && errors==s.reportedErrors) return;
    s.reported=now;s.reportedErrors=errors;
    log<<"LOD0 actors parts="<<now.parts<<" pairs="<<now.pairs<<" muted="<<now.muted
       <<" restoredHigh="<<now.restoredHigh<<" eyes="<<now.eyes<<" missing="<<now.missing
       <<" ambiguous="<<now.ambiguous<<" scans="<<s.scans.load()<<" retries="<<s.retries.load()<<" errors="<<errors<<'\n';
}
} // namespace ef::lod::actors
