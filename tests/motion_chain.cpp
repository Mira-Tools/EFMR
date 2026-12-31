#include "motion/chain.h"
#include <cmath>
#include <iostream>

using namespace ef::motion;
using namespace ef::camera;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

namespace {
constexpr float deg=180/pi;
Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
Vec3 unit(Vec3 v) {return v*(1/std::sqrt(dot(v,v)));}
float angle(Quat a,Quat b) {return 2*std::acos(std::min(1.f,std::abs(dot(a,b))))*deg;}
float angle(Vec3 a,Vec3 b) {return std::acos(std::clamp(dot(unit(a),unit(b)),-1.f,1.f))*deg;}

// Hips, legs, twelve strands of four bones below one helper bone, and a tail.
// No two bones share their axes.
struct Body {
    std::vector<GameBone> bones;
    int thigh[2]{},calf[2]{},foot[2]{},pelvis{};
    static constexpr int count=12,joints=4;
    int add(std::string name,int parent,Vec3 at) {
        const float n=float(bones.size());
        bones.push_back({std::move(name),parent,at,euler(17*n,-31*n,53*n)});
        return int(bones.size())-1;
    }
    Body() {
        const int root=add("Root",-1,{0,0,0});
        pelvis=add("Bip001 Pelvis",root,{0,.94f,0});
        const int spine=add("Bip001_Spine",pelvis,{0,1.02f,0});
        add("Bip001_Spine1",spine,{0,1.15f,0});
        for (int side=0;side<2;++side) {
            const float s=side?1.f:-1.f;
            const std::string g=side?"Bip001_R":"Bip001_L";
            thigh[side]=add(g+"_Thigh",pelvis,{.085f*s,.88f,0});
            calf[side]=add(g+"_Calf",thigh[side],{.085f*s,.48f,.01f});
            foot[side]=add(g+"_Foot",calf[side],{.085f*s,.1f,-.02f});
        }
        const int top=add("Skirt_Root",pelvis,{0,.96f,0});
        for (int i=0;i<count;++i) {
            const float a=float(i)*2*pi/count;
            int parent=top;
            for (int k=0;k<joints;++k) {
                // An oval that widens towards the hem and touches the legs.
                const float wide=.15f+.03f*float(k),deep=.11f+.03f*float(k);
                parent=add("Skirt_"+std::to_string(i)+"_"+std::to_string(k),parent,{std::sin(a)*wide,.95f-.13f*float(k),std::cos(a)*deep});
            }
        }
        int tail=pelvis;
        for (int k=0;k<4;++k) tail=add("Tail"+std::to_string(k),tail,{0,.95f-.1f*float(k),-.12f-.02f*float(k)});
    }
    std::vector<Vec3> position;
    std::vector<Quat> rotation;
    // Every bone rests on its parent, turned about its own place by `turn`.
    void pose(const std::vector<std::pair<int,Quat>> &turns) {
        position.resize(bones.size());rotation.resize(bones.size());
        for (size_t i=0;i<bones.size();++i) {
            const auto &b=bones[i];
            position[i]=b.position;rotation[i]=b.rotation;
            if (b.parent>=0) {
                const auto p=size_t(b.parent);
                const auto carried=rotation[p]*inverse(bones[p].rotation);
                position[i]=position[p]+rotate(carried,b.position-bones[p].position);
                rotation[i]=normalize(carried*b.rotation);
            }
            for (const auto &[bone,turn]:turns) if (bone==int(i)) rotation[i]=normalize(turn*rotation[i]);
        }
    }
};
}

