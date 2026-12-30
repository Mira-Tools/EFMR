#include "brow_field.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <immintrin.h>

namespace ef {
namespace {
// The head basis and inverse are common to the entire dispatch.
struct V3 {
    float x,y,z;
    V3 operator+(V3 b) const {return {x+b.x,y+b.y,z+b.z};}
    V3 operator-(V3 b) const {return {x-b.x,y-b.y,z-b.z};}
    V3 operator*(float s) const {return {x*s,y*s,z*s};}
    V3 operator/(float s) const {return {x/s,y/s,z/s};}
};
float dot(V3 a,V3 b) {return a.x*b.x+a.y*b.y+a.z*b.z;}
V3 cross(V3 a,V3 b) {return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x};}

// Evaluate four independent positions. Preserve the scalar evaluation
// order, including divisions and signed zeros in the shader field.
struct Four {
    __m128 lanes;
    Four(float v):lanes(_mm_set1_ps(v)) {}
    Four(__m128 v):lanes(v) {}
    friend Four operator+(Four a,Four b) {return _mm_add_ps(a.lanes,b.lanes);}
    friend Four operator-(Four a,Four b) {return _mm_sub_ps(a.lanes,b.lanes);}
    friend Four operator*(Four a,Four b) {return _mm_mul_ps(a.lanes,b.lanes);}
    friend Four operator/(Four a,Four b) {return _mm_div_ps(a.lanes,b.lanes);}
};
struct Positions {Four x,y,z;};
Four choose(__m128 mask,Four yes,Four no) {
    return _mm_or_ps(_mm_and_ps(mask,yes.lanes),_mm_andnot_ps(mask,no.lanes));
}
Four ss(float a,float b,Four x) {
    const auto raw=((x-a)/(b-a)).lanes;
    const Four t=_mm_min_ps(_mm_set1_ps(1),_mm_max_ps(_mm_setzero_ps(),raw));
    return t*t*(3-2*t);
}

// Mimino's HeadField.hlsli. The fingerprints in small_kernels.cpp cover
// these literals, so an edited field runs on Vulkan instead.
Positions field(Positions p) {
    constexpr float h=0.0842f;
    const Positions u{(p.x-0.f)/h,(p.y-(-0.0628f))/h,(p.z-1.519f)/h};
    Positions d{0,0,0};
    const auto sx=0.125f-0.01f*ss(-0.45f,0,u.z)-0.04f*ss(0.15f,0.7f,u.z);
    const Four ax=_mm_andnot_ps(_mm_set1_ps(-0.f),u.x.lanes),t=ax-1.f;
    const auto sign=choose(_mm_cmpgt_ps(u.x.lanes,_mm_setzero_ps()),1,0)-
                    choose(_mm_cmplt_ps(u.x.lanes,_mm_setzero_ps()),1,0);
    constexpr float w=0.2f;
    const auto knee=choose(_mm_cmplt_ps(t.lanes,_mm_set1_ps(-w)),0,
                    choose(_mm_cmpgt_ps(t.lanes,_mm_set1_ps(w)),t,(t+w)*(t+w)/(4*w)));
    d.x=d.x+sx*sign*(ax-0.7f*knee);
    d.x=d.x+sign*0.f*ss(0.08f,0.32f,ax)*(1-ss(-0.32f,-0.12f,u.z))*ss(-1.15f,-0.85f,u.z);
    d.y=d.y+(-0.048f)*(1-ss(-0.3f,0.9f,u.z))*ss(-1.15f,-0.9f,u.z)*(1-ss(0.1f,0.5f,u.y));
    const auto upper=0.03f*ss(0.3f,1.0f,u.z);
    d.z=d.z+(0.0f+0.0f*u.z+upper*(u.z-0.3f));
    d.y=d.y+upper*(u.y-0.45f);
    for (int s=-1;s<=1;s+=2) {
        const Positions q{u.x-float(s)*0.449f,u.y-0.f,u.z-0.f};
        const Positions r{q.x/0.3f,q.y/0.25f,q.z/0.22f};
        const auto k=1-ss(1,2,_mm_sqrt_ps((r.x*r.x+r.y*r.y+r.z*r.z).lanes));
        d={d.x+q.x*k*0.f,d.y+q.y*k*0.f,d.z+q.z*k*0.12f};
    }
    const auto gate=ss(1.34f,1.46f,p.z);
    return {d.x*h*gate,d.y*h*gate,d.z*h*gate};
}

struct Inputs {
    float args[4];
    V3 rows[3];float origin[3];
    V3 neck;
};
struct Basis {
    V3 x{1,0,0},y{0,1,0},z{0,0,1},ix{},iy{},iz{},origin{};
    bool init(const Inputs &in) {
        const auto scale=in.args[0];
        if (in.args[3]==0 || scale<=0) return false;
        const V3 a=in.rows[0]/scale,b=in.rows[1]/scale,c=in.rows[2]/scale;
        origin={in.origin[0]/scale,in.origin[1]/scale,in.origin[2]/scale};
        x={a.x,b.x,c.x};y={a.y,b.y,c.y};z={a.z,b.z,c.z};
        const auto yz=cross(y,z);
        const float det=dot(x,yz);
        if (std::abs(det)<1e-6f || !std::isfinite(det)) return false;
        ix=yz/det;iy=cross(z,x)/det;iz=cross(x,y)/det;
        return true;
    }
    Positions inverse(Positions p) const {
        const Positions r{p.x-origin.x,p.y-origin.y,p.z-origin.z};
        auto row=[&](V3 a) {return a.x*r.x+a.y*r.y+a.z*r.z;};
        return {row(ix),row(iy),row(iz)};
    }
    Positions forward(Positions d) const {
        return {x.x*d.x+y.x*d.y+z.x*d.z,x.y*d.x+y.y*d.y+z.y*d.z,x.z*d.x+y.z*d.y+z.z*d.z};
    }
};

V3 vec(const unsigned char *p) {
    V3 v;
    std::memcpy(&v,p,sizeof(v));
    return v;
}
}

