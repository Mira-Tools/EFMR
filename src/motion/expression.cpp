#include "expression.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace ef::motion {
namespace {
constexpr float smallestScale=.05f;
// How far the eyes turn at the full weight of a control. An estimate.
constexpr float gazeDegrees=15;

// The controls that show an expression, the best first. A character lists
// more names than it has data for, so the first one with bones is taken. A
// name stands without its side and "_ctrl", '*' for any text, and a number
// after ':' for a control that only comes close.
struct Rule {
    std::wstring_view names; // full width, separated by blanks
    char sides;              // B both, L, R, - for controls without a side
    char group;              // l lips, e eyelids, - neither
    std::string_view controls;
};
constexpr Rule rules[]={
    {L"まばたき",'B','e',"eye_thinkcloseeyes_a eye_*close*"},
    {L"笑い",'B','e',"eye_happy_l eye_happy_m eye_relax_a"},
    {L"ウィンク",'L','e',"eye_happy_l eye_happy_m eye_thinkcloseeyes_a eye_*close*"},
    {L"ウィンク右",'R','e',"eye_happy_l eye_happy_m eye_thinkcloseeyes_a eye_*close*"},
    {L"ウィンク２",'L','e',"eye_thinkcloseeyes_a eye_happy_l eye_happy_m eye_*close*"},
    {L"ウィンク２右 ウィンク右２",'R','e',"eye_thinkcloseeyes_a eye_happy_l eye_happy_m eye_*close*"},
    {L"なごみ びっくり 悲しい",'B','e',"eye_relax_a"},
    {L"じーっ じと目 ジト目",'B','e',"eye_attack_a"},
    {L"はぅ",'B','e',"eye_thinkcloseeyes_a eye_*close*"},
    // Only the first of the normal lips has been seen by name.
    {L"あ あ２ ワ",'-','l',"mouth_a_normal mouth_surprised_l_a mouth_surprised_s_a a"},
    {L"い 口横広げ",'-','l',"mouth_i_normal i mouth_a_normal:0.35"},
    {L"う",'-','l',"mouth_u_normal u mouth_a_normal:0.3"},
    {L"え",'-','l',"mouth_e_normal e mouth_a_normal:0.5"},
    {L"お",'-','l',"mouth_o_normal o mouth_a_normal:0.7"},
    {L"にやり にっこり",'-','-',"mouth_happy_s mouth_happy_m mouth_happy_l"},
    {L"にやり２",'-','-',"mouth_happy_m mouth_happy_l mouth_happy_s"},
    {L"真面目 怒り",'B','-',"brow_angry* brow_attack_a"},
    {L"困る",'B','-',"brow_sad* brow_relax_a"},
    {L"にこり",'B','-',"brow_relax_a"},
    {L"上",'B','-',"brow_offset_u"},
    {L"下 前",'B','-',"brow_offset_d"},
};

// Models mix full and half width letters, digits and kana.
std::wstring wide(std::string_view name) {
    wchar_t text[64],full[64];
    const int length=MultiByteToWideChar(CP_UTF8,0,name.data(),int(name.size()),text,int(std::size(text)));
    if (length<=0) return {};
    const int count=LCMapStringEx(LOCALE_NAME_INVARIANT,LCMAP_FULLWIDTH,text,length,full,int(std::size(full)),nullptr,nullptr,0);
    return {full,size_t(std::max(count,0))};
}
template<class C> std::basic_string_view<C> word(std::basic_string_view<C> &list) {
    const auto end=std::min(list.find(C(' ')),list.size());
    const auto first=list.substr(0,end);
    list.remove_prefix(std::min(end+1,list.size()));
    return first;
}
const Rule *rule_of(std::string_view morph) {
    const auto name=wide(morph);
    for (const auto &rule:rules)
        for (auto names=rule.names;!names.empty();) if (word(names)==name) return &rule;
    return nullptr;
}
bool fits(std::string_view pattern,std::string_view name) {
    const auto star=pattern.find('*');
    if (star==pattern.npos) return pattern==name;
    if (!name.starts_with(pattern.substr(0,star))) return false;
    name.remove_prefix(star);
    pattern.remove_prefix(star+1);
    for (;;name.remove_prefix(1)) {
        if (fits(pattern,name)) return true;
        if (name.empty()) return false;
    }
}
std::string plain(std::string name) {
    for (auto &c:name) if (c>='A' && c<='Z') c=char(c+32);
    if (name.ends_with("_ctrl")) name.resize(name.size()-5);
    return name;
}
bool moves(const Track<MorphKey> &track) {
    return std::any_of(track.keys.begin(),track.keys.end(),[](const MorphKey &k) {return k.weight>1e-3f;});
}
bool turns(const Track<BoneKey> &track) {
    return std::any_of(track.keys.begin(),track.keys.end(),[](const BoneKey &k) {return std::abs(k.rotation.w)<1-1e-6f;});
}
}

