#include "cloth.h"

namespace ef::cloth {
using namespace il2cpp;
void Reader::bind(engine::Binder &b) {
    kinds.clear();
    // Collected apart from what the other modules lack.
    missing.clear();
    const auto needed=b.missing;
    b.missing=&missing;
    b.call(componentsIn,b.type("UnityEngine","GameObject"),"GetComponentsInChildren",29,{{Class},{Boolean}});
    b.call(running,b.type("UnityEngine","Behaviour"),"get_isActiveAndEnabled",Boolean,{});
    const auto data=b.type("BeyondDynamicBone","ClothSerializeData"),current=b.type("BeyondDynamicBone","BeyondBoneCloth");
    kinds.push_back({b.type_object(current),b.offset(current,"serializeData"),b.offset(data,"rootBones"),b.offset(data,"ignoreFromRootBones")});
    const auto target=b.type("MagicaCloth","BoneClothTarget");
    for (const auto type:{b.type("MagicaCloth","MagicaBoneCloth"),b.type("MagicaCloth","MagicaBoneSpring")})
        kinds.push_back({b.type_object(type),b.offset(type,"clothTarget"),b.offset(target,"rootList")});
    b.missing=needed;
}
void Reader::moved(const engine::Live &live,Object model,std::vector<Object> &roots,std::vector<Object> &spared) const {
    if (!missing.empty() || !model) return;
    for (const auto &kind:kinds) {
        const auto found=componentsIn(model,kind.type,true);
        for (size_t i=0;i<engine::length(found);++i) {
            const auto cloth=engine::elements<Object>(found)[i];
            if (!live.alive(cloth) || !running(cloth)) continue;
            const auto holder=engine::field(cloth,kind.holder);
            if (!holder) continue;
            live.append(engine::field(holder,kind.roots),roots);
            if (kind.spared!=SIZE_MAX) live.append(engine::field(holder,kind.spared),spared);
        }
    }
}
}
