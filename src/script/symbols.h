#pragma once
#include "efmi/resources.h"
#include "game_values.h"
#include "material_fields.h"
#include "syntax.h"
#include <memory>

namespace ef::script {
using Id = u32;
struct List;

// What a name denotes in an expression or an assignment. It is decided once,
// when the name is interned. Running commands never parse a name again.
enum class Name : unsigned char {
    Other, Scalar, Parameter, Resource, Palette, PoseConfig, Material, This,
    Indices, Vertices, VertexConstants, PixelConstants, VertexViews, PixelViews, Output, Depth,
    ComputeViews, ComputeOutputs, ComputeConstants, ComputeOther,
    CommandList, SaveTextures, RestoreTextures, UnbindTargets, Filter,
    SlotArray, // A register family without its index, such as ps-t in ps-t[$n].
    DrawType, SourceDrawType, DrawNumber, FrameNumber,
    VertexCount, IndexCount, FirstIndex, FirstVertex, InstanceCount, FirstInstance,
    GameState // One of the values in game_values.h.
};
constexpr bool names_view(Name kind) {
    return kind==Name::Resource || (kind>=Name::This && kind<=Name::PixelViews) ||
           (kind>=Name::ComputeViews && kind<=Name::ComputeOther);
}
struct NameClass {Name kind{};uint16_t slot{};};
inline NameClass classify(SV n) {
    if (n.empty()) return {};
    if (n.front()=='$' || n.front()=='#') return {Name::Scalar};
    if (const auto i=param_index(n);i>=0) return {Name::Parameter,uint16_t(i)};
    if (n=="skeleton.palette") return {Name::Palette};
    if (n=="skeleton.config") return {Name::PoseConfig};
    if (n.starts_with(materialPrefix)) return {Name::Material};
    if (n.starts_with("resource") || n=="cursor_mask" || n=="cursor_color") return {Name::Resource};
    if (n=="this") return {Name::This};
    for (SV family:{"ps-t","vs-t","cs-t","gs-t"}) if (n==family) return {Name::SlotArray,128};
    for (SV family:{"vb","vs-cb","ps-cb","cs-cb","cs-u"}) if (n==family) return {Name::SlotArray,16};
    if (n=="o") return {Name::SlotArray,8};
    if (n.starts_with("commandlist")) return {Name::CommandList};
    if (n.starts_with("filter\\")) return {Name::Filter};
    if (n=="snapshotinitialtextures") return {Name::SaveTextures};
    if (n=="restoreinitialtextures") return {Name::RestoreTextures};
    if (n=="builtincommandlistunbindallrendertargets") return {Name::UnbindTargets};
    if (n=="ib") return {Name::Indices};
    if (n=="od") return {Name::Depth,8};
    if (n=="draw_type") return {Name::DrawType};
    if (n=="source_draw_type") return {Name::SourceDrawType};
    if (n=="draw_number") return {Name::DrawNumber};
    if (n=="frame_number") return {Name::FrameNumber};
    if (n=="vertex_count") return {Name::VertexCount};
    if (n=="index_count") return {Name::IndexCount};
    if (n=="first_index") return {Name::FirstIndex};
    if (n=="first_vertex") return {Name::FirstVertex};
    if (n=="instance_count") return {Name::InstanceCount};
    if (n=="first_instance") return {Name::FirstInstance};
    if (const auto i=game_value(n);i>=0) return {Name::GameState,uint16_t(i)};
    constexpr struct {SV prefix;int limit;Name kind;} registers[]{
        {"cs-t",128,Name::ComputeViews},{"cs-u",16,Name::ComputeOutputs},{"cs-cb",16,Name::ComputeConstants},
        {"vb",16,Name::Vertices},{"vs-cb",16,Name::VertexConstants},{"ps-cb",16,Name::PixelConstants},
        {"vs-t",128,Name::VertexViews},{"ps-t",128,Name::PixelViews},{"o",8,Name::Output}};
    for (const auto &r:registers)
        if (const auto i=slot(n,r.prefix,r.limit);i>=0) return {r.kind,uint16_t(i)};
    return {n.starts_with("cs-")?Name::ComputeOther:Name::Other};
}

// Most names are scalars or code, not resources. Keep one cache line per
// symbol and allocate a stable binding only on the first actual view access.
struct alignas(64) Symbol {
    float val{},persistBase{};
    Id alias{};
    uint16_t slot{};
    Name kind{};
    bool assigned:1{},persist:1{},savedValue:1{},savedBinding:1{},passId:1{},hasDefault:1{};
    std::unique_ptr<View> binding;
    List *list{};
    string name;
    View &resource() {
        if (!binding) binding=std::make_unique<View>();
        return *binding;
    }
    Symbol()=default;
    explicit Symbol(string n):name(std::move(n)) {
        const auto type=classify(name);
        kind=type.kind;slot=type.slot;
    }
};

#if defined(_MSC_VER) && !defined(_DEBUG)
static_assert(sizeof(Symbol)==64);
#endif

// Addresses stay valid while names are added.
class Symbols {
    static constexpr size_t shift=9,block=size_t{1}<<shift;
    std::vector<std::unique_ptr<Symbol[]>> blocks;
    size_t count{};
    template<class Owner> struct Iterator {
        Owner *owner;size_t i;
        auto &operator*() const {return (*owner)[i];}
        Iterator &operator++() {++i;return *this;}
        bool operator==(const Iterator &) const=default;
    };
public:
    Symbols() {push_back({});}
    size_t size() const {return count;}
    Symbol &operator[](size_t i) {return blocks[i>>shift][i&(block-1)];}
    const Symbol &operator[](size_t i) const {return blocks[i>>shift][i&(block-1)];}
    Symbol &at(size_t i) {if (i>=count) throw std::out_of_range("symbol");return (*this)[i];}
    const Symbol &at(size_t i) const {if (i>=count) throw std::out_of_range("symbol");return (*this)[i];}
    void push_back(string name) {
        if (count==blocks.size()*block) blocks.push_back(std::make_unique<Symbol[]>(block));
        (*this)[count++]=Symbol(std::move(name));
    }
    auto begin() {return Iterator<Symbols>{this,0};}
    auto end() {return Iterator<Symbols>{this,count};}
    auto begin() const {return Iterator<const Symbols>{this,0};}
    auto end() const {return Iterator<const Symbols>{this,count};}
};
} // namespace ef::script
