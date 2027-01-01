#include "game/login_settings.h"
#include "game/login_stage.h"
#include <cmath>
#include <fstream>
#include <iostream>

using namespace ef;
using namespace ef::login;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)
namespace {
bool near(float a,float b,float by=1e-3f) {return std::abs(a-b)<=by;}
Quat turned(float degrees) {return camera::axis_angle({0,0,1},degrees);}
}

int main() {
    const auto good=parse_settings("\xef\xbb\xbf; note\r\n[Login]\r\nenabled = on ; a note\r\ncharacter = chr_0003_Endminf\r\nmotion = A_actor_x_idle ; another\r\n");
    CHECK(good.valid && good.active() && good.character=="chr_0003_Endminf" && good.motion=="A_actor_x_idle");
    const auto empty=parse_settings("[login]\ncharacter=\nmotion=\n");
    CHECK(empty.valid && empty.active() && empty.character.empty() && empty.motion.empty());
    CHECK(parse_settings("[login]\nmotion =                    ; nothing\n").motion.empty());
    CHECK(!parse_settings("[login]\nenabled=OFF\ncharacter=a\n").active() && !Settings{}.active());
    for (const char *bad:{"","character=a\n","[voices]\n","[login]\n[login]\n","[login]\ncharacter\n","[login]\nenabled=yes\n",
                          "[login]\ncharacter=a\ncharacter=b\n","[login]\nlogo=a\n","[login]\ncharacter=a b\n","[login]\ncharacter=..\\a\n",
                          "[login]\ncharacter=\xe4\xb8\xad\n"}) CHECK(!parse_settings(bad).valid);
    CHECK(!parse_settings("[login]\ncharacter="+std::string(200,'a')).valid && !parse_settings(std::string(9000,'\n')).valid);
    const auto root=fs::absolute("login-case");
    fs::remove_all(root); // created by this test only
    fs::create_directories(root);
    CHECK(read_settings(root,good)==Settings{});
    std::ofstream(root/"efmr-login.ini")<<"[login]\ncharacter=chr_b\n";
    CHECK(read_settings(root,good).character=="chr_b");
    std::ofstream(root/"efmr-login.ini")<<"[login]\ncharacter\n";
    const auto kept=read_settings(root,good);
    CHECK(!kept.valid && kept.character==good.character);

    // An idle motion of the whole body, whatever else the controller holds.
    const auto pick=[](std::vector<Clip> clips)->std::string {
        const int i=standing(clips);
        return i<0?"":clips[size_t(i)].name;
    };
    const auto clip=[](const char *name,bool loops=true,float length=4,bool human=false) {return Clip{name,length,loops,human};};
    CHECK(pick({})=="" && pick({clip("A_actor_x_run_loop"),clip("A_actor_x_attack_01")})=="");
    CHECK(pick({clip("A_actor_x_fight_idle_loop"),clip("A_actor_x_idle_loop"),clip("A_actor_x_idle_sp_01",false),clip("A_actor_x_idle_additive"),
                clip("A_actor_x_sit_idle_loop"),clip("A_actor_x_idle_to_run"),clip("A_actor_x_water_idle")})=="A_actor_x_idle_loop");
    CHECK(pick({clip("A_actor_x_idle_sp_02",false),clip("A_actor_x_idle_sp_01",false)})=="A_actor_x_idle_sp_01");
    CHECK(pick({clip("A_actor_x_fightIdle"),clip("A_actor_x_walk")})=="A_actor_x_fightIdle");
    CHECK(pick({clip("A_actor_x_RelaxIdle"),clip("A_actor_x_idle_weapon")})=="A_actor_x_RelaxIdle");
    // What is made for an avatar or too short to be a motion cannot be seen.
    CHECK(pick({clip("A_actor_x_idle",true,4,true),clip("A_actor_x_idle",true,0)})=="" && pick({clip("A_actor_x_stand_loop")})=="A_actor_x_stand_loop");
    // The name of a character decides nothing, nor does the order.
    CHECK(pick({clip("A_actor_idle_run"),clip("A_actor_run_idle")})=="A_actor_run_idle");
    CHECK(pick({clip("A_actor_x_idle_b"),clip("A_actor_x_idle_a")})=="A_actor_x_idle_a" && pick({clip("A_actor_x_idle_a"),clip("A_actor_x_idle_b")})=="A_actor_x_idle_a");
    const std::vector<Clip> two{clip("A_one"),clip("a_Two")};
    CHECK(named(two,"A_TWO")==1 && named(two,"two")==-1 && named(two,"")==-1);

    // A pose is there once the limbs turned and the arms are down.
    Limbs rest,pose;
    rest.turns=pose.turns={turned(0),turned(0),turned(0),turned(0)};
    rest.arms=pose.arms=true;
    rest.shoulder=pose.shoulder={Vec3{-.2f,1.4f,0},Vec3{.2f,1.4f,0}};
    rest.hand=pose.hand={Vec3{-.8f,1.4f,0},Vec3{.8f,1.4f,0}};
    CHECK(!posed(rest,rest) && !posed(rest,{}));
    pose.hand={Vec3{-.3f,.8f,0},Vec3{.3f,.8f,0}};
    CHECK(!posed(rest,pose)); // moved by something else than the motion
    pose.turns[0]=turned(1);
    CHECK(!posed(rest,pose));
    pose.turns[0]=turned(70);
    CHECK(posed(rest,pose));
    pose.hand=rest.hand;
    CHECK(!posed(rest,pose)); // the built pose with turned legs
    pose.hand[0]={-.3f,.8f,0};
    CHECK(posed(rest,pose));
    pose.arms=false;
    pose.hand=rest.hand;
    CHECK(posed(rest,pose));

    // Somebody sits half a metre above the ground and looks to the right.
    Body body;
    body.root={10,2,5};
    body.yaw=30;
    auto spot=place_of(body);
    CHECK(near(spot.at.x,10) && near(spot.at.y,2) && near(spot.yaw,30));
    body.pelvis=Vec3{10.5f,2.5f,5};
    CHECK(near(place_of(body).at.x,10.5f) && near(place_of(body).at.y,2));
    body.thigh={Vec3{10.5f,2.5f,5.1f},Vec3{10.5f,2.5f,4.9f}};
    body.foot={Vec3{10.9f,2.1f,5.1f},Vec3{11.1f,2.1f,4.9f}};
    body.toe={Vec3{11,2.03f,5.1f},Vec3{11.2f,2.03f,4.9f}};
    spot=place_of(body);
    CHECK(near(spot.at.x,11) && near(spot.at.y,2) && near(spot.at.z,5) && near(spot.yaw,90));
    // The origin of the actor is not on the ground.
    for (auto *pair:{&body.foot,&body.toe}) for (auto &p:*pair) p->y+=1;
    CHECK(near(place_of(body).at.y,3.01f));

    // Breathing and steps are not followed, a walk is.
    Follower f;
    auto at=f.step({{1,0,0},170},.016f);
    CHECK(near(at.position.x,1) && near(camera::angles(at.rotation).yaw,170));
    for (int i=0;i<300;++i) at=f.step({{1+.04f*std::sin(i*.1f),0,0},170+5*std::sin(i*.1f)},.016f);
    CHECK(near(at.position.x,1) && near(camera::angles(at.rotation).yaw,170));
    float most=0,last=at.position.x;
    for (int i=0;i<300;++i) {
        at=f.step({{3,.5f,-1},-170},.016f);
        most=std::max(most,std::abs(at.position.x-last));
        last=at.position.x;
    }
    CHECK(near(at.position.x,3,.02f) && near(at.position.y,.5f,.02f) && near(at.position.z,-1,.02f) && most<.1f);
    CHECK(std::abs(camera::wrap(camera::angles(at.rotation).yaw+170))<1.5f);
    f.reset();
    CHECK(near(f.step({{7,0,0},0},5).position.x,7));
    std::cout<<"login rule checks passed\n";
}