bool deform_brow(BrowLayout layout,Compute &cs) {
    const size_t stride=layout==BrowLayout::Frame16?16:40;
    const auto &out=cs.uav[5];
    if (!out.data || out.data->mapped || out.data->stride!=stride || cs.groups[1]!=1 || cs.groups[2]!=1)
        return false;
    const auto size=out.size();
    const size_t vertices=std::min(size/stride,size_t(cs.groups[0])*64);
    // The same bound as the other head programs on the CPU.
    if (!vertices || size%stride || vertices>4096) return false;
    Inputs in;
    std::memcpy(in.args,cs.params.data(),sizeof(in.args));
    for (float v:in.args) if (!std::isfinite(v)) return false;
    // A head weight also re-encodes the packed frame. Its 10-bit codes can
    // differ from the Vulkan result at sign and fold boundaries.
    if (layout==BrowLayout::Frame16 && in.args[1]!=0) return false;
    bool skinned=in.args[2]!=0;
    if (layout==BrowLayout::Config40) {
        const auto config=cs.cb[0].read();
        if (config.size()<80) return false;
        u32 flags;
        std::memcpy(&flags,config.data()+76,4);
        skinned=!(!(flags&32) || !(flags&~48u));
    }
    if (!skinned && in.args[3]!=0 && in.args[0]>0) {
        const auto head=cs.inputs[0].read();
        if (head.size()<48) return false;
        for (int r=0;r<3;++r) {
            float row[4];
            copy_mapped(row,head.data()+16*r,sizeof(row));
            in.rows[r]={row[0],row[1],row[2]};in.origin[r]=row[3];
        }
    }
    // The neck offset comes from one mapping record and three body vertices.
    const auto body=cs.inputs[1].read(),bind=cs.inputs[2].read(),map=cs.inputs[3].read();
    if (map.size()<64) return false;
    u32 tri[3];float bary[3];
    std::memcpy(tri,map.data(),sizeof(tri));
    std::memcpy(bary,map.data()+16,sizeof(bary));
    in.neck={0,0,0};
    for (int i=0;i<3;++i) {
        const auto at=size_t(tri[i])*16;
        if (at+12>body.size() || at+12>bind.size()) return false;
        const V3 offset=vec(body.data()+at)-vec(bind.data()+at);
        in.neck=i?in.neck+offset*bary[i]:offset*bary[i];
    }
    auto bytes=out.write();
    if (bytes.size()!=size) return false;
    Basis basis;
    if (!skinned && !basis.init(in)) return true;
    for (size_t i=0;i<vertices;i+=4) {
        const auto n=std::min<size_t>(4,vertices-i);
        auto *v=bytes.data()+i*stride;
        __m128 r[4]{};
        for (size_t j=0;j<n;++j) std::memcpy(&r[j],v+j*stride,12);
        _MM_TRANSPOSE4_PS(r[0],r[1],r[2],r[3]);
        const Positions p{r[0],r[1],r[2]};
        auto d=field(skinned?p:basis.inverse(p));
        const Four weight=in.args[1];
        d=basis.forward({d.x*weight+in.neck.x,d.y*weight+in.neck.y,d.z*weight+in.neck.z});
        r[0]=(p.x+d.x).lanes;r[1]=(p.y+d.y).lanes;r[2]=(p.z+d.z).lanes;
        _MM_TRANSPOSE4_PS(r[0],r[1],r[2],r[3]);
        for (size_t j=0;j<n;++j) std::memcpy(v+j*stride,&r[j],12);
    }
    return true;
}
}
