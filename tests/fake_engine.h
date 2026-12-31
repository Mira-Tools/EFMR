#pragma once
#include "game/engine_link.h"
#include <map>
#include <memory>
#include <string>
#include <vector>

// Just enough of the managed runtime to run a module of src/game against
// objects of this process. A null native pointer is a destroyed object.
namespace fake {
struct Object {
    void *header[2]{};
    void *native{this};
    std::u16string name;
};
inline constexpr size_t cachedPtr=offsetof(Object,native);

inline std::map<ef::il2cpp::Weak,void *> &handles() {static std::map<ef::il2cpp::Weak,void *> h;return h;}
inline void bind(ef::uid::UnityApi &api) {
    api.gchandle_new_weakref=[](void *o,bool)->ef::il2cpp::Weak {
        static ef::il2cpp::Weak next=1;
        handles()[next]=o;
        return next++;
    };
    api.gchandle_get_target=[](ef::il2cpp::Weak h)->void * {
        const auto found=handles().find(h);
        return found==handles().end()?nullptr:found->second;
    };
    api.gchandle_free=[](ef::il2cpp::Weak h) {handles().erase(h);};
    // Managed strings of the fake engine are plain UTF-16 strings.
    api.string_length=[](void *s) {return int32_t(static_cast<std::u16string *>(s)->size());};
    api.string_chars=[](void *s) {return static_cast<std::u16string *>(s)->c_str();};
}
}
