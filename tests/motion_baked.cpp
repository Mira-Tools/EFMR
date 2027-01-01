#include "motion/chain.h"
#include "motion/expression.h"
#include "motion/performance.h"
#include "motion/stage.h"
#include <cmath>
#include <cstring>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace ef::motion;
using ef::camera::axis_angle;
using ef::camera::normalize;
using ef::camera::rotate;
namespace fs=std::filesystem;
#define CHECK(x) do {if (!(x)) {std::cerr<<"line "<<__LINE__<<": "<<#x<<"\n";return 1;}} while(0)

namespace {
bool near(float a,float b,float e=1e-4f) {return std::abs(a-b)<e;}
bool near(Vec3 a,Vec3 b,float e=1e-4f) {return near(a.x,b.x,e) && near(a.y,b.y,e) && near(a.z,b.z,e);}
bool near(Quat a,Quat b) {return std::abs(dot(normalize(a),normalize(b)))>1-1e-6f;}
std::vector<std::byte> hex(std::string_view text) {
    std::vector<std::byte> out;
    for (size_t i=0;i+1<text.size();i+=2) out.push_back(std::byte(std::stoi(std::string(text.substr(i,2)),nullptr,16)));
    return out;
}
// Written by tools/migration. tests/test_author_motion.py compares them.
constexpr std::string_view dance=
    "45464d4f54494f4e01000000010000000000000000000000000000000000000000000840000000000200000002000000010000000d4269703030315f"
    "50656c7669730300c000c0004000c064eb004000000000cdcccc3d00000000cdcc4c3ecdcccc3d000000000d4269703030315f4c5f43616c660000c0"
    "00c00040000000009a9999be000000001b6579655f7468696e6b636c6f7365657965735f615f4c5f6374726c0200000000000000000000005a000000"
    "0000803f";
constexpr std::string_view view=
    "45464d4f54494f4e01000000000000000300000000000000000034c20000803f0000204100000040cdcccc3dcdcc4c3e000000000000f041146b146b"
    "146b146b146b146b146b146b146b146b146b146b0001000000000034c20000803f0000204100000040cdcccc3dcdcc4c3e000000000000f041146b14"
    "6b146b146b146b146b146b146b146b146b146b146b025a0000000000a0c10000803f0000204100000040cdcccc3dcdcc4c3e0000000000000c420505"
    "0505050505050505050505050505050505050505050501";

struct File {
    std::vector<std::byte> bytes;
    template<class T> File &put(T v) {
        const auto p=reinterpret_cast<const std::byte *>(&v);
        bytes.insert(bytes.end(),p,p+sizeof v);
        return *this;
    }
    File &name(std::string_view s) {
        put(uint8_t(s.size()));
        for (char c:s) put(c);
        return *this;
    }
    File &turn(Quat q) {
        float v[]={q.x,q.y,q.z,q.w};
        size_t largest=0;
        for (size_t i=1;i<4;++i) if (std::abs(v[i])>std::abs(v[largest])) largest=i;
        const float sign=v[largest]<0?-1.f:1.f;
        std::array<uint16_t,3> raw{};
        for (size_t i=0,k=0;i<4;++i) if (i!=largest) raw[k++]=uint16_t(std::lround((v[i]*sign/.70710678f+1)/2*32767));
        raw[0]|=uint16_t(largest>>1<<15);
        raw[1]|=uint16_t((largest&1)<<15);
        return put(raw);
    }
    File &head(uint32_t bodies,uint32_t views) {
        for (char c:std::string_view("EFMOTION")) put(c);
        return put(1u).put(bodies).put(views);
    }
    File &body(float from,float leg,double length,uint32_t flags,uint32_t samples,uint32_t bones,uint32_t faces) {
        return put(from).put(leg).put(length).put(flags).put(samples).put(bones).put(faces);
    }
    // A bone that keeps one pose.
    File &still(std::string_view n,Vec3 p,Quat q={0,0,0,1}) {return name(n).put(uint8_t(0)).turn(q).put(p);}
};
bool refused(std::vector<std::byte> bytes) {
    try {parse_baked(std::move(bytes));}
    catch (const std::runtime_error &) {return true;}
    return false;
}

struct Body {
    std::vector<GameBone> bones;
    int add(const char *name,int parent,Vec3 at) {
        const float n=float(bones.size());
        bones.push_back({name,parent,at,ef::camera::euler(17*n,-31*n,53*n)});
        return int(bones.size())-1;
    }
    explicit Body(float scale=1) {
        const int root=add("",-1,{}),base=add("Bip001",add("Root",root,{}),{0,.9f*scale,0});
        bones[0].rotation=bones[1].rotation={0,0,0,1};
        const int pelvis=add("Bip001 Pelvis",base,{0,.92f*scale,0});
        add("Bip001_Head",pelvis,{0,1.4f*scale,0});
        add("Hair_01",3+1,{0,1.45f*scale,-.1f});
        for (const float s:{-1.f,1.f}) {
            const std::string side=s<0?"Bip001_L_":"Bip001_R_";
            const int thigh=add((side+"Thigh").c_str(),pelvis,{.09f*s,.86f*scale,0});
            add((side+"Foot").c_str(),add((side+"Calf").c_str(),thigh,{.09f*s,.46f*scale,0}),{.09f*s,.06f*scale,0});
        }
    }
    Transform pose(const std::vector<Placement> &placed,int bone) const {
        const auto inverse=[](Quat q) {return Quat{-q.x,-q.y,-q.z,q.w};};
        const auto &b=bones[size_t(bone)];
        if (b.parent<0) return {b.position,b.rotation};
        const auto up=pose(placed,b.parent);
        const auto &p=bones[size_t(b.parent)];
        Vec3 move=rotate(inverse(p.rotation),b.position-p.position);
        Quat turn=inverse(p.rotation)*b.rotation;
        for (const auto &q:placed) if (q.bone==bone) {move=q.position;turn=q.rotation;}
        return {up.position+rotate(up.rotation,move),normalize(up.rotation*turn)};
    }
};

int files() {
    const auto d=parse_baked(hex(dance));
    CHECK(d.bodies.size()==1 && d.camera.empty());
    const auto &b=d.bodies[0];
    CHECK(b.samples==2 && b.length==3 && !b.loops && b.bones.size()==2 && b.bones[0].turns && b.bones[0].moves);
    CHECK(b.bones[1].name=="Bip001_L_Calf" && !b.bones[1].turns && !b.bones[1].moves);
    CHECK(b.face.last==90 && sample(b.face.morphs.at("eye_thinkcloseeyes_a_L_ctrl"),45)==.5f);
    const auto v=parse_baked(hex(view));
    CHECK(v.bodies.empty() && v.camera.keys.size()==3 && v.camera.keys[1].cut && !v.camera.keys[2].cut && v.camera.keys[2].orthographic);
    CHECK(v.camera.keys[0].distance==-45 && v.camera.keys[0].target.y==10 && v.camera.keys[2].fov==35 && v.camera.keys[2].curves[5].x1==5);
    CHECK(v.camera.keys[0].curves[3].linear() && sample(v.camera,.5).distance==-45);

    // Every shorter file is refused, and so is one with anything behind it.
    for (const auto text:{dance,view}) {
        const auto whole=hex(text);
        for (size_t n=0;n<whole.size();++n) CHECK(refused({whole.begin(),whole.begin()+ptrdiff_t(n)}));
        auto more=whole;
        more.push_back({});
        CHECK(refused(more));
        // A count that the file cannot hold is found before memory is taken.
        for (size_t at=8;at+4<=whole.size();++at) for (const uint32_t n:{0xffffffffu,0x7fffffffu,0x00ffffffu}) {
            auto bad=whole;
            std::memcpy(bad.data()+at,&n,4);
            try {parse_baked(std::move(bad));} catch (const std::runtime_error &) {}
        }
    }
    const auto one=[](auto change) {
        File f;
        f.head(1,0);
        change(f);
        return f.bytes;
    };
    CHECK(!refused(one([](File &f) {f.body(0,.8f,1,0,1,1,0).still("a",{});})));
    CHECK(refused(one([](File &f) {f.body(.1f,.8f,1,0,1,1,0).still("a",{});})));       // nothing for shorter legs
    CHECK(refused(one([](File &f) {f.body(0,.8f,0,0,1,1,0).still("a",{});})));
    CHECK(refused(one([](File &f) {f.body(0,.8f,NAN,0,1,1,0).still("a",{});})));
    CHECK(refused(one([](File &f) {f.body(0,NAN,1,0,1,1,0).still("a",{});})));
    CHECK(refused(one([](File &f) {f.body(0,.8f,1,0,0,1,0).still("a",{});})));
    CHECK(refused(one([](File &f) {f.body(0,.8f,1,2,1,1,0).still("a",{});})));
    CHECK(refused(one([](File &f) {f.body(0,.8f,1,0,1,1,0).still("",{});})));
    CHECK(refused(one([](File &f) {f.body(0,.8f,1,0,1,1,0).still("a",{0,INFINITY,0});})));
    CHECK(refused(one([](File &f) {f.body(0,.8f,1,0,1,0,2).name("x").put(1u).put(0u).put(1.f).name("x").put(1u).put(0u).put(1.f);})));
    CHECK(refused(one([](File &f) {f.body(0,.8f,1,0,1,0,1).name("x").put(2u).put(5u).put(1.f).put(5u).put(1.f);})));
    CHECK(refused(File().head(0,0).bytes) && refused(File().head(17,0).bytes) && refused(hex("45464d4f54494f4e02000000")));
    return 0;
}

int poses() {
    const Body body;
    CHECK(near(leg_length(body.bones),.8f));
    const float s=std::sin(.5f),c=std::cos(.5f);
    File f;
    f.head(2,0).body(0,.4f,2,0,3,5,0);
    f.name("bip001_pelvis").put(uint8_t(3)).turn({0,0,0,1}).turn({0,s,0,c}).turn({0,0,0,1});
    f.put(Vec3{0,.02f,0}).put(Vec3{.1f,.02f,0}).put(Vec3{.2f,.02f,0});
    f.still("Bip001_L_Calf",{5,5,5},axis_angle({1,0,0},30)).still("Hair 01",{0,.07f,0}).still("Gone",{}).still("Bip001_Pelvis",{});
    f.body(1,.8f,2,1,1,1,0).still("Bip001",{0,9,0});
    const auto file=parse_baked(f.bytes);
    CHECK(&file.fit(.5f)==&file.bodies[0] && &file.fit(1)==&file.bodies[1] && &file.fit(0)==&file.bodies[0]);
    BakedPose pose(file,file.bodies[0],body.bones);
    CHECK(pose.size()==3 && pose.unused.size()==2 && pose.drives_bone(3) && !pose.drives_bone(2));
    std::vector<Placement> out;
    pose.apply(.5,out);
    // Bip001 is held between the pelvis and the root, which nobody writes.
    CHECK(out.size()==5 && out[0].bone==1 && out[1].bone==2 && out[2].bone==3);
    const auto expect=[&](const Transform &stage,double at,float x,Quat turn) {
        pose.apply(at,out,stage);
        const auto &up=body.bones[2];
        // Twice the legs of the file: steps are twice as wide.
        const Transform want{up.position+rotate(up.rotation,Vec3{x,.02f,0}*2),up.rotation*turn};
        const auto got=body.pose(out,3);
        bool ok=near(got.position,stage.position+rotate(stage.rotation,want.position)) && near(got.rotation,stage.rotation*want.rotation);
        for (int i=0;i<int(body.bones.size());++i) {
            const auto p=body.pose(out,i);
            ok=ok && near(p.position,pose.positions()[size_t(i)]) && near(p.rotation,pose.rotations()[size_t(i)]);
        }
        return ok;
    };
    const float h=std::sin(.25f),k=std::cos(.25f);
    CHECK(expect({},0,0,{0,0,0,1}) && expect({},1,.1f,{0,s,0,c}) && expect({},.5,.05f,{0,h,0,k}) && expect({},9,.2f,{0,0,0,1}) && expect({},-1,0,{0,0,0,1}));
    CHECK(expect({{3,0,-2},axis_angle({0,1,0},70)},1.5,.15f,{0,h,0,k}));
    // The calf turns as the file says but stays at this character's knee.
    pose.apply(0,out);
    const auto knee=body.pose(out,7),hip=body.pose(out,6);
    const auto span=knee.position-hip.position;
    CHECK(near(std::sqrt(dot(span,span)),.4f));
    // What is no part of the body is placed as the file has it.
    for (const auto &p:out) if (p.bone==5) CHECK(near(p.position,{0,.07f,0}));
    // A loop that ends before the others starts again.
    BakedPose loop(file,file.bodies[1],body.bones);
    loop.apply(7,out);
    CHECK(out.size()==2 && out[0].bone==1 && near(body.pose(out,2).position,{0,.9f,0}));
    bool failed{};
    try {BakedPose none(file,file.bodies[1],{{"",-1,{},{}},{"Other",0,{},{}}});} catch (const std::runtime_error &) {failed=true;}
    CHECK(failed);
    return 0;
}

int sets() {
    const auto root=fs::absolute("baked-case");
    fs::remove_all(root); // created by this test only
    const auto write=[&](const fs::path &p,std::span<const std::byte> bytes) {
        fs::create_directories((root/p).parent_path());
        std::ofstream(root/p,std::ios::binary).write(reinterpret_cast<const char *>(bytes.data()),std::streamsize(bytes.size()));
    };
    const auto text=[&](const fs::path &p,std::string_view s) {write(p,std::as_bytes(std::span(s)));};
    write("Full/dance.efmotion",hex(dance));
    write("Full/camera.efmotion",hex(view));
    text("Full/set.ini","[set]\nname=One\nmotion=dance.efmotion\ncamera=camera.efmotion\nvolume=0.25\nloop=on\n");
    std::string problem;
    Set set;
    CHECK(read_set(root/"Full",set,problem) && set.volume==.25f && set.loop);
    const auto show=load_performance(set);
    CHECK(show->length==3 && show->dancers.size()==1 && show->dancers[0].baked && !show->dancers[0].solver && show->camera && show->camera->keys.size()==3);
    // Names alone find them as well.
    fs::remove(root/"Full"/"set.ini");
    CHECK(read_set(root/"Full",set,problem) && set.motions.size()==1 && set.camera.filename()=="camera.efmotion" && set.volume==1 && !set.loop);
    const auto fails=[&](std::string_view ini) {
        text("Full/set.ini",ini);
        if (!read_set(root/"Full",set,problem)) return true;
        try {load_performance(set);} catch (const std::runtime_error &e) {problem=e.what();return true;}
        return false;
    };
    CHECK(fails("[set]\nmotion=camera.efmotion\n") && problem=="camera.efmotion: no motion in the file");
    CHECK(fails("[set]\ncamera=dance.efmotion\n") && problem=="dance.efmotion: no camera in the file");
    CHECK(fails("[set]\nmotion=dance.efmotion\nvolume=3\n") && fails("[set]\nmotion=dance.efmotion\nloop=maybe\n"));
    text("Full/dance.efmotion","EFMOTION");
    CHECK(fails("[set]\nmotion=dance.efmotion\n") && problem=="dance.efmotion: truncated motion file");

    // The game's own controls are taken by name, and closing lids stop its blinking.
    const auto file=parse_baked(hex(dance));
    const std::vector<FaceControl> controls{{"eye_happy_m_L_ctrl",{{0,{}}}},{"Eye_ThinkCloseEyes_a_L_ctrl",{{1,{}}}}};
    const auto &face=file.bodies[0].face;
    const Expression e(face,face,controls);
    std::vector<float> weights;
    e.evaluate(45,weights);
    CHECK(e.matched.size()==1 && e.blinks && weights[0]==0 && weights[1]==.5f && expressive(face));
    return 0;
}
}

int main() {
    if (files() || poses() || sets()) return 1;
    std::cout<<"converted motion checks passed\n";
}
