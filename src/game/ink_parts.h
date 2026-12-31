#pragma once
#include <algorithm>
#include <array>
#include <optional>
#include <span>
#include <string>
#include <string_view>

// Engine-free part of the ink menu characters. The game has no ink prefab
// for them, so their materials come from the world model. Which renderer
// gets which materials follows from the names of their meshes.
namespace ef::ink {
struct Part {
    // What the mesh covers, then its own number: "cloth_01", "iris_l_01".
    std::string key;
    // Length of the first of the two within the key.
    size_t kind{};
    unsigned lod{};
    std::string_view kind_name() const {return std::string_view(key).substr(0,kind);}
};

inline std::optional<Part> part_in(std::string_view name) {
    std::string text(name);
    for (auto &c:text) if (c>='A' && c<='Z') c+=32;
    unsigned lod=0;
    if (const auto at=text.rfind("_lod");at!=text.npos && at+4<text.size() && text[at+4]>='0' && text[at+4]<='9') {
        lod=unsigned(text[at+4]-'0');
        text.resize(at);
    }
    // The shadow of the hair and the eye shadow are parts of the face. Any
    // other shadow is a proxy that is never seen. Longer words come first.
    constexpr std::array<std::pair<std::string_view,std::string_view>,15> words{{
        {"hairshadow","hairshadow"},{"hair_shadow","hairshadow"},{"eyeshadow","eyeshadow"},{"eye_shadow","eyeshadow"},
        {"shadow",""},{"eyebrow","brow"},{"brow","brow"},{"eyelash","eyelash"},{"iris","iris"},{"cloth","cloth"},
        {"hair","hair"},{"face","face"},{"body","body"},{"vfx","effect"},{"fx_","effect"}}};
    for (const auto &[word,kind]:words) {
        const auto at=text.find(word);
        if (at==text.npos) continue;
        if (kind.empty()) return {};
        auto rest=text.substr(at+word.size());
        if (word.back()=='_') rest.insert(0,1,'_');
        return Part{std::string(kind)+rest,kind.size(),lod};
    }
    return {};
}
// The mesh name says more than the name of the renderer.
inline std::optional<Part> part_of(std::string_view renderer,std::string_view mesh) {
    if (auto part=part_in(mesh)) return part;
    return part_in(mesh.empty() || mesh.find("hadow")==mesh.npos?renderer:std::string_view{});
}

struct Source {
    Part part;
    size_t slots{};
};
// The source for a part with this many material slots: the same part, else
// the only one of its kind. The most detailed level wins.
inline std::optional<size_t> find_source(std::span<const Source> sources,const Part &part,size_t slots) {
    std::optional<size_t> best;
    bool exact=false;
    std::string_view only;
    bool several=false;
    for (size_t i=0;i<sources.size();++i) {
        const auto &s=sources[i];
        if (s.part.kind_name()!=part.kind_name()) continue;
        if (only.empty()) only=s.part.key;
        else several|=only!=s.part.key;
        const bool same=s.part.key==part.key;
        if (s.slots!=slots || same<exact) continue;
        if (!best || same>exact || s.part.lod<sources[*best].part.lod) {best=i;exact=same;}
    }
    return exact || !several?best:std::nullopt;
}
}