Quat face_rotation(Vec3 d) {
    return camera::axis_angle({0,0,1},-d.z)*camera::axis_angle({0,1,0},-d.y)*camera::axis_angle({1,0,0},d.x);
}

void compose(const std::vector<FaceControl> &controls,std::span<const float> weights,std::span<const FaceBone> base,
             std::span<const FaceBone> game,std::vector<FaceBone> &out,std::vector<float> &share) {
    share.assign(base.size(),0);
    for (size_t c=0;c<controls.size();++c)
        if (weights[c]>0) for (const auto &s:controls[c].bones) share[size_t(s.bone)]+=weights[c];
    out.resize(base.size());
    for (size_t i=0;i<base.size();++i) {
        share[i]=std::min(share[i],1.f);
        const auto rest=[&](Vec3 b,Vec3 g) {return b+(g-b)*(1-share[i]);};
        out[i]={rest(base[i].position,game[i].position),rest(base[i].rotation,game[i].rotation),rest(base[i].scale,game[i].scale)};
    }
    for (size_t c=0;c<controls.size();++c) if (const float w=weights[c];w>0) for (const auto &[bone,d]:controls[c].bones) {
        auto &o=out[size_t(bone)];
        o.position=o.position+d.position*w;
        o.rotation=o.rotation+d.rotation*w;
        o.scale=o.scale+d.scale*w;
    }
    for (size_t i=0;i<base.size();++i) if (share[i]>0)
        for (float *v:{&out[i].scale.x,&out[i].scale.y,&out[i].scale.z}) *v=std::max(*v,smallestScale);
}

bool expressive(const Vmd &face) {
    return std::any_of(face.morphs.begin(),face.morphs.end(),[](const auto &m) {return moves(m.second);});
}

