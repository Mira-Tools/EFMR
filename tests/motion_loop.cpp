#include "motion/loop.h"
#include <array>
#include <cmath>
#include <iostream>

using namespace ef;
using namespace ef::motion;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

namespace {
constexpr float tau=2*camera::pi;
float length(Vec3 v) {return std::sqrt(camera::dot(v,v));}
float angle(Quat a,Quat b) {return length(turn_of(a*Quat{-b.x,-b.y,-b.z,b.w}))*180/camera::pi;}
// A body of a hip, two thighs and two calves, parents first. It sinks in the
// beginning, sways with a period of one second and rises towards the end.
constexpr std::array parents{-1,0,0,1,2};
std::array<Transform,5> body(float t) {
    const float settling=std::exp(-t*6),rising=t>2.5f?(t-2.5f)*.8f:0,s=std::sin(t*tau),c=std::cos(t*tau);
    std::array<Transform,5> p;
    p[0]={{0,.9f-.3f*settling+.04f*s+rising,.02f*c},camera::euler(20+4*c-30*rising,0,0)};
    p[1]={{-.1f,0,0},camera::euler(-40+6*s-60*settling,0,0)};
    p[2]={{.1f,0,0},camera::euler(-30-6*s+40*settling,0,0)};
    p[3]={{0,-.45f,0},camera::euler(50+5*c,0,0)};
    p[4]={{0,-.45f,0},camera::euler(60-5*c,0,0)};
    return p;
}
}
int main() {
    for (const auto q:{camera::euler(10,20,30),camera::euler(0,179,0),camera::euler(-80,-170,45),Quat{0,0,0,1}})
        CHECK(angle(turned(turn_of(q)),q)<.02f);

    // Tracks join late, keep their last pose and hold still at both ends.
    Take take;
    std::array<Transform,1> one{};
    std::array<Transform,1> out{};
    const auto first=take.add(1);
    take.frame(1);
    one[0].position={1,0,0};
    take.put(first,one);
    const auto late=take.add(1);
    take.put(late,one);
    CHECK(!take.reached(late,0) && take.size()==1);
    take.frame(2);
    one[0].position={3,0,0};
    one[0].rotation=camera::euler(0,90,0);
    take.put(first,one);
    take.put(late,one);
    take.frame(3);
    take.sample(first,1.5f,out);
    CHECK(std::abs(out[0].position.x-2)<1e-5f && std::abs(angle(out[0].rotation,{0,0,0,1})-45)<.1f);
    for (const float t:{-1.f,1.f}) {take.sample(first,t,out);CHECK(out[0].position.x==1);}
    for (const float t:{2.5f,3.f,9.f}) {take.sample(first,t,out);CHECK(out[0].position.x==3);}
    take.sample(late,0,out);
    CHECK(out[0].position.x==3 && take.since(late)==2 && take.since(first)==1 && take.at(late,1)[0].position.x==3);

    // The loop is found in the steady part, at any frame rate.
    const std::array joints{0,1,2,3,4};
    for (const float rate:{30.f,60.f,144.f}) {
        Take dash;
        dash.add(parents.size());
        for (int f=0;f<=int(3*rate);++f) {
            dash.frame(float(f)/rate);
            dash.put(0,body(float(f)/rate));
        }
        const LoopFinder finder(dash,0,parents,joints);
        const auto loop=finder.best(.3f,2.9f,.45f);
        CHECK(loop && loop->start>.45f && loop->end<2.56f && loop->gap<.01f);
        const float periods=loop->end-loop->start;
        CHECK(std::abs(periods-std::round(periods))<.04f && periods>.9f);
        // A cut that has to be made now goes back by whole periods too.
        const auto back=finder.back(2,.3f,1.9f);
        CHECK(back && std::abs(back->start-1)<.04f && std::abs(back->end-2)<.02f && back->gap<.01f);
        CHECK(!finder.best(1,1.3f,.45f) && !finder.back(.2f,.3f,.3f));
    }

    // Across a cut between unlike poses nothing jumps, neither the pose nor
    // its speed, and after the time only the new motion is left.
    for (const float dt:{1/30.f,1/60.f,1/144.f}) {
        const float from=2.4f,to=.9f,seconds=.3f;
        auto before=body(from-dt),shown=body(from),next=body(to),nextBefore=body(to-dt);
        shown[0].position.y+=.12f;
        before[0].position.y+=.12f;
        for (auto *p:{&shown,&before}) (*p)[1].rotation=camera::normalize(camera::euler(25,10,0)*(*p)[1].rotation);
        Seam seam;
        seam.begin(shown,before,dt,next,nextBefore,dt,seconds);
        CHECK(seam.active());
        auto last=shown,older=before;
        float most=0;
        for (int f=1;float(f)*dt<seconds+3*dt;++f) {
            auto now=body(to+float(f)*dt);
            const auto own=now;
            seam.step(dt);
            seam.apply(now);
            for (size_t i=0;i<now.size();++i) {
                // The change of speed from frame to frame, per second.
                const auto v=(now[i].position-last[i].position)*(1/dt),w=(last[i].position-older[i].position)*(1/dt);
                CHECK(length(v-w)<30*dt);
                most=std::max(most,angle(now[i].rotation,last[i].rotation)/dt);
            }
            if (float(f)*dt>=seconds) CHECK(!seam.active() && length(now[0].position-own[0].position)<1e-5f && angle(now[1].rotation,own[1].rotation)<.02f);
            older=last;
            last=now;
        }
        // 27 degrees in .3 s, and the sway of the motion itself.
        CHECK(most<270);
    }
    // No time at all is a plain cut.
    Seam none;
    const auto p=body(1);
    none.begin(p,p,.01f,p,p,.01f,0);
    CHECK(!none.active());
}
