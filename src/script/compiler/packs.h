#pragma once
#include "script/program.h"

namespace ef::script {
// Collects, per Mod folder, which shared names its scripts define, fill and
// use. Names of one pack never leave it unless the author writes another
// namespace or gives two packs the same one.
class PackLinks {
    struct Site {Id id;u32 pack;};
    std::vector<Site> used,filled,defined;
    // The pack that last noted a name, so a repeated name costs one compare.
    std::vector<u32> lastUse,lastFill;
    static bool fresh(std::vector<u32> &last,Id id,u32 pack) {
        if (last.size()<=id) last.resize(size_t(id)+1024,Pack::none-1);
        return std::exchange(last[id],pack)!=pack;
    }
public:
    // Only the real load collects. Manifest checks compile without it.
    bool active{};
    // The pack of the file being compiled, none for the framework's scripts.
    u32 pack=Pack::none;
    // While the target of an assignment is parsed, a resource is filled.
    bool filling{};
    struct Filling {
        bool &flag;
        explicit Filling(PackLinks &links):flag(links.filling) {flag=true;}
        ~Filling() {flag=false;}
    };
    void use(Id id) {if (active && pack!=Pack::none && fresh(lastUse,id,pack)) used.push_back({id,pack});}
    void fill(Id id) {if (active && fresh(lastFill,id,pack)) filled.push_back({id,pack});}
    void define(Id id) {if (active) defined.push_back({id,pack});}
    // A name that is not a scalar: those are used where they are read.
    void mention(Id id,Name kind) {
        if (kind==Name::Resource) filling?fill(id):use(id);
        else if (kind==Name::CommandList || kind==Name::Filter || kind==Name::Other) use(id);
    }
    // Applies a change of names to everything collected so far.
    void rename(const auto &change) {for (auto *sites:{&used,&filled,&defined}) for (auto &site:*sites) change(site.id);}
    void finish(Program &program);
};
}
