#include "ink_interface.h"
#include "ink_table.h"

namespace ef::ink {
using namespace il2cpp;
namespace {
constexpr uint64_t scanInterval=250,loadTimeout=30000;
constexpr const char *displayNames[]={"chr_0003_endminf_uimodel","chr_0002_endminm_uimodel"};
constexpr size_t donorTargets[]={InkFemale,InkMale};
}

bool Interface::bind(live::Binder &b,models::Listener awake,models::Listener collect) {
    const auto before=b.missing->size();
    scene.bind(b);
    renderers.bind(b);
    const auto loader=b.type("Beyond.Resource","I18NAssetLoader"),handle=b.type("Beyond.Resource","FAssetProxyHandle");
    const auto gameObject=b.type("UnityEngine","GameObject");
    b.call(load,loader,"LoadAsync",ValueType,{{ValueType},{Class},integer},true);
    b.call(get,handle,"Get",Class,{});
    b.call(done,handle,"get_isDone",Boolean,{});
    b.call(error,handle,"get_hasError",Boolean,{});
    b.call(dispose,handle,"Dispose",Void,{});
    b.call(transform,gameObject,"get_transform",Class,{});
    b.exported(keep,"il2cpp_gchandle_new");
    objectType=gameObject;
    return b.missing->size()==before && helpers.bind(b,models::Ink,collect) && displays.bind(b,models::Ink,awake);
}

std::optional<size_t> Interface::administrator(Object display) const {
    const auto name=live::prefab_name(scene.name_of(scene.gameObject(display)));
    for (size_t i=0;i<std::size(displayNames);++i) if (live::same_name(name,displayNames[i])) return i;
    return {};
}

void Interface::release(Donor &d,Donor::State next) {
    for (auto &m:d.materials) scene.drop(m);
    d.materials.clear();
    d.sources.clear();
    const bool held=d.state==Donor::Loading || d.state==Donor::Ready;
    d.state=next;
    if (held) dispose(&d.handle);
    d.handle={};
}

// The materials of the ink prefab, by part. Its renderers are only read.
bool Interface::read(Donor &d,Object prefab) {
    renderers.visit(scene,transform(prefab),[&](Object r) {
        const auto mesh=renderers.mesh(scene,r);
        const auto part=part_of(scene.name_of(r),scene.alive(mesh)?scene.name_of(mesh):std::string());
        const auto materials=part?renderers.materials(r):nullptr;
        if (!materials) return;
        size_t live=0;
        scene.each(materials,[&](Object m){live+=scene.alive(m);});
        // An empty slot would leave a hole in the menu character.
        if (!live || live!=size_t(scene.length(materials))) return;
        d.materials.push_back(keep(materials,false));
        d.sources.push_back({*part,live});
    });
    return !d.sources.empty();
}

void Interface::fetch(size_t who,uint64_t now,Has has) {
    auto &d=donors[who];
    if (d.state==Donor::None) {
        if (!has(donorTargets[who])) return;
        d.handle=load({targets[donorTargets[who]].hash()},scene.system_type(objectType),0);
        d.state=Donor::Loading;
        d.since=now;
    }
    if (d.state!=Donor::Loading) return;
    const char *failure{};
    if (error(&d.handle)) failure="could not be loaded";
    else if (!done(&d.handle)) {
        if (now-d.since<=loadTimeout) return;
        failure="took too long to load";
    } else {
        const auto prefab=get(&d.handle);
        if (scene.alive(prefab) && renderers.objectClass(prefab)==objectType && read(d,prefab)) d.state=Donor::Ready;
        else failure="has no materials to use";
    }
    if (!failure) return;
    release(d,Donor::Failed);
    notes->add("Ink appearance: "+std::string(targets[donorTargets[who]].name)+' '+failure+", keeping the original menu character");
}

bool Interface::same(Object a,Object b) const {
    if (!a || !b) return false;
    const auto n=scene.length(a);
    if (n!=scene.length(b)) return false;
    for (int32_t i=0;i<n;++i) if (scene.valueAt(a,i)!=scene.valueAt(b,i)) return false;
    return true;
}

// The original returns unless the game gave the renderer something else.
void Interface::undress(Dressed &d) {
    const auto r=scene.target(d.renderer);
    const auto original=scene.api->gchandle_get_target(d.original),worn=scene.api->gchandle_get_target(d.worn);
    if (r && original && same(renderers.materials(r),worn)) renderers.setMaterials(r,original);
    scene.drop(d.renderer);
    scene.drop(d.original);
    scene.drop(d.worn);
}

void Interface::apply(Object root,size_t who) {
    const auto &donor=donors[who];
    const bool dress=wanted && donor.state==Donor::Ready;
    unsigned changed=0,kept=0;
    std::string names;
    renderers.visit(scene,root,[&](Object r) {
        const auto known=std::find_if(dressed.begin(),dressed.end(),[&](const auto &d) {
            return d.seen==r && scene.target(d.renderer)==r;
        });
        if (known!=dressed.end()) {
            if (dress && same(renderers.materials(r),scene.api->gchandle_get_target(known->worn))) return;
            undress(*known);
            dressed.erase(known);
        }
        if (!dress) return;
        const auto mesh=renderers.mesh(scene,r);
        if (!scene.alive(mesh)) return;
        const auto name=scene.name_of(mesh);
        const auto part=part_of(scene.name_of(r),name);
        const auto original=renderers.materials(r);
        const auto source=part && original?find_source(donor.sources,*part,size_t(scene.length(original))):std::nullopt;
        if (!source) {
            ++kept;
            names+=' '+name;
            return;
        }
        const auto next=scene.api->gchandle_get_target(donor.materials[*source]);
        if (same(original,next)) return;
        Dressed d;
        scene.watch(d.renderer,r);
        d.seen=r;
        d.original=keep(original,false);
        d.worn=keep(next,false);
        dressed.push_back(d);
        renderers.setMaterials(r,next);
        ++changed;
    });
    if (changed) {
        replaced.fetch_add(1,std::memory_order_relaxed);
        notes->add("Ink appearance: "+std::string(displayNames[who])+" parts="+std::to_string(changed)+" kept="+
                   std::to_string(kept)+names);
    }
}

void Interface::awake(Object display) {
    if (wanted) displays.awake(scene,display);
}

void Interface::collecting(Object helper) {
    if (!wanted && dressed.empty()) return;
    const auto display=helpers.ancestor(helper,scene.system_type(helpers.display),true);
    if (!scene.alive(display)) return;
    if (const auto who=administrator(display)) apply(helper,*who);
}

void Interface::retry() {
    for (auto &d:donors) if (d.state==Donor::Failed) d.state=Donor::None;
}

void Interface::tick(bool on,uint64_t now,Has has) {
    if (on!=wanted) {
        wanted=on;
        nextScan=0;
        for (auto &w:settled) scene.drop(w);
        settled.clear();
        if (on) displays.reset(scene);
    }
    if ((!wanted && dressed.empty() && donors[0].state==Donor::None && donors[1].state==Donor::None) || now<nextScan) return;
    nextScan=now+scanInterval;
    std::erase_if(settled,[&](Weak &w) {
        if (scene.target(w)) return false;
        scene.drop(w);
        return true;
    });
    // Collecting a display runs the game's code, so list them first.
    std::vector<std::pair<Object,size_t>> found;
    displays.visit(scene,[&](Object display) {
        if (const auto who=administrator(display)) found.emplace_back(display,*who);
    });
    for (const auto &[display,who]:found) {
        if (std::any_of(settled.begin(),settled.end(),[&,d=display](Weak w){return scene.target(w)==d;})) continue;
        if (wanted) {
            fetch(who,now,has);
            if (donors[who].state!=Donor::Ready) continue;
        }
        // Nothing was put on, so there is nothing to take off.
        else if (dressed.empty()) break;
        scene.watch(settled.emplace_back(),display);
        // The game takes the new materials for its own only if it collects
        // them again. Its helper calls back into collecting.
        const auto helper=engine::field(display,helpers.ofDisplay);
        if (helpers.ready(scene,helper)) helpers.collect(helper);
        else apply(scene.transform(display),who);
    }
    if (!wanted) {
        // Whatever no display led to.
        for (auto &d:dressed) undress(d);
        dressed.clear();
        for (auto &d:donors) if (d.state!=Donor::Failed) release(d,Donor::None);
    } else std::erase_if(dressed,[&](Dressed &d) {
        if (scene.target(d.renderer)) return false;
        undress(d);
        return true;
    });
    worn.store(unsigned(dressed.size()),std::memory_order_relaxed);
}
}
