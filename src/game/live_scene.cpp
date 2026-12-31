#include "live_scene.h"

namespace ef::live {
using namespace il2cpp;

bool Access::bind(Binder &b) {
    const auto before=b.missing->size();
    api=&b.api;
    const auto object=b.type("UnityEngine","Object"),component=b.type("UnityEngine","Component");
    const auto array=b.type("System","Array");
    b.call(name,object,"get_name",String,{});
    b.call(gameObject,component,"get_gameObject",Class,{});
    b.call(transform,component,"get_transform",Class,{});
    b.call(activeInHierarchy,b.type("UnityEngine","GameObject"),"get_activeInHierarchy",Boolean,{});
    b.call(length,array,"get_Length",Int32,{});
    b.call(valueAt,array,"GetValue",28,{{Int32}});
    b.exported(classType,"il2cpp_class_get_type");
    b.exported(typeObject,"il2cpp_type_get_object");
    cachedPtr=b.offset(object,"m_CachedPtr");
    return b.missing->size()==before;
}

std::string Access::text(Object managed) const {
    const auto n=managed?api->string_length(managed):0;
    if (n<=0) return {};
    const auto chars=reinterpret_cast<const wchar_t *>(api->string_chars(managed));
    std::string out(size_t(WideCharToMultiByte(CP_UTF8,0,chars,n,nullptr,0,nullptr,nullptr)),'\0');
    WideCharToMultiByte(CP_UTF8,0,chars,n,out.data(),int(out.size()),nullptr,nullptr);
    return out;
}

std::string prefab_name(std::string name) {
    constexpr std::string_view suffix="(Clone)";
    while (name.ends_with(suffix)) {
        name.resize(name.size()-suffix.size());
        while (name.ends_with(' ')) name.pop_back();
    }
    return name;
}
bool same_name(std::string_view a,std::string_view b) {
    auto fold=[](char c){return c>='A' && c<='Z'?char(c+32):c;};
    return a.size()==b.size() && std::equal(a.begin(),a.end(),b.begin(),[&](char x,char y){return fold(x)==fold(y);});
}

bool Squad::bind(Binder &b) {
    const auto before=b.missing->size();
    const auto manager=b.type("Beyond.Gameplay.Core","SquadManager");
    b.call(player,b.type("Beyond.Gameplay","GameInstance"),"get_player",Class,{},true);
    b.call(loading,manager,"get_isSquadLoading",Boolean,{});
    b.call(count,manager,"get_slotCount",Int32,{});
    b.call(member,manager,"GetMemberBySlot",Class,{integer});
    b.call(model,b.type("Beyond.Gameplay.Core","Entity"),"get_modelCom",Class,{});
    squad=b.offset(b.type("Beyond.Gameplay","GamePlayer"),"squadManager");
    return b.missing->size()==before;
}

bool Displays::bind(Binder &b,models::Module module,models::Listener listener) {
    const auto before=b.missing->size();
    const auto object=b.type("UnityEngine","Object");
    klass=b.type("Beyond.Gameplay.View","CharUIModelMono");
    Call<void(Object)> start;
    b.call(start,klass,"OnAwake",Void,{});
    b.call(findAll,object,"FindObjectsByType",29,{{Class},{ValueType}},true);
    if (b.missing->size()!=before) return false;
    if (models::attach(reinterpret_cast<void *>(start.fn),models::UiAwake,models::After,module,listener)) return true;
    b.lack("CharUIModelMono.OnAwake hook");
    return false;
}

void Displays::awake(const Access &a,Object self) {
    if (list.size()>=64) std::erase_if(list,[&](Weak &w) {
        if (a.target(w)) return false;
        a.drop(w);
        return true;
    });
    a.watch(list.emplace_back(),self);
}

void Displays::reset(const Access &a) {
    for (auto &w:list) a.drop(w);
    list.clear();
    searched=false;
}

void Displays::search(const Access &a) {
    if (searched || !findAll) return;
    searched=true;
    // Sorting does not matter.
    a.each(findAll(a.system_type(klass),0),[&](Object o) {
        if (std::none_of(list.begin(),list.end(),[&](Weak w){return a.target(w)==o;})) a.watch(list.emplace_back(),o);
    });
}

bool Renderers::bind(Binder &b) {
    const auto before=b.missing->size();
    const auto parent=b.type("UnityEngine","Component");
    renderer=b.type("UnityEngine","Renderer");
    skinned=b.type("UnityEngine","SkinnedMeshRenderer");
    filter=b.type("UnityEngine","MeshFilter");
    b.call(children,parent,"GetComponentsInChildren",29,{{Class},{Boolean}});
    b.call(component,parent,"GetComponent",Class,{{Class}});
    b.call(skinnedMesh,skinned,"get_sharedMesh",Class,{});
    b.call(filteredMesh,filter,"get_sharedMesh",Class,{});
    b.call(materials,renderer,"get_sharedMaterials",29,{});
    b.call(setMaterials,renderer,"set_sharedMaterials",Void,{{29}});
    b.exported(objectClass,"il2cpp_object_get_class");
    return b.missing->size()==before;
}

Object Renderers::mesh(const Access &a,Object r) const {
    if (objectClass(r)==skinned) return skinnedMesh(r);
    const auto f=component(r,a.system_type(filter));
    return a.alive(f)?filteredMesh(f):nullptr;
}

bool Helpers::bind(Binder &b,models::Module module,models::Listener listener) {
    const auto before=b.missing->size();
    const auto helper=b.type("Beyond.Gameplay.View","EntityRenderHelper");
    display=b.type("Beyond.Gameplay.View","CharUIModelMono");
    Call<void(Object)> start;
    b.call(start,helper,"_InitRenderAndMaterial",Void,{});
    b.call(collect,helper,"ReFindRenderersInChildren",Void,{});
    b.call(ancestor,b.type("UnityEngine","Component"),"GetComponentInParent",Class,{{Class},{Boolean}});
    started=b.offset(helper,"m_inited");
    ofDisplay=b.offset(display,"entityRenderHelper");
    if (b.missing->size()!=before) return false;
    if (models::attach(reinterpret_cast<void *>(start.fn),models::HelperInit,models::Before,module,listener)) return true;
    b.lack("_InitRenderAndMaterial hook");
    return false;
}
}
