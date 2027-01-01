#include "baked.h"
#include "chain.h"
#include "efmi/binary_file.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <unordered_map>

namespace ef::motion {
using namespace camera;
namespace {
constexpr size_t turnBytes=6,moveBytes=12,morphBytes=8,cameraBytes=61;
constexpr uint32_t maxBodies=16,maxTracks=1024,maxSamples=1u<<20,maxFrame=1u<<24;

Quat inverse(Quat q) {return {-q.x,-q.y,-q.z,q.w};}
float length(Vec3 v) {return std::sqrt(dot(v,v));}
bool finite(Vec3 v) {return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);}
template<class T> T at(const std::byte *p) {
    T v;
    std::memcpy(&v,p,sizeof v);
    return v;
}

class Reader {
    const std::vector<std::byte> &bytes;
    size_t next{};
public:
    explicit Reader(const std::vector<std::byte> &b):bytes(b) {}
    size_t left() const {return bytes.size()-next;}
    // `count` records, none of which may reach beyond the file.
    size_t take(size_t count,size_t size) {
        if (count>left()/size) throw std::runtime_error("truncated motion file");
        const auto from=next;
        next+=count*size;
        return from;
    }
    template<class T> T value() {return at<T>(bytes.data()+take(1,sizeof(T)));}
    uint32_t count(uint32_t most,const char *what) {
        const auto n=value<uint32_t>();
        if (n>most) throw std::runtime_error(std::string("too many ")+what+" in the motion file");
        return n;
    }
    std::string name() {
        const auto size=value<uint8_t>();
        const auto from=take(size,1);
        if (!size) throw std::runtime_error("unnamed track in the motion file");
        return {reinterpret_cast<const char *>(bytes.data()+from),size};
    }
};

// The three smaller parts of a unit quaternion in 15 bits each, and which
// one is left out in the two spare bits. The largest is never negative.
Quat turn_at(const std::byte *p) {
    constexpr float full=.70710678f;
    const uint16_t raw[]={at<uint16_t>(p),at<uint16_t>(p+2),at<uint16_t>(p+4)};
    const size_t largest=size_t(raw[0]>>15)*2+(raw[1]>>15);
    float q[4],sum=0;
    for (size_t i=0,k=0;i<4;++i) if (i!=largest) {
        q[i]=(float(raw[k++]&0x7fff)/32767*2-1)*full;
        sum+=q[i]*q[i];
    }
    q[largest]=std::sqrt(std::max(0.f,1-sum));
    return normalize({q[0],q[1],q[2],q[3]});
}
}

const BakedBody &Baked::fit(float leg) const {
    const BakedBody *best=&bodies.front();
    for (const auto &b:bodies) if (leg>=b.from) best=&b;
    return *best;
}

