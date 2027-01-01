#include "packs.h"
#include <algorithm>
#include <map>

namespace ef {
std::vector<const PackNeed *> broken_needs(const std::vector<Pack> &packs,const std::vector<PackNeed> &needs,
                                           const std::set<uint32_t> &off) {
    std::vector<const PackNeed *> out;
    for (const auto &need:needs) {
        if (off.contains(need.user) || !packs.at(need.user).enabled) continue;
        const auto gone=[&](uint32_t i) {return off.contains(i) || !packs.at(i).enabled;};
        if (std::any_of(need.providers.begin(),need.providers.end(),[&](uint32_t i) {return off.contains(i);}) &&
            std::all_of(need.providers.begin(),need.providers.end(),gone)) out.push_back(&need);
    }
    return out;
}

namespace script {
void PackLinks::finish(Program &program) {
    if (!active) return;
    std::map<Id,std::set<u32>> givers;
    for (const auto &[id,pack]:defined) {
        // An empty resource is only a name. Whoever fills it provides it.
        const auto d=program.declarations.find(id);
        if (program.symbols[id].kind!=Name::Resource || (d!=program.declarations.end() &&
            (!d->second.path.empty() || !d->second.initial.empty()))) givers[id].insert(pack);
    }
    for (const auto &[id,pack]:filled) givers[id].insert(pack);
    // One need for each pack and set of providers, with its first name.
    std::map<std::pair<u32,std::vector<u32>>,string> needs;
    for (const auto &[id,pack]:used) {
        const auto found=givers.find(id);
        if (found==givers.end() || found->second.contains(pack) || found->second.contains(Pack::none)) continue;
        const auto &name=program.symbols[id].name;
        auto &known=needs[{pack,{found->second.begin(),found->second.end()}}];
        if (known.empty() || name<known) known=name;
    }
    program.packNeeds.clear();
    for (auto &[key,name]:needs) program.packNeeds.push_back({key.first,key.second,std::move(name)});
    *this={};
}
}
}
