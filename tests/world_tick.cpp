#include "game/world_tick.h"
#include <string>

namespace {
using namespace ef::world;
std::string calls;
int self;
const int method=0;
bool same(void *s,float dt) {return s==&self && dt==0.25f;}
void original(void *s,float dt,const void *m) {calls+=same(s,dt) && m==&method?'g':'?';}
void camera(void *s,float dt) {calls+=same(s,dt)?'c':'?';}
void squad(void *s,float dt) {calls+=same(s,dt)?'s':'?';}
// Listeners of a frame the game did not tick.
void nodes(void *s,float dt) {calls+=same(s,dt)?'n':!s && !dt?'N':'?';}
const Dispatch *looped{};
bool ticking{};
void update(void *s,const void *m) {
    calls+=s==&self && m==&method?'u':'?';
    if (ticking) looped->run(&self,0.25f,&method);
}
std::string frame(const Dispatch &d,bool ticks) {
    calls.clear();
    looped=&d;
    ticking=ticks;
    d.frame(&self,&method);
    return calls;
}
std::string run(const Dispatch &d) {
    calls.clear();
    d.run(&self,0.25f,&method);
    return calls;
}
}

int main() {
    Dispatch d;
    d.original=&original;
    // The game's own tick alone, as before any module listens.
    if (run(d)!="g") return 1;
    // A listener runs after the game's tick, with its arguments.
    d.listeners[Squad]=&squad;
    if (run(d)!="gs") return 2;
    // The free camera runs first, whichever module registered first.
    d.listeners[Camera]=&camera;
    if (run(d)!="gcs") return 3;
    d.listeners[Squad]=nullptr;
    if (run(d)!="gc") return 4;
    // Once per call.
    calls.clear();
    d.run(&self,0.25f,&method);
    d.run(&self,0.25f,&method);
    if (calls!="gcgc") return 5;
    // The late update encloses the tick. While the game is paused, only the
    // slots that asked for it run, once.
    d.update=&update;
    d.listeners[Nodes]=&nodes;
    if (frame(d,true)!="ugcn" || frame(d,false)!="u") return 6;
    d.paused[Nodes]=true;
    if (frame(d,true)!="ugcn" || frame(d,false)!="uN") return 7;
    return 0;
}
