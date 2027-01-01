#include "login_stage.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

namespace ef::login {
namespace {
char folded(char c) {return c>='A' && c<='Z'?char(c+32):c;}
bool letter(char c) {return (c>='a' && c<='z') || (c>='A' && c<='Z');}
bool digit(char c) {return c>='0' && c<='9';}
// "A_actor_example_relaxIdle_01" has the words relax, idle and 01. The first
// three parts name the kind of file and the character.
std::vector<std::string> words(std::string_view name) {
    std::vector<std::string> out;
    for (size_t i=0;i<name.size();) {
        const char c=name[i];
        if (!letter(c) && !digit(c)) {++i;continue;}
        std::string word;
        const bool number=digit(c);
        for (;i<name.size() && (number?digit(name[i]):letter(name[i]));++i) {
            const bool upper=name[i]>='A' && name[i]<='Z';
            if (!word.empty() && upper && !(name[i-1]>='A' && name[i-1]<='Z')) break;
            word+=folded(name[i]);
        }
        out.push_back(std::move(word));
    }
    if (out.size()>3 && out[0]=="a" && out[1]=="actor") out.erase(out.begin(),out.begin()+3);
    return out;
}
// Not the whole body, not on both feet, or on the way from one pose to
// another.
constexpr std::string_view unfit[]={
    "add","additive","mask","upper","lower","body","face","facial","emotion","eye","mouth","hand","finger","arm","head","prop",
    "hit","hurt","behit","dead","die","death","down","stun","freeze","attack","atk","skill","ultimate","ult","combo","parry","dodge",
    "dash","sprint","run","walk","jump","fall","land","float","swim","water","wade","climb","ladder","rope","pole","fly","glide",
    "sit","sitting","lie","lying","lay","sleep","kneel","kneeldown","crouch","squat","lean","ride","vehicle","raft","bomb","hold",
    "carry","throw","push","pull","dialog","talk","start","begin","enter","end","exit","in","out","to","turn","pivot","left","right",
    "l","r","stop","brake","slope","blend","pose","lookat","aim"};
constexpr std::string_view plain[]={"normal","relax","relaxed","default","base","common"};
constexpr std::string_view armed[]={"fight","battle","combat","weapon","wpn"};
constexpr std::string_view brief[]={"sp","special","show","tail","bored","random"};
template<size_t N> bool any(const std::string_view (&list)[N],std::string_view word) {
    return std::find(std::begin(list),std::end(list),word)!=std::end(list);
}
int rate(const Clip &clip) {
    if (clip.human || !(clip.length>=.5f)) return 0;
    int score=0;
    for (const auto &w:words(clip.name)) {
        if (any(unfit,w)) return 0;
        if (w=="idle") score+=200;
        else if (w=="stand" || w=="standing") score+=150;
        else if (w=="loop") score+=10;
        else if (any(plain,w)) score+=20;
        else if (any(armed,w)) score-=60;
        else if (any(brief,w)) score-=50;
        else if (digit(w.front())) score-=std::min(std::atoi(w.substr(0,3).c_str()),9);
        else score-=12;
    }
    // Only the words above make it an idle motion.
    return score<100?0:score+(clip.loops?40:0);
}
Vec3 normal(Vec3 v) {
    const float n=std::sqrt(camera::dot(v,v));
    return n>1e-5f?v*(1/n):Vec3{};
}
float share(float seconds,float tau) {return 1-std::exp(-seconds/tau);}
}

int standing(std::span<const Clip> clips) {
    int best=-1,most=0;
    for (size_t i=0;i<clips.size();++i) {
        const int score=rate(clips[i]);
        if (score<=0 || score<most) continue;
        // The same rating does not depend on the order of the list.
        if (score==most && clips[i].name>=clips[size_t(best)].name) continue;
        best=int(i);
        most=score;
    }
    return best;
}
int named(std::span<const Clip> clips,std::string_view name) {
    if (!name.empty()) for (size_t i=0;i<clips.size();++i)
        if (std::equal(clips[i].name.begin(),clips[i].name.end(),name.begin(),name.end(),[](char a,char b) {return folded(a)==folded(b);})) return int(i);
    return -1;
}

bool posed(const Limbs &built,const Limbs &now) {
    constexpr float least=.99985f; // the cosine of half of two degrees
    bool turned{};
    for (size_t i=0;i<std::min(built.turns.size(),now.turns.size());++i)
        turned|=std::abs(camera::dot(camera::normalize(built.turns[i]),camera::normalize(now.turns[i])))<least;
    if (!turned) return false;
    if (!now.arms) return true;
    const auto left=normal(now.hand[0]-now.shoulder[0]),right=normal(now.hand[1]-now.shoulder[1]);
    return std::abs(left.y)>.5f || std::abs(right.y)>.5f || camera::dot(left,right)>-.85f;
}

Spot place_of(const Body &b) {
    Spot out{b.root,b.yaw};
    if (b.foot[0] && b.foot[1]) out.at=(*b.foot[0]+*b.foot[1])*.5f;
    else if (b.pelvis) out.at=*b.pelvis;
    // The scene is built on the actor's own origin. Only feet that are far
    // from it say otherwise.
    float low=INFINITY;
    for (const auto &p:b.foot) if (p) low=std::min(low,p->y-.08f);
    for (const auto &p:b.toe) if (p) low=std::min(low,p->y-.02f);
    out.at.y=std::isfinite(low) && (low<b.root.y-.15f || low>b.root.y+.3f)?low:b.root.y;
    if (b.thigh[0] && b.thigh[1]) {
        auto across=*b.thigh[1]-*b.thigh[0];
        across.y=0;
        if (camera::dot(across,across)>4e-4f) {
            const auto ahead=camera::cross(across,{0,1,0});
            out.yaw=std::atan2(ahead.x,ahead.z)*180/camera::pi;
        }
    }
    return out;
}

motion::Transform Follower::step(const Spot &spot,float seconds) {
    if (!started) {
        started=true;
        mean=now=spot;
    }
    seconds=std::clamp(seconds,0.f,.1f);
    const float average=share(seconds,.25f),speed=share(seconds,.2f);
    mean.at=mean.at+(spot.at-mean.at)*average;
    mean.yaw+=camera::wrap(spot.yaw-mean.yaw)*average;
    const auto way=mean.at-now.at;
    const float far=camera::dot(way,way);
    moving=moving?far>1e-4f:far>.0036f; // 1 cm and 6 cm
    if (moving) now.at=now.at+way*speed;
    const float angle=camera::wrap(mean.yaw-now.yaw);
    turning=std::abs(angle)>(turning?1.f:8.f);
    if (turning) now.yaw=camera::wrap(now.yaw+angle*speed);
    return {now.at,camera::euler(0,now.yaw,0)};
}
}