int main() {
    Body body;
    const auto strands=Skirt::find(body.bones);
    CHECK(strands.size()==Body::count);
    for (const auto &s:strands) CHECK(s.size()==Body::joints && body.bones[size_t(s[0])].name.starts_with("Skirt"));
    const std::string names[]={"tail"};
    const auto tail=Skirt::find(body.bones,names);
    CHECK(tail.size()==1 && tail[0].size()==4);
    {
        // A few strands on one side are not a skirt.
        auto few=body.bones;
        for (auto &b:few) if (b.name.starts_with("Skirt_") && b.name!="Skirt_Root" && b.name[6]!='1') b.name="Bip001_Spine9";
        CHECK(Skirt::find(few).empty());
    }
    CHECK(body_part("bip001lthigh") && body_part("bip001spine1") && body_part("rforetwist1") && !body_part("bip001skirtf01") && !body_part("skirtl01"));

    const SkirtSettings settings;
    constexpr float dt=1/60.f;
    const Vec3 down{0,-1,0};
    std::vector<Placement> out,before;
    // Standing changes nothing, although the clothes overlap the legs.
    {
        Skirt skirt(body.bones,strands);
        CHECK(skirt.strands()==Body::count);
        body.pose({});
        for (int i=0;i<30;++i) {
            out.clear();
            skirt.solve(body.position,body.rotation,down,dt,settings,out);
        }
        CHECK(out.size()==1+Body::count*Body::joints);
        for (const auto &q:out) {
            const auto &b=body.bones[size_t(q.bone)];
            const auto &p=body.bones[size_t(b.parent)];
            CHECK(angle(q.rotation,normalize(inverse(p.rotation)*b.rotation))<.1f && q.move);
            const auto d=rotate(p.rotation,q.position)-(b.position-p.position);
            CHECK(dot(d,d)<1e-8f);
        }
    }
    const auto turned=[&](std::initializer_list<std::pair<int,Quat>> turns) {body.pose(turns);};
    const Vec3 side{1,0,0};
    // A negative turn about +X raises a leg that hangs along -Y to the front.
    CHECK(rotate(axis_angle(side,-90),{0,-1,0}).z>.99f);

    // Kicks, high knees, squats and a leg to the side, back and forth twice
    // a second. Nothing may show through and nothing may jump.
    float deepest=0,fastest=0;
    for (int move=0;move<5;++move) {
        float most=0;
        Skirt skirt(body.bones,strands);
        before.clear();
        for (int n=0;n<240;++n) {
            const float swing=(1-std::cos(float(n)*dt*2*pi))*.5f;
            const auto front=axis_angle(side,-100*swing);
            if (move==0) turned({{body.thigh[0],front}});
            if (move==1) turned({{body.thigh[0],front},{body.calf[0],axis_angle(side,110*swing)}});
            if (move==2) turned({{body.thigh[0],front},{body.thigh[1],front},{body.calf[0],axis_angle(side,120*swing)},{body.calf[1],axis_angle(side,120*swing)}});
            if (move==3) turned({{body.thigh[1],axis_angle({0,0,1},85*swing)}});
            if (move==4) turned({{body.thigh[0],axis_angle(side,55*swing)},{body.calf[0],axis_angle(side,70*swing)}});
            out.clear();
            skirt.solve(body.position,body.rotation,down,dt,settings,out);
            most=std::max(most,skirt.depth());deepest=std::max(deepest,most);
            for (size_t i=0;i<before.size();++i) {
                const float step=angle(before[i].rotation,out[i].rotation);
                if (step>fastest) fastest=step;
            }
            before=out;
        }
        std::cout<<"move "<<move<<" depth "<<most*1000<<" mm, fastest "<<fastest<<" deg/frame\n";
    }
    CHECK(deepest<.004f);
    CHECK(fastest<14);

    // The push alone is enough, also when nothing prepares for the leg.
    {
        Skirt skirt(body.bones,strands);
        SkirtSettings off;
        off.follow=0;off.gravity=0;
        turned({{body.thigh[0],axis_angle(side,-90)}});
        out.clear();
        skirt.solve(body.position,body.rotation,down,dt,off,out);
        CHECK(skirt.depth()<.004f);
    }

    // Leaning drops the strands towards the ground. Rolling all the way over
    // turns none of them around, whichever way the body comes from.
    for (const auto axis:{Vec3{1,0,0},Vec3{0,0,1},unit({1,0,1})}) {
        Skirt skirt(body.bones,strands);
        before.clear();
        float step=0,far=0;
        for (int n=0;n<=360;++n) {
            const auto roll=axis_angle(axis,float(n));
            turned({{body.pelvis,roll}});
            out.clear();
            skirt.solve(body.position,body.rotation,down,dt,settings,out);
            for (size_t i=0;i<before.size();++i) step=std::max(step,angle(before[i].rotation,out[i].rotation));
            before=out;
            for (const auto &q:out) {
                const auto &b=body.bones[size_t(q.bone)];
                far=std::max(far,angle(q.rotation,normalize(inverse(body.bones[size_t(b.parent)].rotation)*b.rotation)));
            }
        }
        std::cout<<"roll step "<<step<<" far "<<far<<"\n";
        CHECK(step<3 && far<40);
        // Back on its feet it hangs as it was made.
        turned({});
        for (int n=0;n<120;++n) {out.clear();skirt.solve(body.position,body.rotation,down,dt,settings,out);}
        for (const auto &q:out) {
            const auto &b=body.bones[size_t(q.bone)];
            CHECK(angle(q.rotation,normalize(inverse(body.bones[size_t(b.parent)].rotation)*b.rotation))<.5f);
        }
    }
    {
        Skirt skirt(body.bones,strands);
        turned({{body.pelvis,axis_angle(side,60)}});
        out.clear();
        skirt.solve(body.position,body.rotation,down,dt,settings,out);
        const auto carried=axis_angle(side,60);
        // The first bone of the strand at the back, before and after.
        const auto &s=strands[Body::count/2];
        const auto &b=body.bones[size_t(s[0])];
        const auto rest=body.bones[size_t(s[1])].position-b.position;
        for (const auto &q:out) if (q.bone==s[0]) {
            const auto now=normalize(carried*body.bones[size_t(b.parent)].rotation*q.rotation*inverse(b.rotation));
            CHECK(angle(rotate(now,rest),down)<angle(rotate(carried,rest),down)-5);
        }
    }
    // Frame rates agree about where a pose settles.
    {
        std::vector<Placement> slow,fast;
        for (const int rate:{30,144}) {
            Skirt skirt(body.bones,strands);
            auto &to=rate==30?slow:fast;
            for (int n=0;n<rate;++n) {
                turned({{body.thigh[0],axis_angle(side,-70*std::min(1.f,2*float(n)/float(rate)))}});
                to.clear();
                skirt.solve(body.position,body.rotation,down,1.f/float(rate),settings,to);
            }
        }
        for (size_t i=0;i<slow.size();++i) CHECK(angle(slow[i].rotation,fast[i].rotation)<1);
    }
    std::cout<<"motion chain checks passed\n";
}
