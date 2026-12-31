#pragma once
#include "engine_link.h"
#include "model_events.h"
#include <algorithm>
#include <string>
#include <vector>

// How the modules find the characters that are on screen: the members of
// the squad and the characters of menus and display scenes. Main thread
// only, except for the binding. Managed exceptions reach the caller.
namespace ef::live {
using engine::Binder;
using engine::Call;
using engine::Object;
using engine::Weak;

// Objects, names and components. Each module binds its own copy.
struct Access {
    const uid::UnityApi *api{};
    size_t cachedPtr=SIZE_MAX;
    Call<Object(Object)> name,gameObject,transform;
    Call<bool(Object)> activeInHierarchy;
    Call<int32_t(Object)> length;
    Call<Object(Object,int32_t)> valueAt;
    Object (*classType)(Object){};
    Object (*typeObject)(Object){};

    // Returns false with the reasons in the binder's list.
    bool bind(Binder &b);
    bool alive(Object o) const {return engine::field(o,cachedPtr)!=nullptr;}
    // The live object of a handle.
    Object target(Weak handle) const {
        const auto o=handle?api->gchandle_get_target(handle):nullptr;
        return alive(o)?o:nullptr;
    }
    void drop(Weak &handle) const {
        if (handle) api->gchandle_free(handle);
        handle=0;
    }
    void watch(Weak &handle,Object o) const {
        drop(handle);
        handle=api->gchandle_new_weakref(o,false);
    }
    std::string text(Object managed) const;
    std::string name_of(Object o) const {return text(name(o));}
    Object system_type(Object klass) const {return typeObject(classType(klass));}
    // Every element of a managed array, up to a sane number.
    template<class F> void each(Object array,F visit) const {
        const auto n=array?std::min(length(array),4096):0;
        for (int32_t i=0;i<n;++i) if (const auto o=valueAt(array,i)) visit(o);
    }
};
// Instantiated prefabs carry "(Clone)", once per copy.
std::string prefab_name(std::string name);
// ASCII letters without case, as the game treats its names.
bool same_name(std::string_view a,std::string_view b);

struct Squad {
    enum State { None, Loading, Ready };
    Call<Object()> player;
    Call<bool(Object)> loading;
    Call<int32_t(Object)> count;
    Call<Object(Object,int32_t)> member;
    Call<Object(Object)> model;
    size_t squad=SIZE_MAX;

    bool bind(Binder &b);
    // Visits the model component of each member. While a squad loads, its
    // members are not reported.
    template<class F> State visit(F f) const {
        const auto current=engine::field(player(),squad);
        if (!current) return None;
        if (loading(current)) return Loading;
        const auto n=std::min(count(current),4);
        for (int32_t i=0;i<n;++i) {
            const auto entity=member(current,i);
            if (const auto com=entity?model(entity):nullptr) f(com);
        }
        return Ready;
    }
};

// Live CharUIModelMono components: followed from their OnAwake, after one
// search for those that were there before.
struct Displays {
    Object klass{};
    Call<Object(Object,int32_t)> findAll;
    std::vector<Weak> list;
    bool searched{};

    // Attaches the listener, which has to call awake.
    bool bind(Binder &b,models::Module module,models::Listener listener);
    void awake(const Access &a,Object self);
    // Forgets everything. The next visit searches again.
    void reset(const Access &a);
    template<class F> void visit(const Access &a,F f) {
        search(a);
        std::erase_if(list,[&](Weak &w) {
            const auto display=a.target(w);
            if (!display) {a.drop(w);return true;}
            f(display);
            return false;
        });
    }
private:
    void search(const Access &a);
};

// The renderers below a component, their meshes and shared materials.
struct Renderers {
    Object renderer{},skinned{},filter{};
    Call<Object(Object,Object,bool)> children;
    Call<Object(Object,Object)> component;
    Call<Object(Object)> skinnedMesh,filteredMesh,materials;
    Call<void(Object,Object)> setMaterials;
    Object (*objectClass)(Object){};

    bool bind(Binder &b);
    // Null for a renderer of another kind, such as particles.
    Object mesh(const Access &a,Object r) const;
    template<class F> void visit(const Access &a,Object root,F f) const {
        a.each(children(root,a.system_type(renderer),true),f);
    }
};

// EntityRenderHelper keeps the renderers and materials of one model for the
// game's effects. ReFindRenderersInChildren makes it collect them anew: it
// ends what it added, then runs _InitRenderAndMaterial and restarts effects.
struct Helpers {
    Object display{};
    Call<void(Object)> collect;
    Call<Object(Object,Object,bool)> ancestor;
    size_t started=SIZE_MAX,ofDisplay=SIZE_MAX;

    bool bind(Binder &b,models::Module module,models::Listener before);
    bool ready(const Access &a,Object helper) const {
        return a.alive(helper) && *(static_cast<const bool *>(helper)+started);
    }
};
}
