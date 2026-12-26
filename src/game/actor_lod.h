#pragma once
#include "il2cpp.h"
#include <optional>
#include <string>
#include <string_view>

namespace ef::lod::actors {
// The mesh name includes the character, the part and its ordinal. Two
// meshes with the same index buffer can belong to different LODs.
enum class Kind { Other, Face, Eye };
struct Mesh {
    std::string part;
    unsigned level;
    Kind kind;
    size_t actorEnd;
    std::string_view actor() const {return std::string_view(part).substr(0,actorEnd);}
};

inline std::optional<Mesh> identify(std::u16string_view name) {
    if (name.size()<12 || name.size()>160) return {};
    std::string part;
    part.reserve(name.size());
    for (auto c:name) {
        if (c>127) return {};
        part.push_back(char(c>=u'A' && c<=u'Z'?c+32:c));
    }
    for (std::string_view suffix:{" (instance)","(clone)"})
        if (part.ends_with(suffix)) part.resize(part.size()-suffix.size());
    if (!part.starts_with("s_actor_") && !part.starts_with("s_npc_major_")) return {};
    const auto lod=part.rfind("_lod");
    if (lod==part.npos || lod+5!=part.size() || part.back()<'0' || part.back()>'9') return {};
    const auto level=unsigned(part.back()-'0');
    part.resize(lod);
    // Match the entire stem, including side, skin and component suffixes.
    // Only structural eye meshes follow a face. Numbered expression meshes
    // and effects must never all be brought on by a visible face.
    const auto first=part.find('_',part.starts_with("s_actor_")?8:12);
    if (first==part.npos || part.find('_',first+1)==part.npos) return {};
    auto kind=Kind::Other;
    auto end=part.find("_face_",first);
    if (end!=part.npos) kind=Kind::Face;
    else for (const auto token:{"_eyebrow_","_brow_","_iris_","_eyeshadow_","_eyelash_","_eyelid_"}) {
        end=part.find(token,first);
        if (end!=part.npos) {kind=Kind::Eye;break;}
    }
    return Mesh{std::move(part),level,kind,end};
}

using il2cpp::Object;
using Pin=void (*)(Object);
bool connect(const uid::UnityApi &api,HMODULE game,Object domain,size_t cachedPtr,Pin pin);
// All visits run on the Unity thread. Scene load notifications coalesce
// until the pipeline checks its settings.
void observe(Object component);
void scene_changed();
void renderer_changed(Object renderer,bool isEnabled,bool value);
void mesh_changed(Object renderer);
void update(bool enabled);
void report(std::ostream &log);
}
