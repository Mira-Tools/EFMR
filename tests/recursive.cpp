#include "script/compiler/entries.h"
#include "script/scripts.h"
#include <algorithm>
#include <fstream>
#include <iostream>

#define CHECK(x) do { if (!(x)) { std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1; } } while (0)
namespace fs=std::filesystem;

// Names that a script does not declare refer to the main INI. Files that
// are not next to the script are looked for below the loader directory.
static int globals() {
    const auto root=fs::absolute("globals-case"),mods=root/"Mods";
    auto write=[](const fs::path &path,const char *text) {
        fs::create_directories(path.parent_path());
        std::ofstream(path,std::ios::binary)<<text;
    };
    write(root/"d3dx.ini",R"([Include]
include_recursive=Mods
[Constants]
global $g=3
global persist $kept=1
global $mine=9
[Present]
$g=100
[Key]
key=f1
$g=200
[CommandListShared]
$g=$g+1
run=CommandListInner
[CommandListInner]
$inner=$g
[CommandListMine]
$g=50
[ResourceShared]
filename=Mods\shared.buf
stride=4
)");
    write(mods/"shared.buf","sharedOK");
    write(mods/"near.buf","far.root");
    write(mods/"a/near.buf","nearNEAR");
    write(mods/"a/Mods/near.buf","own.near");
    // The reference precedes the declaration, which is in another file of
    // the same namespace.
    write(mods/"a/first.ini",R"(namespace=pack
[Present]
$seen=$g
$own=$mine
run=CommandListMine
if ResourceShared->Size==8
$size=ResourceShared->Size
endif
[ResourceNear]
filename=near.buf
[ResourceLocal]
filename=Mods\near.buf
[ResourceRoot]
filename=Mods\shared.buf
[ResourceOutside]
filename=..\..\..\shared.buf
[TextureOverrideShared]
hash=30000001
match_index_count=3
run=CommandListShared
handling=skip
vb0=ref ResourceShared
vb1=ref ResourceNear
vb2=ref ResourceLocal
vb3=ref ResourceRoot
drawindexed=3,0,0
[TextureOverrideTargets]
hash=30000002
match_index_count=3
run=CommandListUnbindAllRenderTargets
handling=skip
drawindexed=3,0,0
)");
    write(mods/"a/second.ini",R"(namespace=pack
[Constants]
global $mine=7
[CommandListMine]
$called=$called+1
[KeyKept]
key=k
$kept=5
)");
    ef::Scripts vm;
    vm.load(mods);
    CHECK(!vm.stats().invalid && !vm.stats().missingReferences && !vm.stats().unprovided && vm.stats().files==3);
    CHECK(vm.value("$g")==3 && vm.value("$kept")==1);
    ef::Frame frame;
    frame.pressed=[&](std::string_view key){return key==(frame.time==1?"k":"f1");};
    for (frame.time=1;frame.time<3;++frame.time) vm.present(frame);
    CHECK(vm.value("$\\pack\\seen")==3 && vm.value("$\\pack\\own")==7 && vm.value("$\\pack\\called")==2);
    CHECK(vm.value("$g")==3 && vm.value("$kept")==5 && vm.value("$\\pack\\size")==8);
    const auto out=vm.execute({0x30000001,3});
    CHECK(!out.failed && out.draws.size()==1 && vm.value("$g")==4 && vm.value("$inner")==4);
    const auto text=[&](int i) {
        const auto bytes=out.draws[0].slots.vb[i].read();
        return std::string(bytes.begin(),bytes.end());
    };
    CHECK(text(0)=="sharedOK" && text(1)=="nearNEAR" && text(2)=="own.near" && text(3)=="sharedOK");
    CHECK(!vm.execute({0x30000002,3}).failed);
    return 0;
}

