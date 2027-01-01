#include "voice_fixture.h"
#include "game/voice_bank.h"
#include <iostream>
#include <random>

using namespace ef::voices;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)
namespace {
struct Result {std::vector<BankSound> sounds;fixture::Bytes data;bool done,broken;size_t changed;};
// Feeds the bank in pieces, which end at these places.
Result run(fixture::Bytes data,BankReader::Change change,std::vector<size_t> cuts={}) {
    BankReader r;
    Result out;
    r.change=change;
    r.found=[&](const BankSound &s) {out.sounds.push_back(s);};
    cuts.push_back(data.size());
    size_t at=0;
    for (auto end:cuts) {r.feed(at,data.data()+at,end-at);at=end;}
    return {out.sounds,data,r.done(),r.broken(),r.changed};
}
bool same(const BankSound &a,const fixture::Sound &b) {return a.object==b.object && a.plugin==b.plugin && a.source==b.source && a.stream==b.stream;}
}
int main() {
    constexpr uint32_t vorbis=0x40001,opus=0x140001;
    std::vector<fixture::Sound> sounds{{10,vorbis,1000,5000},{11,vorbis,1001,300,1},{12,vorbis,1002,0,2,1,0},{13,opus,1003,40},{14,0x650002,1004,8}};
    const auto data=fixture::bank(sounds);
    auto r=run(data,{});
    CHECK(r.done && !r.broken && r.data==data && r.sounds.size()==5 && !r.changed);
    for (size_t i=0;i<5;++i) CHECK(same(r.sounds[i],sounds[i]));
    CHECK(r.sounds[0].encoding()==Vorbis && r.sounds[3].encoding()==OpusWem && !r.sounds[4].encoding());

    // The recording in memory keeps its place, the streamed ones lose their
    // start in memory, and other encodings stay.
    auto after=sounds;
    after[0].source=after[1].source=after[2].source=0xabcdef01;
    after[0].size=777;after[1].size=0;after[1].stream=2;
    const auto expected=fixture::bank(after);
    const BankReader::Change change{0xabcdef01,777,Vorbis};
    r=run(data,change);
    CHECK(r.data==expected && r.changed==3 && r.sounds.size()==5 && same(r.sounds[0],sounds[0]) && same(r.sounds[1],sounds[1]));
    std::mt19937 random(3);
    for (size_t i=1;i<data.size();++i) CHECK(run(data,change,{i}).data==expected);
    for (int k=0;k<200;++k) {
        std::vector<size_t> cuts;
        for (size_t at=0;(at+=random()%9)<data.size();) cuts.push_back(at);
        r=run(data,change,cuts);
        CHECK(r.data==expected && r.done && r.sounds.size()==5);
    }

    // Banks without sounds, of another version, and no banks.
    CHECK(run(fixture::bank({}),change).done && run(fixture::bank(sounds,140),change).broken && run(fixture::Bytes(100,0),change).broken);
    auto none=fixture::bank(sounds);
    none.resize(60);
    CHECK(!run(none,change).done && !run(none,change).broken);
    // The engine may leave out what it does not need.
    BankReader g;
    auto copy=data;
    g.feed(0,copy.data(),49);
    g.feed(55,copy.data()+55,copy.size()-55);
    CHECK(g.done() && g.sounds==5);
    BankReader b;
    b.feed(0,copy.data(),70);
    b.feed(71,copy.data()+71,20);
    CHECK(b.broken());
    BankReader again;
    again.feed(0,copy.data(),70);
    again.feed(60,copy.data()+60,20);
    CHECK(again.broken());
    // Numbers that are damaged end it without reading past the piece.
    for (int k=0;k<2000;++k) {
        auto bad=data;
        for (int i=0;i<3;++i) bad[random()%bad.size()]=uint8_t(random());
        run(bad,change,{random()%bad.size()});
    }
    std::cout<<"voice bank checks passed\n";
}
