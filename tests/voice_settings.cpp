#include "game/voice_settings.h"
#include <fstream>
#include <iostream>

using namespace ef::voices;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

int main() {
    const auto good=parse_settings("\xef\xbb\xbf; note\r\n[Voices]\r\nenabled = on\r\nchr_0003_endminf = Japanese\r\nNPC.Some-one=kr\r\n");
    CHECK(good.valid && good.active() && good.speakers==(std::vector<Choice>{{"chr_0003_endminf",Japanese},{"NPC.Some-one",Korean}}));
    CHECK(parse_settings("[voices]\na=cn\nb=en\nc=ja\nd=ko\n").speakers==(std::vector<Choice>{{"a",Chinese},{"b",English},{"c",Japanese},{"d",Korean}}));
    CHECK(!parse_settings("[voices]\nenabled=off\na=english\n").active() && parse_settings("[voices]\n").active());
    for (const char *bad:{"","a=english\n","[other]\na=english\n","[voices]\na\n","[voices]\na=french\n","[voices]\na=\n","[voices]\n=english\n",
                          "[voices]\na=english\na=korean\n","[voices]\na b=english\n","[voices]\nenabled=yes\n","[voices]\nenabled=on\nenabled=on\n",
                          "[voices]\n[voices]\n","[voices]\n\xe4\xb8\xad=english\n"}) CHECK(!parse_settings(bad).valid);
    std::string many="[voices]\n";
    for (int i=0;i<256;++i) many+="s"+std::to_string(i)+"=en\n";
    CHECK(parse_settings(many).speakers.size()==256 && !parse_settings(many+"t=en\n").valid);
    CHECK(!parse_settings("[voices]\n"+std::string(70,'a')+"=en\n").valid && !parse_settings(std::string(20000,'\n')).valid);

    const auto both=parse_settings("[voices]\nenabled = on\nshort_lines = off ; battle\na=ja ; note = x\n\n[Packs]\nB = c.bevoice = on ; best\n\xe5\xa3\xb0.BEVOICE=off\n");
    CHECK(both.valid && !both.shortLines && good.shortLines && both.speakers==(std::vector<Choice>{{"a",Japanese}}));
    CHECK(both.packs==(std::vector<std::pair<std::string,bool>>{{"B = c.bevoice",true},{"\xe5\xa3\xb0.BEVOICE",false}}) && good.packs.empty());
    CHECK(parse_settings("[packs]\na.bevoice=on\n").active() && !parse_settings("[packs]\na.bevoice=on\n[voices]\nenabled=off\n").active());
    for (const char *bad:{"[packs]\na.zip=on\n","[packs]\n.bevoice=on\n","[packs]\n../a.bevoice=on\n","[packs]\nC:a.bevoice=on\n","[packs]\na\\b.bevoice=on\n",
                          "[packs]\na.bevoice\n","[packs]\na.bevoice=yes\n","[packs]\na.bevoice=on\nA.bevoice=on\n","[packs]\n[packs]\n",
                          "[voices]\nshort_lines=1\n","[voices]\nshort_lines=on\nshort_lines=on\n"}) CHECK(!parse_settings(bad).valid);

    const auto root=fs::absolute("voice-case");
    fs::remove_all(root); // created by this test only
    fs::create_directories(root);
    CHECK(read_settings(root,good)==Settings{});
    std::ofstream(root/"efmr-voices.ini")<<"[voices]\na=korean\n";
    CHECK(read_settings(root,{}).speakers.front().second==Korean);
    std::ofstream(root/"efmr-voices.ini")<<"[voices]\na=k\n";
    const auto kept=read_settings(root,good);
    CHECK(!kept.valid && kept.speakers==good.speakers);

    // Korean is not on this computer, so its speaker stays with Chinese.
    std::array<Pack,LanguageCount> packs{Pack::Unknown,Pack::Unknown,Pack::Loaded,Pack::Absent};
    Settings s=parse_settings("[voices]\na=japanese\nb=korean\nc=chinese\n");
    CHECK(Routes::needed(s,Chinese)==(std::array{false,false,true,true}) && Routes::needed(s,Japanese)==(std::array{true,false,false,true}));
    Routes r;
    CHECK(r.update(s,Chinese,packs)==(std::vector<Choice>{{"a",Japanese}}) && r.update(s,Chinese,packs).empty());
    CHECK(r.of("a",Chinese)==Japanese && r.of("b",Chinese)==-1 && r.of("x",Chinese)==-1);
    // Downloaded in the meantime.
    packs[Korean]=Pack::Loaded;
    CHECK(r.update(s,Chinese,packs)==(std::vector<Choice>{{"b",Korean}}));
    // The player turns to Japanese. The Chinese files of the game are closed now.
    packs[Chinese]=Pack::Absent;
    CHECK(r.update(s,Japanese,packs).empty() && r.of("a",Japanese)==-1 && r.of("b",Japanese)==Korean);
    packs[Chinese]=Pack::Loaded;
    CHECK(r.update(s,Japanese,packs)==(std::vector<Choice>{{"c",Chinese}}));
    // Without choices everybody follows the player, now and later.
    CHECK(r.update({},Japanese,packs)==(std::vector<Choice>{{"b",Japanese},{"c",Japanese}}) && Routes::needed({},Japanese)==(std::array{false,false,false,false}));
    CHECK(r.update({},English,packs)==(std::vector<Choice>{{"a",English},{"b",English},{"c",English}}) && r.of("a",English)==-1);
    CHECK(r.update(s,-1,packs).empty() && r.update(s,9,packs).empty());
    std::cout<<"voice settings checks passed\n";
}