int main() {
    CHECK(globals()==0);
    const auto root=fs::absolute("recursive-case"),mods=root/"Mods",pack=mods/"Pack";
    auto write=[](const fs::path &path,const char *text) {
        fs::create_directories(path.parent_path());
        std::ofstream(path)<<text;
    };
    auto rule=[](const fs::path &path,unsigned hash) {
        fs::create_directories(path.parent_path());
        std::ofstream(path)<<"[TextureOverrideTest]\nhash="<<std::hex<<hash<<"\nmatch_index_count=3\nhandling=skip\n";
    };
    // A late exclusion applies to the whole recursive request. Explicit
    // include is still honoured when the basename is excluded from scans.
    write(root/"d3dx.ini",R"([Include]
include_recursive=Mods\Pack
include_recursive=Mods\Pack\child
include=Mods\Pack\pinned.ini
exclude_recursive=PINNED.ini
exclude_recursive=sKiP*
exclude_recursive=archive[12].ini
exclude_recursive=temp?.ini
exclude_recursive=old.vkini
exclude_recursive=blocked.ini
include_recursive=..\outside
)");
    rule(pack/"Skip-other"/"a.ini",0x11000000);
    rule(pack/"ARCHIVE2.ini",0x11000001);
    rule(pack/"tempA.ini",0x11000002);
    rule(pack/"old.vkini",0x11000003);
    rule(mods/"other.ini",0x11000004);
    rule(pack/"DISABLED-clothes"/"part.ini",0x11000005);
    rule(pack/"blocked.ini",0x11000006);
    rule(pack/"old.ini",0x22000001);
    rule(pack/"pinned.ini",0x22000002);
    rule(pack/"Zoo.ini",0x22000003);
    rule(pack/"alpha.ini",0x22000004);
    rule(pack/"child"/"a.ini",0x22000005);
    rule(pack/"child"/"nested"/"Z.ini",0x22000006);
    rule(pack/"Child-two"/"A.ini",0x22000007);
    const auto entries=ef::script::scan_entries(mods);
    const std::vector<fs::path> expected{pack/"alpha.ini",pack/"old.ini",pack/"Zoo.ini",
        pack/"child/a.ini",pack/"child/nested/Z.ini",pack/"Child-two/A.ini"};
    CHECK(entries.files==expected);
    ef::Scripts vm;
    vm.load(mods);
    CHECK(vm.stats().files==7 && !vm.stats().fallbackPacks);
    for (unsigned i=0;i<=6;++i) CHECK(!vm.interested(0x11000000+i,3,0));
    for (unsigned i=1;i<=7;++i) CHECK(vm.interested(0x22000000+i,3,0));
    const auto audit=ef::load(mods);
    CHECK(audit.by_hash.size()==7 && audit.by_hash.contains(0x22000001) && audit.by_hash.contains(0x22000002));
    // A package cannot revive an excluded logical file through its .efvk.
    const auto manifest=pack/"ef-vulkan.mod";
    write(manifest,"version=1\nrequires=base-textures\nentry=blocked.ini\nentry=old.ini\n");
    rule(pack/"blocked.efvk",0x33000001);
    rule(pack/"old.efvk",0x33000002);
    vm.load(mods);
    CHECK(!vm.stats().nativeEntries && vm.stats().fallbackPacks==1);
    CHECK(vm.interested(0x22000001,3,0) && !vm.interested(0x33000001,3,0) && !vm.interested(0x33000002,3,0));
    write(manifest,"version=1\nrequires=base-textures\nentry=old.ini\n");
    write(pack/"alpha.ini","[IncludeMore]\ninclude_recursive=..\\..\\extra\n");
    write(root/"extra"/"loop.ini","[IncludeLoop]\ninclude_recursive=..\\Mods\\Pack\n");
    rule(root/"extra"/"extra.ini",0x44000001);
    rule(root/"extra"/"Skip.ini",0x44000002);
    vm.load(mods);
    CHECK(vm.stats().nativeEntries==1 && !vm.stats().fallbackPacks);
    CHECK(vm.interested(0x33000002,3,0) && !vm.interested(0x22000001,3,0));
    CHECK(vm.interested(0x44000001,3,0) && !vm.interested(0x44000002,3,0));
    const auto nested=ef::load(mods);
    CHECK(nested.by_hash.at(0x44000001).size()==1 && !nested.by_hash.contains(0x44000002));
    CHECK(nested.by_hash.at(0x33000002).size()==1 && !nested.by_hash.contains(0x22000001));
    fs::remove(manifest);
    write(root/"d3dx.ini","[Include]\ninclude_recursive=Mods/Pack/child\ninclude_recursive=Mods/Pack\n");
    const auto reverse=ef::script::scan_entries(mods);
    CHECK(std::count(reverse.files.begin(),reverse.files.end(),pack/"child/a.ini")==1);
    write(root/"d3dx.ini","[Include]\ninclude_recursive=selection\n");
    write(root/"selection"/"off.ini","condition=0\n[Include]\ninclude=../other/included.ini\n"
        "[TextureOverrideHidden]\nhash=55000001\nhandling=skip\n");
    rule(root/"other"/"included.ini",0x55000002);
    write(root/"selection"/"on.ini","\xef\xbb\xbfnamespace=Test\r\nCoNdItIoN=1+2*3==7 && !dx12\r\n"
        "[TextureOverrideEnabled]\r\nhash=55000003\r\nhandling=skip\r\n");
    write(root/"selection"/"dynamic.ini","condition=1 || frame_number\n"
        "[TextureOverrideDynamic]\nhash=55000004\nhandling=skip\n");
    write(root/"selection"/"random.ini","condition=1 || random(1)\n"
        "[TextureOverrideRandom]\nhash=55000005\nhandling=skip\n");
    vm.load(mods);
    CHECK(!vm.interested(0x55000001,3,0) && !vm.interested(0x55000002,3,0));
    CHECK(vm.interested(0x55000003,3,0) && !vm.interested(0x55000004,3,0));
    CHECK(!vm.interested(0x55000005,3,0));
    CHECK(vm.diagnostics(3).find("invalid include condition")!=std::string::npos);
    const auto selected=ef::load(mods);
    CHECK(selected.by_hash.size()==1 && selected.by_hash.contains(0x55000003));

    // The first file recursively selects a later sibling and explicitly
    // includes a duplicate. The prefetched legacy version must never run.
    const auto tree=fs::absolute("include-batch-case");
    fs::create_directories(tree/"Mods");
    {
        std::ofstream main(tree/"d3dx.ini");
        main<<"[Include]\ninclude_recursive=Mods\ninclude=first.ini\n";
        for (int i=0;i<48;++i) {
            auto name=std::to_string(i)+".ini";
            main<<"include=other/"<<name<<"\n";
            rule(tree/"other"/name,0x61000000+i);
        }
    }
    write(tree/"first.ini","[Include]\ninclude_recursive=other\ninclude=other/1.ini\n");
    write(tree/"other"/"ef-vulkan.mod","version=1\nrequires=base-textures\nentry=2.ini\n");
    rule(tree/"other"/"2.efvk",0x62000002);
    vm.load(tree/"Mods");
    CHECK(vm.stats().nativeEntries==1 && vm.stats().files==49);
    CHECK(!vm.interested(0x61000002,3,0) && vm.interested(0x62000002,3,0));
    CHECK(vm.interested(0x6100002f,3,0) && !vm.stats().fallbackPacks);
    return 0;
}