Expression::Expression(const Vmd &face,const Vmd &body,const std::vector<FaceControl> &controls):groups(controls.size()) {
    std::vector<std::string> names;
    for (const auto &c:controls) names.push_back(plain(c.name));
    const auto find=[&](const std::string &pattern) {
        const auto it=std::find_if(names.begin(),names.end(),[&](const std::string &n) {return fits(pattern,n);});
        return it==names.end()?-1:int(it-names.begin());
    };
    std::vector<std::string> order;
    for (const auto &[name,track]:face.morphs) if (moves(track)) order.push_back(name);
    std::sort(order.begin(),order.end());
    for (const auto &name:order) {
        Drive drive{&face.morphs.at(name)};
        const auto rule=rule_of(name);
        // Both sides from the same control where there is one, so a face
        // does not close its eyes in two ways.
        const size_t wanted=rule && rule->sides=='B'?2:1;
        for (auto list=rule?rule->controls:std::string_view{};!list.empty();) {
            auto option=word(list);
            float factor=1;
            if (const auto colon=option.find(':');colon!=option.npos) {
                factor=std::strtof(std::string(option.substr(colon+1)).c_str(),nullptr);
                option=option.substr(0,colon);
            }
            std::vector<Target> found;
            const auto add=[&](std::string_view suffix,Group lids) {
                const int i=find(std::string(option)+std::string(suffix));
                if (i<0) return;
                found.push_back({size_t(i),factor});
                if (rule->group!='-') groups[size_t(i)]=rule->group=='l'?Lips:lids;
            };
            if (rule->sides=='-') add("",Free);
            if (rule->sides=='B' || rule->sides=='L') add("_l",LeftLids);
            if (rule->sides=='B' || rule->sides=='R') add("_r",RightLids);
            if (found.size()>drive.to.size()) drive.to=std::move(found);
            if (drive.to.size()==wanted) break;
        }
        // Converted performances name the game's controls themselves.
        const auto own=plain(name);
        if (!rule) if (const auto it=std::find(names.begin(),names.end(),own);it!=names.end()) {
            drive.to={{size_t(it-names.begin()),1}};
            blinks|=own.starts_with("eye_") && own.find("close")!=own.npos;
        }
        (drive.to.empty()?unmatched:matched).push_back(name);
        if (drive.to.empty()) continue;
        blinks|=rule==&rules[0];
        drives.push_back(std::move(drive));
    }
    const auto eye=[&](const char *name) -> const Track<BoneKey> * {
        for (const auto *file:{&face,&body})
            if (const auto it=file->bones.find(name);it!=file->bones.end() && turns(it->second)) return &it->second;
        return nullptr;
    };
    const auto both=eye("両目");
    for (const bool left:{true,false}) {
        const auto own=eye(left?"左目":"右目");
        if (!both && !own) continue;
        auto &g=gaze[left?0:1];
        bool any{};
        for (int i=0;i<4;++i) any|=(g.control[i]=find(std::string("eye_offset_")+"udlr"[i]+(left?"_l":"_r")))>=0;
        if (any) {g.both=both;g.own=own;}
        (any?matched:unmatched).push_back(left?"左目":"右目");
    }
}

void Expression::evaluate(double frame,std::vector<float> &weights) const {
    weights.assign(groups.size(),0);
    for (const auto &d:drives) {
        const float w=std::clamp(sample(*d.track,frame),0.f,1.f);
        // Several expressions on one control do not add up.
        for (const auto &t:d.to) weights[t.control]=std::max(weights[t.control],w*t.factor);
    }
    float sum[GroupCount]{};
    for (size_t i=0;i<weights.size();++i) sum[groups[i]]+=weights[i];
    // Shapes that exclude each other share one mouth and one pair of lids.
    for (size_t i=0;i<weights.size();++i)
        if (const float all=sum[groups[i]];groups[i]!=Free && all>1) weights[i]/=all;
    for (const auto &g:gaze) {
        if (!g.both && !g.own) continue;
        const auto turn=[&](const Track<BoneKey> *t) {return t?sample(*t,frame).rotation:Quat{0,0,0,1};};
        // The model faces -Z, so its left is +X.
        const auto to=camera::rotate(turn(g.both)*turn(g.own),{0,0,-1});
        constexpr float full=gazeDegrees*camera::pi/180;
        const float up=std::asin(std::clamp(to.y,-1.f,1.f))/full,left=std::atan2(to.x,-to.z)/full;
        const float want[4]={up,-up,left,-left};
        for (int i=0;i<4;++i) if (g.control[i]>=0) {
            auto &w=weights[size_t(g.control[i])];
            w=std::max(w,std::clamp(want[i],0.f,1.f));
        }
    }
}

std::string listed(const std::vector<std::string> &names,size_t limit) {
    std::string out;
    for (size_t i=0;i<names.size();++i) {
        if (out.size()+names[i].size()>limit) return out+(i?",+":"+")+std::to_string(names.size()-i);
        if (i) out+=',';
        out+=names[i];
    }
    return out;
}
}
