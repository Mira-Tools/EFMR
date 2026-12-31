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
} // namespace ef::script
