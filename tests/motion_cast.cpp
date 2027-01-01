#include "motion/cast.h"
#include <cmath>
#include <iostream>

using namespace ef::motion;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

int main() {
    using Names=std::array<std::string,maxCast>;
    const std::vector<std::string> squad{"chr_a_postmodel","chr_b_postmodel","chr_c_postmodel"};
    std::vector<std::string> left;
    const auto cast=[&](size_t parts,const Names &names,bool shared=false,bool standIns=true) {
        left.clear();
        return choose_cast(parts,names,squad,shared,standIns,left);
    };
    CHECK(prefab_of("chr_x")=="chr_x_postmodel" && prefab_of("CHR_X_PostModel")=="CHR_X_PostModel");

    // Without names as before: a solo is the leader's, a formation takes the
    // squad by slot, and everyone joins a shared solo.
    CHECK(cast(1,{}).size()==1 && cast(0,{"","chr_x"}).size()==1);
    auto roles=cast(3,{});
    CHECK(roles.size()==3 && roles[1].number==2 && roles[1].part==1 && roles[1].member==0 && roles[2].part==2 && roles[2].member==1 && !roles[2].beside);
    roles=cast(1,{},true);
    CHECK(roles.size()==4 && roles[3].number==4 && !roles[3].part && roles[3].member==2 && roles[3].standIn.empty());

    // A named member keeps its number, whoever else fills the gaps.
    roles=cast(3,{"","","CHR_A"});
    CHECK(roles.size()==3 && roles[2].number==3 && roles[2].member==0 && roles[1].member==1);
    // Someone from outside takes a part of the formation in its place.
    roles=cast(2,{"","chr_x"});
    CHECK(roles.size()==2 && roles[1].member==-1 && roles[1].standIn=="chr_x_postmodel" && roles[1].part==1 && !roles[1].beside);
    // Beyond the parts they repeat and stand aside. The same name twice is the
    // member once and a second copy.
    roles=cast(2,{"","","chr_b","chr_b"});
    CHECK(roles.size()==4 && roles[1].member==0 && roles[2].member==1 && roles[2].part==0 && roles[2].beside && roles[3].standIn=="chr_b_postmodel" && roles[3].part==1);
    // In a solo members stay on their own spots, others stand in the row.
    roles=cast(1,{"","chr_x","chr_c"});
    CHECK(roles.size()==3 && roles[1].beside && !roles[2].beside && roles[2].member==2);
    // Only so many can come, and none when they are switched off.
    roles=cast(1,{"","k2","k3","k4","k5","k6","chr_a"});
    CHECK(roles.size()==6 && left==std::vector<std::string>{"k6"} && roles[5].number==7 && roles[5].member==0);
    roles=cast(2,{"","k2","chr_a"},false,false);
    CHECK(roles.size()==3 && left==std::vector<std::string>{"k2"} && roles[1].member==1 && roles[2].member==0);

    CHECK(beside(0).x==1.2f && beside(1).x==-1.2f && beside(2).x==2.4f && beside(3).x==-2.4f);
    // A free place stays, a taken one moves off by no more than it has to.
    const std::vector<Vec3> others{{0,5,0},{1.75f,0,0}};
    const auto distance=[](Vec3 a,Vec3 b) {return std::hypot(a.x-b.x,a.z-b.z);};
    CHECK(clear_of({5,1,5},others).x==5);
    const auto moved=clear_of({0,1,0},others);
    CHECK(moved.y==1 && distance(moved,others[0])>apart*.999f && distance(moved,others[1])>apart*.999f && distance(moved,{0,0,0})<apart*1.6f);
    std::cout<<"motion cast checks passed\n";
}
