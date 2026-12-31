#include "motion/expression.h"
#include <algorithm>
#include <cmath>
#include <iostream>

using namespace ef::motion;
using ef::camera::euler;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

namespace {
bool near(float a,float b,float e=1e-4f) {return std::abs(a-b)<e;}
bool near(Vec3 a,Vec3 b,float e=1e-4f) {return near(a.x,b.x,e) && near(a.y,b.y,e) && near(a.z,b.z,e);}
void say(Vmd &m,const char *name,float from,float to) {m.morphs[name].keys={{0,from},{10,to}};}
std::vector<FaceControl> face(std::initializer_list<const char *> names) {
    std::vector<FaceControl> out;
    for (const auto name:names) out.push_back({name,{{int(out.size()),{{.01f,0,0},{0,0,0},{0,0,0}}}}});
    return out;
}
// The weight of one control, or -1.
float of(const Expression &e,const std::vector<FaceControl> &controls,double frame,std::string_view name) {
    std::vector<float> w;
    e.evaluate(frame,w);
    for (size_t i=0;i<controls.size();++i) if (controls[i].name==name) return w[i];
    return -1;
}
bool has(const std::vector<std::string> &names,std::string_view name) {return std::find(names.begin(),names.end(),name)!=names.end();}
}

int main() {
    const Vmd none;
    // One key of zero per expression says nothing.
    Vmd still;
    say(still,"あ",0,0);
    CHECK(!expressive(still) && !expressive(none));

    // The first control a character has data for, both sides alike.
    const auto rich=face({"eye_thinkcloseeyes_a_L_ctrl","eye_thinkcloseeyes_a_R_ctrl","eye_happy_m_L_ctrl","eye_happy_m_R_ctrl",
        "eye_happy_l_L_ctrl","mouth_a_normal_ctrl","mouth_happy_m_ctrl","I","U","brow_angry_s_L_ctrl","brow_angry_s_R_ctrl",
        "eye_offset_u_L_ctrl","eye_offset_l_L_ctrl","eye_offset_l_R_ctrl"});
    Vmd song;
    say(song,"まばたき",0,1);say(song,"笑い",0,1);say(song,"あ",0,1);say(song,"い",0,0);say(song,"う",0,.5f);
    say(song,"にやり",0,2);say(song,"怒り",0,.5f);say(song,"ｳｨﾝｸ２右",0,0);say(song,"髪影消",0,1);say(song,"え",0,-1);
    const Expression e(song,song,rich);
    CHECK(expressive(song) && !e.empty() && e.blinks);
    CHECK(e.matched.size()==6 && has(e.matched,"怒り") && e.unmatched.size()==1 && has(e.unmatched,"髪影消"));
    // A pair beats the better control of a single side.
    CHECK(of(e,rich,10,"eye_happy_l_L_ctrl")==0 && of(e,rich,10,"brow_angry_s_R_ctrl")==.5f);
    // Closing and smiling share the lids, the vowels one mouth. The smile
    // of the mouth is on top and stays within its range.
    CHECK(near(of(e,rich,10,"eye_thinkcloseeyes_a_L_ctrl"),.5f) && near(of(e,rich,10,"eye_happy_m_R_ctrl"),.5f));
    CHECK(near(of(e,rich,10,"mouth_a_normal_ctrl"),2/3.f) && near(of(e,rich,10,"U"),1/3.f));
    CHECK(of(e,rich,10,"mouth_happy_m_ctrl")==1);
    CHECK(near(of(e,rich,4,"mouth_a_normal_ctrl"),.4f) && near(of(e,rich,4,"U"),.2f));

    // Without vowels of its own a face opens the mouth by some amount, once.
    const auto poor=face({"mouth_a_normal_ctrl","eye_close_R_ctrl"});
    Vmd vowels;
    say(vowels,"い",0,1);say(vowels,"お",0,1);say(vowels,"ウィンク",0,1);say(vowels,"ｳｨﾝｸ2右",0,1);
    const Expression v(vowels,vowels,poor);
    CHECK(near(of(v,poor,10,"mouth_a_normal_ctrl"),.7f) && !v.blinks);
    CHECK(of(v,poor,10,"eye_close_R_ctrl")==1 && has(v.unmatched,"ウィンク") && has(v.matched,"ｳｨﾝｸ2右"));
    CHECK(Expression(vowels,vowels,face({"ear_a_ctrl"})).empty());

    // The eyes turn with their bones, from the motion where the file with
    // the expressions has none. The model faces -Z, its left is +X.
    Vmd look;
    look.bones["両目"].keys={{0,{},euler(0,0,0),{}},{10,{},euler(0,-7.5f,0),{}}};
    look.bones["左目"].keys={{0,{},euler(15,0,0),{}}};
    const Expression g(vowels,look,rich);
    CHECK(has(g.matched,"左目") && has(g.matched,"右目"));
    CHECK(near(of(g,rich,0,"eye_offset_u_L_ctrl"),1,1e-3f) && near(of(g,rich,0,"eye_offset_l_R_ctrl"),0,1e-3f));
    CHECK(near(of(g,rich,10,"eye_offset_l_R_ctrl"),.5f,1e-3f));

    // The game keeps what no control takes. At full weight its own
    // expression is gone.
    const std::vector<FaceBone> base={{{1,0,0},{10,0,0},{1,1,1}},{{0,2,0},{},{1,1,1}},{{0,0,3},{},{1,1,1}}};
    const std::vector<FaceBone> game={{{1.2f,0,0},{20,0,0},{1,1,1}},{{0,2,0},{0,8,0},{1,1,1}},{{0,0,5},{},{2,2,2}}};
    const std::vector<FaceControl> controls={{"a",{{0,{{0,.4f,0},{0,0,30},{0,0,-2}}},{1,{{.1f,0,0},{},{}}}}},{"b",{{0,{{0,.2f,0},{},{}}}}}};
    std::vector<FaceBone> out;
    std::vector<float> share;
    compose(controls,std::vector<float>{0,0},base,game,out,share);
    CHECK(share[0]==0 && near(out[0].position,game[0].position) && near(out[2].scale,game[2].scale));
    compose(controls,std::vector<float>{.5f,.25f},base,game,out,share);
    CHECK(near(share[0],.75f) && near(share[1],.5f) && share[2]==0);
    CHECK(near(out[0].position,{1.05f,.25f,0}) && near(out[0].rotation,{12.5f,0,15}) && near(out[0].scale,{1,1,.05f}));
    CHECK(near(out[1].position,{.05f,2,0}) && near(out[1].rotation,{0,4,0}));
    compose(controls,std::vector<float>{1,1},base,game,out,share);
    CHECK(share[0]==1 && near(out[0].position,{1,.6f,0}) && near(out[0].rotation,{10,0,30}));
    CHECK(hides({{0,-1.5f,0},{},{}}) && !hides({{.9f,0,0},{90,0,0},{}}));

    // Tool angles: X as it is, Y and Z reversed, X applied first.
    const auto q=face_rotation({90,90,0});
    CHECK(near(ef::camera::rotate(q,{0,1,0}),{-1,0,0}) && near(ef::camera::rotate(face_rotation({0,0,90}),{1,0,0}),{0,-1,0}));

    CHECK(listed({"ab","cd","ef"},100)=="ab,cd,ef" && listed({"ab","cd","ef"},5)=="ab,cd,+1" && listed({"abc"},2)=="+1" && listed({},5).empty());
    std::cout<<"motion expression checks passed\n";
}
