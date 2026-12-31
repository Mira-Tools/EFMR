#include "control/protocol.h"
#include "script/reload.h"
#include <algorithm>
#include <chrono>
#include <fstream>
#include <iostream>
#include <thread>

using namespace ef;
using namespace ef::control;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return __LINE__;}} while(0)
namespace {
const auto root=fs::absolute("packs-case"),mods=root/"Mods";
void write(const fs::path &file,std::string_view text) {
    fs::create_directories((mods/file).parent_path());
    std::ofstream(mods/file,std::ios::binary)<<text;
}
uint32_t at(const Scripts &vm,std::string_view path) {
    const auto &packs=vm.packs();
    for (uint32_t i=0;i<packs.size();++i) if (packs[i].path==path) return i;
    return Pack::none;
}
// Every need as "user<-provider,... name".
std::string needs(const Scripts &vm) {
    std::string out;
    for (const auto &n:vm.pack_needs()) {
        out+=vm.packs()[n.user].path.substr(5)+"<-";
        for (size_t i=0;i<n.providers.size();++i) out+=(i?",":"")+vm.packs()[n.providers[i]].path.substr(5);
        out+=" "+n.name+"\n";
    }
    return out;
}
const auto manifest="version=1\nrequires=base-textures\nentry=main.ini\n";

int folders() {
    write("Role/Coat/ef-vulkan.mod",manifest);
    write("Role/Coat/main.efvk","namespace=Coat\n[KeyCoat]\nkey=j\n$x=1\n[Present]\n$y=$x\n");
    // A package inside a package is its own.
    write("Role/Coat/Extra/ef-vulkan.mod",manifest);
    write("Role/Coat/Extra/main.efvk","[KeyExtra]\nkey=k\n$x=1\n");
    // Helpers below a legacy Mod stay with it, and a group folder is none.
    write("Group/Old/mod.ini","namespace=Old\n[KeyOld]\nkey=f8\nback=f6\ntype=cycle\n$c=0,1\n[Constants]\nglobal persist $c=0\n");
    write("Group/Old/parts/deep/helper.ini","[KeyHelper]\nkey=u\n$x=1\n");
    write("Group/Marked/main.ini","[KeyMarked]\nkey=n\n$x=1\n");
    write("Group/Marked/efmr-menu-only.txt","");
    write("single.ini","[KeySingle]\nkey=p\n$x=1\n");
    Scripts vm;
    vm.load(mods);
    const auto &packs=vm.packs();
    CHECK(packs.size()==5 && vm.stats().nativeEntries==2 && vm.pack_needs().empty());
    const auto old=at(vm,"Mods\\Group\\Old"),coat=at(vm,"Mods\\Role\\Coat");
    CHECK(old!=Pack::none && packs[old].scripts==2 && packs[old].bindings==2 && !packs[old].native && packs[old].keys);
    CHECK(coat!=Pack::none && packs[coat].native && packs[coat].scripts==1 && packs[coat].bindings==1);
    CHECK(at(vm,"Mods\\Role\\Coat\\Extra")!=Pack::none && at(vm,"Mods\\single.ini")!=Pack::none);
    CHECK(!packs[at(vm,"Mods\\Group\\Marked")].keys && vm.uses_single_key("f8") && !vm.uses_single_key("n"));

    // Without its folder a pack leaves nothing behind, but stays listed.
    ScriptReload reload;
    PackChoices choices;
    auto load=[&] {
        ScriptReload::Build build;
        reload.poll(mods,true,choices);
        for (int i=0;i<2000;++i) {
            const auto status=reload.poll(mods,false,choices);
            if (status==ScriptReload::Status::Ready) return reload.activate(vm,build);
            if (status==ScriptReload::Status::Failed) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
        return false;
    };
    std::vector<const PackNeed *> blocking;
    auto choose=[&](std::string_view line) {
        blocking.clear();
        const auto p=parse(line);
        return p.error!=Error::None?p.error:choose_packs(p.request,vm,choices,blocking);
    };
    const auto n=std::to_string(old)+","+std::to_string(coat);
    CHECK(choose("efmr/1 p pack disable 1 "+n)==Error::None && choices.disabled.size()==2);
    CHECK(load() && vm.packs().size()==5 && vm.stats().nativeEntries==1);
    CHECK(!vm.packs()[at(vm,"Mods\\Group\\Old")].enabled && !vm.packs()[at(vm,"Mods\\Role\\Coat")].enabled);
    CHECK(vm.packs()[at(vm,"Mods\\Role\\Coat\\Extra")].enabled && vm.packs()[at(vm,"Mods\\Group\\Old")].scripts==2);
    CHECK(!vm.uses_single_key("f8") && !vm.uses_single_key("u") && !vm.uses_single_key("j") && vm.uses_single_key("k"));
    CHECK(!vm.defined("$\\old\\c") && !vm.stats().errors);
    // Silent keys behave as with the marker, which a choice also overrides.
    const auto both=std::to_string(at(vm,"Mods\\Group\\Old"))+" disable "+std::to_string(at(vm,"Mods\\single.ini"));
    CHECK(choose("efmr/1 p pack enable 2 "+both)==Error::None);
    CHECK(choose("efmr/1 p pack keys off 2 "+std::to_string(at(vm,"Mods\\Group\\Old")))==Error::None);
    CHECK(choose("efmr/1 p pack keys on 2 "+std::to_string(at(vm,"Mods\\Group\\Marked")))==Error::None);
    CHECK(load() && vm.defined("$\\old\\c") && !vm.uses_single_key("f8") && !vm.uses_single_key("u"));
    CHECK(vm.uses_single_key("n") && !vm.uses_single_key("p"));
    CHECK(!vm.packs()[at(vm,"Mods\\Group\\Old")].keys && vm.packs()[at(vm,"Mods\\Group\\Marked")].keys);
    CHECK(choose("efmr/1 p pack enable 3 99")==Error::NotFound);
    // The same scripts without choices load everything again.
    choices={};
    CHECK(load() && vm.uses_single_key("f8") && vm.uses_single_key("p") && vm.stats().nativeEntries==2);
    return 0;
}

int shared() {
    std::error_code ec;
    fs::remove_all(mods,ec);
    write("Body/body.ini",R"(namespace=Body
[Constants]
global $height=1
global $own=0
[ResourceBones]
[ResourceMesh]
filename=mesh.buf
[CommandListPose]
$own=1
[TextureOverrideBody]
hash=11111111
ResourceBones=copy vs-t0
)");
    // Reads a variable, a file, filled bones and a command list.
    write("Dress/dress.ini","[Present]\n$lift=$\\Body\\height*2\n[TextureOverrideDress]\nhash=22222222\nvs-t3=Resource\\Body\\Bones\n");
    write("Shoes/shoes.ini","[Present]\nrun=CommandList\\Body\\Pose\n");
    // Writing another pack's variable is no need, nor is a name nobody has.
    write("Remote/remote.ini","[Present]\n$\\Body\\own=1\n$z=$\\Gone\\value\n");
    // Two copies of a Mod that share a namespace stand alone.
    for (const auto *name:{"Twin1","Twin2"})
        write(fs::path(name)/"twin.ini","namespace=Twin\n[Constants]\nglobal $t=1\n[ResourceT]\n[Present]\n$u=$t\nResourceT=copy ps-t0\nps-t1=ResourceT\n");
    Scripts vm;
    vm.load(mods);
    CHECK(vm.packs().size()==6);
    CHECK(needs(vm)=="Dress<-Body $\\body\\height\nShoes<-Body commandlist\\body\\pose\n" ||
          needs(vm)=="Shoes<-Body commandlist\\body\\pose\nDress<-Body $\\body\\height\n" ||
          needs(vm)=="Dress<-Body $\\body\\height\nShoes<-Body commandlist\\body\\pose\n");
    const auto body=at(vm,"Mods\\Body"),dress=at(vm,"Mods\\Dress"),shoes=at(vm,"Mods\\Shoes");
    PackChoices choices;
    std::vector<const PackNeed *> blocking;
    auto choose=[&](std::vector<uint32_t> off) {
        Request r;
        r.command=Command::Pack;
        r.pack=PackPart::Switch;
        r.off=std::move(off);
        blocking.clear();
        return choose_packs(r,vm,choices,blocking);
    };
    CHECK(choose({body})==Error::Required && blocking.size()==2 && choices==PackChoices{});
    CHECK(choose({body,dress})==Error::Required && blocking.size()==1 && blocking[0]->user==shoes);
    const auto refused=required_reply("p",vm,blocking);
    CHECK(refused=="{\"protocol\":1,\"id\":\"p\",\"ok\":false,\"error\":\"required\",\"requiredBy\":[{\"index\":"+std::to_string(shoes)+
          ",\"path\":\"Mods\\\\Shoes\",\"needs\":["+std::to_string(body)+"],\"name\":\"commandlist\\\\body\\\\pose\"}]}");
    CHECK(choose({shoes})==Error::None && choose({body,dress,shoes})==Error::None && choices.disabled.contains("mods\\body"));
    const auto listed=packs_reply("l",7,vm);
    CHECK(listed.starts_with("{\"protocol\":1,\"id\":\"l\",\"ok\":true,\"generation\":7,\"packs\":[{\"index\":0,"));
    CHECK(listed.find("\"path\":\"Mods\\\\Body\",\"enabled\":true,\"keys\":true,\"native\":false,\"scripts\":1,\"bindings\":0,\"requiredBy\":["+
                      std::to_string(std::min(dress,shoes))+","+std::to_string(std::max(dress,shoes))+"]")!=listed.npos);
    fs::remove_all(root,ec);
    return 0;
}

// The sections and variables of d3dx.ini belong to no pack. Switching a pack
// off changes neither their values nor what the other packs resolve.
int main_ini() {
    std::error_code ec;
    fs::remove_all(mods,ec);
    fs::create_directories(mods);
    std::ofstream(root/"d3dx.ini")<<"[Include]\ninclude_recursive=Mods\n[Constants]\nglobal $scale=2\nglobal $ticks=0\n"
        "[ResourceShared]\n[CommandListTick]\n$ticks=$ticks+$scale\n";
    write("Maker/maker.ini","namespace=Maker\n[Present]\nrun=CommandListTick\n$a=$scale\nResourceShared=copy ps-t0\n");
    write("Taker/taker.ini","namespace=Taker\n[Present]\nrun=CommandListTick\nps-t1=ResourceShared\n$b=$ticks\n");
    write("Own/own.ini","namespace=Own\n[Constants]\nglobal $scale=7\n[CommandListTick]\n$own=$scale\n[Present]\nrun=CommandListTick\n");
    const auto load=[&](Scripts &vm,std::set<std::string> off) {
        const PackChoices choices{std::move(off),{}};
        ScriptReload reload;
        ScriptReload::Build build;
        auto status=reload.poll(mods,true,choices);
        for (int i=0;i<2000 && status!=ScriptReload::Status::Ready && status!=ScriptReload::Status::Failed;++i) {
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
            status=reload.poll(mods,false,choices);
        }
        if (status!=ScriptReload::Status::Ready || !reload.activate(vm,build)) return false;
        vm.present({});
        return true;
    };
    Scripts vm;
    CHECK(load(vm,{}));
    // Only the resource that one fills and the other binds ties two packs.
    CHECK(vm.packs().size()==3 && needs(vm)=="Taker<-Maker resourceshared\n");
    CHECK(vm.value("$ticks")==4 && vm.value("$\\maker\\a")==2 && vm.value("$\\own\\own")==7 && vm.value("$scale")==2);
    Scripts own;
    CHECK(load(own,{"mods\\own"}));
    CHECK(own.packs().size()==3 && needs(own)==needs(vm) && !own.stats().errors && !own.stats().missingReferences);
    CHECK(own.value("$ticks")==4 && own.value("$\\maker\\a")==2 && !own.defined("$\\own\\own"));
    Scripts maker;
    CHECK(load(maker,{"mods\\maker"}));
    CHECK(maker.pack_needs().empty() && !maker.stats().errors && !maker.stats().missingReferences);
    CHECK(maker.value("$ticks")==2 && maker.value("$\\taker\\b")==2 && maker.value("$\\own\\own")==7);
    fs::remove_all(root,ec);
    return 0;
}

int protocol() {
    const auto p=parse("efmr/1 a pack enable 7 3,0 disable 12").request;
    CHECK(p.command==Command::Pack && p.pack==PackPart::Switch && p.generation==7 && p.on==std::vector<uint32_t>({3,0}) &&
          p.off==std::vector<uint32_t>{12});
    CHECK(parse("efmr/1 a pack").request.pack==PackPart::Show && command_name(Command::Pack)=="pack");
    CHECK(parse("efmr/1 a pack keys off 7 1").request.off.size()==1 && parse("efmr/1 a pack keys on 7 1").request.on.size()==1);
    for (const auto *bad:{"enable","enable 1","enable 1 1,1","enable 1 1,","enable 1 ,1","enable 1 1 enable 2","enable 1 1 disable",
                          "enable 1 1 disable 1","keys","keys off 1","keys maybe 1 1","keys on 1 1 2","toggle 1 1"})
        CHECK(parse(std::string("efmr/1 a pack ")+bad).error==Error::Malformed);
    Status now{true,true};
    now.generation=7;
    // Hidden Mods can still be switched, old indices cannot.
    CHECK(admit(p,now)==Error::None);
    now.generation=8;
    CHECK(admit(p,now)==Error::Stale && admit(parse("efmr/1 a pack").request,now)==Error::None);
    CHECK(error_name(Error::Required)=="required");
    return 0;
}
}

int main() {
    std::error_code ec;
    fs::remove_all(root,ec);
    if (const int line=protocol()) return line;
    if (const int line=folders()) return line;
    if (const int line=shared()) return line;
    return main_ini();
}
