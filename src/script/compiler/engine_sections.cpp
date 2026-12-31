#include "compiler.h"
#include <algorithm>

namespace ef::script {
namespace {
// Names go to the engine as they are written, so keep their case.
bool object_name(SV name) {
    return !name.empty() && name.size()<=128 &&
        std::none_of(name.begin(),name.end(),[](unsigned char c){return c<' ' || c=='/' || c=='"';});
}
bool node_path(SV path) {
    if (path.empty() || path.size()>1024) return false;
    size_t depth=0;
    for (;;) {
        const auto end=path.find('/');
        if (!object_name(path.substr(0,end)) || ++depth>64) return false;
        if (end==SV::npos) return true;
        path.remove_prefix(end+1);
    }
}
}

void Compiler::load_engine_node(const File &file,const Section &section) {
    EngineNode rule{file.path,section.name};
    NodeInputs inputs;
    std::unordered_set<string> keys;
    auto components=[&](const string &value,auto &out) {
        const auto parts=split(lower(value));
        if (parts.size()!=out.size()) throw Fault{"wrong number of node components"};
        for (size_t i=0;i<out.size();++i) if (!(out[i]=expression(parts[i]))) throw Fault{"empty node component"};
    };
    for (size_t i=0;i<section.lines.size();++i) {
        sourceLine=section.numbers[i];
        const auto [key,value]=pair_of(section.lines[i]);
        if (value.empty() || !keys.insert(key).second) throw Fault{"missing or duplicate node setting"};
        if (key=="model" || key=="child") {
            if (!object_name(value)) throw Fault{"invalid node "+key};
            (key=="model"?rule.model:rule.child)=value;
        } else if (key=="anchor" || key=="node") {
            if (!node_path(value)) throw Fault{"invalid node path"};
            rule.prop=key=="anchor";
            rule.path=value;
        } else if (key=="offset") components(value,inputs.offset);
        else if (key=="rotate") components(value,inputs.rotation);
        else if (key=="active") inputs.active=expression(lower(value));
        else throw Fault{"unknown node setting"};
    }
    if (rule.model.empty() || keys.contains("anchor")==keys.contains("node")) throw Fault{"expected one model and one anchor or node"};
    if (!rule.child.empty() && !rule.prop) throw Fault{"node child requires anchor"};
    if (!inputs.offset[0] && !inputs.rotation[0]) throw Fault{"node requires offset or rotate"};
    if (std::count_if(program.engine.nodes.begin(),program.engine.nodes.end(),[&](const auto &other) {
        return other.source==rule.source && other.model==rule.model;
    })>=64) throw Fault{"too many nodes for one model"};
    program.stats.features.engineNodes=true;
    program.engine.nodes.push_back(std::move(rule));
    program.engine.nodeValues.emplace_back();
    program.nodeInputs.push_back(inputs);
}

void Compiler::load_engine_material(const File &file,const Section &section) {
    using Property=EngineMaterial::Property;
    // The setting and how many of it one section may hold.
    constexpr struct {SV key;Property::Kind kind;std::ptrdiff_t most;} settings[]={
        {"float",Property::Float,32},{"color",Property::Color,16},{"vector",Property::Vector,8},
        {"keyword",Property::Keyword,32},{"pass",Property::Pass,16},{"queue",Property::Queue,1}};
    auto allowed=[](SV name,Property::Kind kind) {
        const bool property=kind!=Property::Keyword && kind!=Property::Pass;
        return name.size()>=2 && name.size()<=96 && (!property || name[0]=='_') &&
            std::all_of(name.begin(),name.end(),[&](char c) {
                return c=='_' || (c>='A' && c<='Z') || (c>='0' && c<='9') || (kind!=Property::Keyword && c>='a' && c<='z');
            });
    };
    EngineMaterial rule{file.path,section.name};
    MaterialInputs inputs;
    std::unordered_set<string> keys;
    for (size_t i=0;i<section.lines.size();++i) {
        sourceLine=section.numbers[i];
        const auto setting=pair_of(section.lines[i]);
        const auto &key=setting.first,&value=setting.second;
        if (value.empty()) throw Fault{"missing material setting"};
        const auto known=std::find_if(std::begin(settings),std::end(settings),[&](const auto &s){return s.key==key;});
        if (key=="mesh") {
            if (!object_name(value) || rule.meshes.size()>=8) throw Fault{"invalid material mesh"};
            rule.meshes.push_back(value);
        } else if (known==std::end(settings)) {
            if (!keys.insert(key).second) throw Fault{"duplicate material setting"};
            if (key=="slot") {
                const auto slot=number(value);
                if (slot<0 || slot>=32) throw Fault{"invalid material slot"};
                rule.slot=unsigned(slot);
            } else if (key=="active") inputs.active=expression(lower(value));
            else throw Fault{"unknown material setting"};
        } else {
            auto parts=split(value);
            Property property{known->kind,{}};
            if (property.kind!=Property::Queue) {
                property.name=parts.front();
                if (!allowed(property.name,property.kind)) throw Fault{"invalid material property"};
                parts.erase(parts.begin());
            }
            if (parts.size()!=property.components()) throw Fault{"wrong number of material values"};
            if (std::count_if(rule.properties.begin(),rule.properties.end(),[&](const auto &p){return p.kind==property.kind;})>=known->most)
                throw Fault{"too many material properties"};
            // One name has one value, also as a colour and a vector.
            if (std::any_of(rule.properties.begin(),rule.properties.end(),[&](const auto &p) {
                    return p.name==property.name && (p.kind==property.kind || (!p.switches() && !property.switches()));
                })) throw Fault{"duplicate material property"};
            std::array<Id,4> values{};
            for (size_t k=0;k<parts.size();++k)
                if (!(values[k]=expression(lower(parts[k])))) throw Fault{"empty material value"};
            rule.properties.push_back(std::move(property));
            inputs.values.push_back(values);
        }
    }
    if (rule.meshes.empty() || rule.properties.empty()) throw Fault{"expected a material mesh and a property"};
    program.stats.features.engineMaterials=true;
    program.engine.materials.push_back(std::move(rule));
    program.engine.materialValues.push_back({false,std::vector<std::array<float,4>>(inputs.values.size())});
    program.materialInputs.push_back(std::move(inputs));
}
} // namespace ef::script
