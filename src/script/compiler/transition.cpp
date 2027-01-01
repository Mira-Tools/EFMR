#include "compiler.h"
#include <algorithm>

namespace ef::script {
void Compiler::load_transition(const File &file,const Section &section) {
    TransitionRule rule{file.path,section.name};
    std::unordered_set<string> keys;
    const auto components=[&](const string &value,auto &out) {
        const auto parts=split(lower(value));
        if (parts.size()!=out.size()) throw Fault{"wrong number of transition components"};
        for (size_t i=0;i<out.size();++i) if (!(out[i]=expression(parts[i]))) throw Fault{"empty transition component"};
    };
    const auto variable=[&](const string &value) {
        if (value.size()<2 || value[0]!='$' || value.find_first_of("\\ \t!+-*/%<>|&^=,()[]~")!=string::npos)
            throw Fault{"expected local transition variable"};
        return resolve(lower(value));
    };
    for (size_t i=0;i<section.lines.size();++i) {
        sourceLine=section.numbers[i];
        const auto [key,value]=pair_of(section.lines[i]);
        if (value.empty() || !keys.insert(key).second) throw Fault{"missing or duplicate transition setting"};
        if (key=="watch") {
            for (const auto &name:split(value)) {
                const auto id=variable(name);
                if (std::find(rule.watch.begin(),rule.watch.end(),id)!=rule.watch.end()) throw Fault{"duplicate transition variable"};
                rule.watch.push_back(id);
            }
            if (rule.watch.size()>32) throw Fault{"too many transition variables"};
        } else if (key=="from") components(value,rule.from);
        else if (key=="to") components(value,rule.to);
        else if (key=="light") components(value,rule.light);
        else if (key=="duration") rule.duration=expression(lower(value));
        else if (key=="edge") rule.edge=expression(lower(value));
        else if (key=="enabled") rule.enabled=expression(lower(value));
        else if (key=="active") rule.active=variable(value);
        else if (key=="progress") rule.progress=variable(value);
        else throw Fault{"unknown transition setting"};
    }
    if (rule.watch.empty() || !rule.from[0] || !rule.to[0] || !rule.duration) throw Fault{"transition requires watch, duration, from and to"};
    if (rule.light[0] && !rule.edge) throw Fault{"transition light requires edge"};
    if (!program.transitionIds.emplace(resolve(section.name),u32(program.transitions.size())).second) throw Fault{"duplicate transition"};
    program.stats.features.dissolve=true;
    program.transitions.push_back(std::move(rule));
}

// material.dissolve = progress, from, to [, edge width [, light]]
Instruction Compiler::dissolve_command(const string &value) {
    program.stats.features.dissolve=true;
    if (value=="null") return {Op::Dissolve};
    const auto parts=split(value);
    if (parts.size()!=7 && parts.size()!=8 && parts.size()!=11) throw Fault{"wrong number of dissolve values"};
    std::array<std::array<Id,5>,3> values{};
    for (size_t i=0;i<parts.size();++i)
        if (!(values[i/5][i%5]=expression(parts[i]))) throw Fault{"empty dissolve value"};
    const auto first=Id(program.args.size());
    program.args.insert(program.args.end(),values.begin(),values.end());
    return {Op::Dissolve,1,first,Id(parts.size())};
}

// transition = NativeTransitionX, CommandListParts
Instruction Compiler::transition_command(const string &value) {
    const auto parts=split(value);
    if (parts.size()!=2 || !parts[0].starts_with("nativetransition") || !parts[1].starts_with("commandlist"))
        throw Fault{"expected a NativeTransition section and a command list"};
    program.stats.features.dissolve=true;
    const auto id=resolve(parts[0]);
    program.transitionCommands.push_back(id);
    return {Op::Transition,id,resolve(parts[1])};
}
// Only this package's own sections satisfy its commands.
void Compiler::check_transitions() const {
    for (const auto id:program.transitionCommands)
        if (!program.transitionIds.contains(id)) throw Fault{"missing transition declaration"};
}
} // namespace ef::script
