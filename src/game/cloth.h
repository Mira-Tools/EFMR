#pragma once
#include "engine_link.h"
#include <vector>

// The cloth components of the game: BeyondBoneCloth on the characters of the
// world and the older MagicaCloth. Main thread only.
namespace ef::cloth {
using il2cpp::Object;

class Reader {
    engine::Call<Object(Object,Object,bool)> componentsIn;
    engine::Call<bool(Object)> running;
    // A class whose instances move the bones below some roots.
    struct Kind {Object type{};size_t holder=SIZE_MAX,roots=SIZE_MAX,spared=SIZE_MAX;};
    std::vector<Kind> kinds;
    std::string missing;
public:
    // Nothing here is needed by the rest of the runtime. What is missing is
    // named by `lacks`.
    void bind(engine::Binder &b);
    const std::string &lacks() const {return missing;}
    // The transforms whose bones cloth moves, and those below them that it
    // leaves alone. Only running components count.
    void moved(const engine::Live &live,Object model,std::vector<Object> &roots,std::vector<Object> &spared) const;
};
}
