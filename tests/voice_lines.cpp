#include "voice_fixture.h"
#include "game/voice_lines.h"
#include <iostream>

using namespace ef::voices;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)
namespace {
std::shared_ptr<const Table> table(uint32_t event,uint32_t id,int32_t voice=5) {
    auto pack=std::make_shared<VoicePack>();
    pack->file="p.bevoice";
    Recording r{"chr_a","chr_a_hit",{},2.5f,Vorbis,id};
    pack->recordings.push_back(r);
    auto out=std::make_shared<Table>();
    const Supply s{pack,&pack->recordings[0]};
    out->events[event]=s;
    out->voices[voice]=s;
    return out;
}
}
int main() {
    Lines l;
    const auto plan=[&](int current,std::vector<Choice> speakers,std::shared_ptr<const Table> t={}) {
        l.plan({int8_t(current),std::move(speakers),{false,false,true,true},std::move(t)});
    };
    // Nobody speaks another language: nothing is looked at.
    plan(Chinese,{});
    CHECK(!l.active() && !l.before(1,"chr_a") && !l.bank(1) && l.languages()==(std::vector<int>{Japanese,Korean}));
    plan(Chinese,{{"chr_a",Japanese}});
    // It may be in memory since before.
    CHECK(l.active() && l.before(1,"chr_a") && l.bank(1)==(Reading{Japanese,0}));
    l.opened(1,{Japanese,0},true);
    CHECK(!l.before(1,"chr_a") && l.counts()==(Lines::Counts{1,0}));
    // Others stay, and an event nobody has played is none of ours.
    CHECK(!l.before(2,"chr_b") && l.bank(2)==(Reading{Chinese,0}) && !l.bank(3));
    l.opened(2,{Chinese,0},false);
    l.sound(1,{Japanese,0},Japanese,100,9001);
    l.sound(2,{Chinese,0},Chinese,200,9002);
    CHECK(l.language(9001)==Japanese && l.language(9002)==-1);

    // To another language, then to everybody's.
    plan(Chinese,{{"chr_a",Korean}});
    CHECK(l.before(1,"chr_a") && l.bank(1)==(Reading{Korean,0}));
    // It stays in memory while it is played, so it is still wrong.
    CHECK(l.before(1,"chr_a"));
    l.opened(1,{Korean,0},true);
    CHECK(!l.before(1,"chr_a"));
    plan(Chinese,{});
    CHECK(l.active() && l.outdated()==std::vector<uint32_t>{1} && l.before(1,"chr_a") && l.bank(1)==(Reading{Chinese,0}));
    // Once the game let go of it there is nothing left to do.
    l.dropped(1);
    CHECK(!l.active() && l.outdated().empty() && !l.bank(1));
    // It may have been read again meanwhile.
    plan(Chinese,{{"chr_a",Korean}});
    CHECK(l.before(1,"chr_a"));
    l.opened(1,{Korean,0},true);
    CHECK(l.outdated().empty());
    plan(Chinese,{});
    l.opened(1,{Chinese,0},false);
    plan(Chinese,{});
    CHECK(!l.active() && !l.before(1,"chr_a"));
    // The player changes the language. The game has dropped everything.
    plan(Japanese,{{"chr_b",Chinese}});
    CHECK(l.before(2,"chr_b") && l.bank(2)==(Reading{Chinese,0}) && !l.before(1,"chr_a") && l.bank(1)==(Reading{Japanese,0}));
    l.opened(1,{Japanese,0},false);
    l.sound(1,{Japanese,0},Japanese,100,9001);
    CHECK(l.language(9001)==-1 && !l.before(1,"chr_a"));

    // A package has one of the lines.
    const auto first=table(1,500),second=table(1,501);
    plan(Japanese,{},first);
    CHECK(l.active() && l.seconds(5)==2.5f && !l.seconds(6) && l.before(1,"chr_a") && l.bank(1)==(Reading{Japanese,500}) && !l.recording(500));
    l.opened(1,{Japanese,500},false);
    CHECK(l.recording(500).recording->id==500 && !l.before(1,"chr_a"));
    // Also before the line is played for the first time.
    plan(Japanese,{},table(77,600));
    CHECK(l.bank(77)==(Reading{Japanese,600}) && l.before(1,"chr_a"));
    // Another event with the same sound takes it over.
    plan(Japanese,{},second);
    l.before(1,"chr_a");
    l.opened(1,{Japanese,501},false);
    l.sound(1,{Japanese,501},Japanese,100,0);
    l.before(4,"chr_a");
    l.opened(4,{Japanese,0},false);
    CHECK(!l.before(1,"chr_a") && !l.before(4,"chr_a"));
    l.sound(4,{Japanese,0},Japanese,100,9001);
    CHECK(l.before(1,"chr_a") && !l.before(4,"chr_a"));
    l.opened(1,{Japanese,501},false);
    l.sound(1,{Japanese,501},Japanese,100,0);
    CHECK(!l.before(1,"chr_a") && l.before(4,"chr_a"));
    // A recording that cannot be used leaves the line alone until the
    // packages are read again.
    l.refuse(501,"why");
    CHECK(l.refusals()==std::vector<std::string>{"why"} && !l.seconds(5) && l.bank(1)==(Reading{Japanese,0}) && l.before(1,"chr_a"));
    plan(Japanese,{},second);
    CHECK(l.refusals().size()==1);
    plan(Japanese,{},first);
    CHECK(l.refusals().empty() && l.bank(1)==(Reading{Japanese,500}));
    // Files of the time before are still found.
    CHECK(l.recording(501));
    std::cout<<"voice line checks passed\n";
}