Baked parse_baked(std::vector<std::byte> bytes) {
    Baked out;
    out.bytes=std::move(bytes);
    Reader in(out.bytes);
    if (in.left()<8 || std::memcmp(out.bytes.data()+in.take(8,1),"EFMOTION",8)) throw std::runtime_error("not an EFMR motion file");
    if (in.value<uint32_t>()!=1) throw std::runtime_error("motion file of another version");
    const auto bodies=in.count(maxBodies,"bodies"),views=in.count(maxFrame,"camera keys");
    for (uint32_t i=0;i<bodies;++i) {
        auto &body=out.bodies.emplace_back();
        body.from=in.value<float>();
        body.leg=in.value<float>();
        body.length=in.value<double>();
        const auto flags=in.value<uint32_t>();
        body.samples=in.count(maxSamples,"samples");
        const auto bones=in.count(maxTracks,"bones"),faces=in.count(maxTracks,"expressions");
        const bool ordered=i?body.from>out.bodies[i-1].from:body.from==0;
        if (!ordered || !(body.leg>=0 && body.leg<100) || !(body.length>0 && body.length<=86400) || !body.samples || flags>1)
            throw std::runtime_error("malformed body in the motion file");
        body.loops=flags&1;
        for (uint32_t b=0;b<bones;++b) {
            auto &t=body.bones.emplace_back();
            t.name=in.name();
            const auto kinds=in.value<uint8_t>();
            if (kinds>3) throw std::runtime_error("malformed track in the motion file");
            t.turns=kinds&1;
            t.moves=kinds&2;
            t.rotation=in.take(t.turns?body.samples:1,turnBytes);
            t.position=in.take(t.moves?body.samples:1,moveBytes);
            for (size_t s=0;s<(t.moves?body.samples:1);++s)
                if (const auto p=at<Vec3>(out.bytes.data()+t.position+s*moveBytes);!finite(p) || dot(p,p)>1e8f)
                    throw std::runtime_error("invalid position in the motion file");
        }
        for (uint32_t f=0;f<faces;++f) {
            auto &track=body.face.morphs[in.name()];
            const auto keys=in.count(maxFrame,"expression keys");
            const auto from=in.take(keys,morphBytes);
            if (!track.keys.empty()) throw std::runtime_error("expression named twice in the motion file");
            track.keys.reserve(keys);
            for (uint32_t k=0;k<keys;++k) {
                const auto p=out.bytes.data()+from+k*morphBytes;
                const MorphKey key{at<uint32_t>(p),at<float>(p+4)};
                if (!std::isfinite(key.weight) || key.frame>maxFrame || (k && key.frame<=track.keys.back().frame))
                    throw std::runtime_error("invalid expression key in the motion file");
                track.keys.push_back(key);
                body.face.last=std::max(body.face.last,key.frame);
            }
        }
    }
    const auto from=in.take(views,cameraBytes);
    out.camera.keys.reserve(views);
    for (uint32_t i=0;i<views;++i) {
        const auto p=out.bytes.data()+from+i*cameraBytes;
        CameraKey key;
        key.frame=at<uint32_t>(p);
        key.distance=at<float>(p+4);
        key.target=at<Vec3>(p+8);
        key.angles=at<Vec3>(p+20);
        key.fov=at<float>(p+32);
        for (size_t c=0;c<6;++c) {
            const auto q=p+36+4*c; // x1, x2, y1, y2
            const auto inner=[&](size_t n) {return std::min<uint8_t>(at<uint8_t>(q+n),127);};
            key.curves[c]={inner(0),inner(2),inner(1),inner(3)};
        }
        const auto flags=at<uint8_t>(p+60);
        key.orthographic=flags&1;
        key.cut=flags&2;
        if (!std::isfinite(key.distance) || !finite(key.target) || !finite(key.angles) || !(key.fov>0 && key.fov<180) || flags>3 ||
            key.frame>maxFrame || (i && key.frame<=out.camera.keys.back().frame)) throw std::runtime_error("invalid camera key in the motion file");
        out.camera.keys.push_back(key);
    }
    if (in.left()) throw std::runtime_error("trailing data in the motion file");
    if (out.bodies.empty() && out.camera.empty()) throw std::runtime_error("empty motion file");
    return out;
}

Baked read_baked(const std::filesystem::path &path) {
    std::error_code error;
    const auto size=std::filesystem::file_size(path,error);
    if (error) throw std::runtime_error("motion file not found");
    if (size>maxBakedBytes) throw std::runtime_error("motion file too large");
    std::vector<std::byte> bytes{size_t(size)};
    const auto file=open_binary(path);
    if (!file || std::fread(bytes.data(),1,bytes.size(),file.get())!=bytes.size())
        throw std::runtime_error("motion file could not be read");
    return parse_baked(std::move(bytes));
}

float leg_length(std::span<const GameBone> bones) {
    const auto find=[&](const std::string &name) {
        const auto it=std::find_if(bones.begin(),bones.end(),[&](const GameBone &b) {return plain(b.name)==name;});
        return it==bones.end()?nullptr:&*it;
    };
    float sum=0;
    for (const char *side:{"l","r"}) {
        const auto stem="bip001"+std::string(side);
        const auto hip=find(stem+"thigh"),knee=find(stem+"calf"),ankle=find(stem+"foot");
        if (!hip || !knee || !ankle) return 0;
        sum+=length(knee->position-hip->position)+length(ankle->position-knee->position);
    }
    return sum/2;
}

