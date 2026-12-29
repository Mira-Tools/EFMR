#pragma once

namespace ef {
// Native rendering half of the EFMI TextPrinter contract. Both layout
// paths emit the same line records for the vertex stage.
inline constexpr char textShader[]=R"(
Texture1D<float4> IniParams : register(t120);
Texture2D<float4> atlas : register(t100);
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
#ifdef VERTEX_SHADER
uint code(uint i) { return (uint)IniParams[5+i/4][i%4]; }
float advance(uint c, uint2 cell) {
    if (c<32 || c>=127) return 0;
    uint2 location=uint2(15,5)*cell+uint2(c%16,2*(c/16-2));
    return round(atlas.Load(int3(location,0)).r*255);
}
void main(out V v,uint vertex:SV_VertexID,uint instance:SV_InstanceID) {
    float2 corner=float2(vertex&1,vertex>>1);
    float4 rect=IniParams[2];
    v.uv=-1;
    v.pos=float4(0,0,0,1);
    if (instance==0) {
        if (IniParams[4].x>0) v.pos.xy=lerp(rect.xy,rect.zw,corner);
        return;
    }
    uint w,h;
    atlas.GetDimensions(w,h);
    uint2 cell=uint2(w/16,h/6);
    uint index=instance-1;
    uint c=code(index);
    if (c<32 || c>=127) return;
    float offset=0;
    for(uint j=0;j<index;++j) offset+=advance(code(j),cell);
    float2 delta=corner*float2(advance(c,cell),cell.y);
    v.pos.xy=IniParams[3].xy+float2(offset+delta.x,-delta.y)*IniParams[3].zw;
    v.uv=uint2(c%16,c/16-2)*cell+delta;
}
#endif
#ifdef PIXEL_SHADER
#ifdef EFMR_LINEAR_TEXT
float coverage(float2 uv) {
    uint w,h;
    atlas.GetDimensions(w,h);
    float2 edge=float2(w-1,h-1);
    float2 p=clamp(uv,0,edge);
    int2 a=int2(p),b=min(a+1,int2(edge));
    float2 f=frac(p);
    float upper=lerp(atlas.Load(int3(a,0)).r,atlas.Load(int3(b.x,a.y,0)).r,f.x);
    float lower=lerp(atlas.Load(int3(a.x,b.y,0)).r,atlas.Load(int3(b,0)).r,f.x);
    return lerp(upper,lower,f.y);
}
#endif
void main(V v,out float4 result : SV_Target0) {
    if (v.uv.x<0) result=IniParams[1];
#ifdef EFMR_LINEAR_TEXT
    else result=coverage(v.uv)*IniParams[0];
#else
    else result=atlas.Load(int3(v.uv,0)).r*IniParams[0];
#endif
}
#endif
)";
}
