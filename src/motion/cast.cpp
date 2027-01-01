#include "cast.h"
#include <algorithm>
#include <cmath>

namespace ef::motion {
namespace {
bool same(std::string_view a,std::string_view b) {
    const auto fold=[](char c) {return c>='A' && c<='Z'?char(c+32):c;};
    return std::equal(a.begin(),a.end(),b.begin(),b.end(),[&](char x,char y) {return fold(x)==fold(y);});
}
}
std::string prefab_of(std::string_view character) {
    constexpr std::string_view suffix="_postmodel";
    std::string out(character);
    if (out.size()<suffix.size() || !same(std::string_view(out).substr(out.size()-suffix.size()),suffix)) out+=suffix;
    return out;
}
std::vector<Role> choose_cast(size_t parts,const std::array<std::string,maxCast> &characters,std::span<const std::string> squad,
                              bool shared,bool standIns,std::vector<std::string> &left) {
    std::vector<Role> roles{{}};
    // A camera without a motion only needs its place.
    if (!parts) return roles;
    std::vector<char> used(squad.size());
    std::array<bool,maxCast+1> taken{};
    taken[0]=taken[1]=true;
    size_t guests=0;
    for (size_t i=1;i<maxCast;++i) if (!characters[i].empty()) {
        Role r{int(i)+1,i%parts};
        const auto prefab=prefab_of(characters[i]);
        for (size_t k=0;k<squad.size() && r.member<0;++k) if (!used[k] && same(squad[k],prefab)) r.member=int(k);
        if (r.member>=0) used[size_t(r.member)]=1;
        else if (standIns && guests<maxStandIns) {++guests;r.standIn=prefab;}
        else {left.push_back(characters[i]);continue;}
        taken[i+1]=true;
        // In a formation each part has its place. Whoever repeats one, or
        // joins a solo from outside, needs another.
        r.beside=i>=parts && (parts>1 || r.member<0);
        roles.push_back(std::move(r));
    }
    size_t next=0;
    for (size_t n=2;n<=(shared && parts==1?maxCast:std::min(parts,maxCast));++n) {
        while (next<squad.size() && used[next]) ++next;
        if (next==squad.size()) break;
        if (taken[n]) continue;
        used[next]=1;
        roles.push_back({int(n),(n-1)%parts,int(next)});
    }
    std::sort(roles.begin(),roles.end(),[](const Role &a,const Role &b) {return a.number<b.number;});
    return roles;
}
Vec3 clear_of(Vec3 at,std::span<const Vec3> others,float distance) {
    const auto free=[&](Vec3 p) {
        return std::all_of(others.begin(),others.end(),[&](Vec3 o) {
            const float x=p.x-o.x,z=p.z-o.z;
            return x*x+z*z>=distance*distance*.999f;
        });
    };
    if (free(at)) return at;
    for (int ring=1;ring<=16;++ring) for (int i=0;i<12;++i) {
        const float turn=float(i)*camera::pi/6,r=distance*.5f*float(ring);
        const Vec3 p{at.x+std::sin(turn)*r,at.y,at.z+std::cos(turn)*r};
        if (free(p)) return p;
    }
    return at;
}
}