BakedPose::BakedPose(const Baked &file,const BakedBody &body,std::vector<GameBone> game):bytes(file.bytes),body(body),bones(std::move(game)),
    localPosition(bones.size()),localRotation(bones.size()),order(bones.size(),-1),held(bones.size()),
    position(bones.size()),rotation(bones.size()) {
    local_bind(bones,localPosition,localRotation);
    std::unordered_map<std::string,int> index;
    for (size_t i=0;i<bones.size();++i) index.try_emplace(plain(bones[i].name),int(i));
    for (const auto &t:body.bones) {
        const auto name=plain(t.name);
        const auto it=index.find(name);
        // The root stays where the character stands.
        if (it==index.end() || it->second==0 || order[size_t(it->second)]>=0) {unused.push_back(t.name);continue;}
        // Limbs keep the length they have on this character, so a file for
        // a near build neither stretches nor shortens them.
        order[size_t(it->second)]=int(drives.size());
        drives.push_back({it->second,&t,!t.moves && body_part(name)});
    }
    if (drives.empty()) throw std::runtime_error("character has none of the motion's bones");
    for (auto &d:drives) {
        // The stage counts on the bind pose above the first driven bone.
        // Below it the game goes on with what the file leaves out.
        std::vector<size_t> above;
        d.top=true;
        for (int p=bones[size_t(d.bone)].parent;p>0 && d.top;p=bones[size_t(p)].parent) {
            d.top=order[size_t(p)]<0;
            above.push_back(size_t(p));
        }
        if (d.top) for (const auto p:above) held[p]=1;
    }
    if (const float leg=leg_length(bones);body.leg>0 && leg>0) ratio=std::clamp(leg/body.leg,.5f,2.f);
}

void BakedPose::apply(double seconds,std::vector<Placement> &out,const Transform &stage) {
    if (body.loops) seconds=std::fmod(std::max(seconds,0.),body.length);
    const double place=std::clamp(seconds/body.length,0.,1.)*(body.samples-1);
    const auto first=std::min(size_t(place),size_t(body.samples-1)),second=std::min(first+1,size_t(body.samples-1));
    const float share=float(place-double(first));
    out.clear();
    for (size_t i=0;i<bones.size();++i) {
        auto move=localPosition[i];
        auto turn=localRotation[i];
        const int parent=bones[i].parent;
        if (const int n=order[i];n>=0) {
            const auto &d=drives[size_t(n)];
            const auto &t=*d.track;
            const auto rotations=bytes.data()+t.rotation;
            turn=t.turns?slerp(turn_at(rotations+first*turnBytes),turn_at(rotations+second*turnBytes),share):turn_at(rotations);
            if (!d.own) {
                const auto positions=bytes.data()+t.position;
                move=at<Vec3>(positions);
                if (t.moves) {
                    const auto a=at<Vec3>(positions+first*moveBytes),b=at<Vec3>(positions+second*moveBytes);
                    move=a+(b-a)*share;
                }
            }
            if (d.top) {
                // Steps grow with the legs. Above it stands the bind pose,
                // in which the stage is undone again.
                const auto &up=bones[size_t(parent)];
                move=up.position+camera::rotate(up.rotation,move*(t.moves?ratio:1.f));
                turn=up.rotation*turn;
                move=stage.position+camera::rotate(stage.rotation,move);
                turn=stage.rotation*turn;
                const auto back=inverse(up.rotation);
                move=camera::rotate(back,move-up.position);
                turn=normalize(back*turn);
            }
            out.push_back({int(i),move,turn,true});
        } else if (held[i]) out.push_back({int(i),move,turn,true});
        if (parent<0) {position[i]=move;rotation[i]=turn;continue;}
        const auto up=size_t(parent);
        position[i]=position[up]+camera::rotate(rotation[up],move);
        rotation[i]=normalize(rotation[up]*turn);
    }
}
}
