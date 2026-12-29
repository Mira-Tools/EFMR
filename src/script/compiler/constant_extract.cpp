#include "compiler.h"
#include "efmi/binary_file.h"
#include <algorithm>
#include <array>

namespace ef::script {
namespace {
// The selectors use the same filenames for incompatible programs. Compare
// the entire shader, ignoring line comments and spacing between tokens.
// No includes, macros, block comments or line splices are accepted.
string shader_text(const fs::path &path) {
    auto file=open_binary(path);
    if (!file) return {};
    std::array<char,8192> buffer;
    const size_t size=std::fread(buffer.data(),1,buffer.size(),file.get());
    if (size==buffer.size() || std::ferror(file.get())) return {};
    SV text(buffer.data(),size);
    if (text.starts_with("\xef\xbb\xbf")) text.remove_prefix(3);
    if (text.find('\\')!=text.npos) return {};
    auto word=[](char c) {
        return (c>='0' && c<='9') || (c>='a' && c<='z') || (c>='A' && c<='Z') || c=='_' || c=='.';
    };
    string out;
    bool space=false;
    for (size_t i=0;i<text.size();++i) {
        const char c=text[i];
        if (c=='/' && i+1<text.size() && text[i+1]=='/') {
            i=text.find_first_of("\r\n",i+2);
            if (i==text.npos) break;
            space=true;
        } else if (c==' ' || c=='\t' || c=='\r' || c=='\n') space=true;
        else {
            if (space && word(c) && !out.empty() && word(out.back())) out.push_back(' ');
            out.push_back(c);
            space=false;
        }
    }
    return out;
}

bool assignment(const string &line,SV field,SV expected) {
    const auto [key,value]=pair_of(line);
    return key==field && lower(value)==expected;
}

bool declarations(const File &file) {
    bool uav=false,srv=false;
    for (const auto &s:file.sections) {
        const bool output=s.name=="resourcedumpedcb1_uav";
        if (!output && s.name!="resourcedumpedcb1_srv") continue;
        bool &found=output?uav:srv;
        if (found || s.lines.size()!=3 || !assignment(s.lines[0],"type",output?"rwstructuredbuffer":"buffer") ||
            !assignment(s.lines[1],"stride","16") || !assignment(s.lines[2],"array","4096")) return false;
        found=true;
    }
    return srv && uav;
}

constexpr SV interfaceText="struct V2P{float4 pos:SV_Position;nointerpolation uint id:TEXCOORD0;"
                           "nointerpolation uint4 raw_bits:TEXCOORD1;};";

unsigned vertex_slot(SV vertex) {
    if (!vertex.starts_with(interfaceText)) return 0;
    vertex.remove_prefix(interfaceText.size());
    constexpr SV prefix="V2P main(uint id:SV_VertexID){V2P o;float x=-0.98+(id%64)*0.03;"
                        "float y=-0.98+(id/64)*0.03;o.pos=float4(x,y,0.5,1.0);o.id=id;o.raw_bits=asuint(";
    // The register, not the name of the constant buffer, selects the source.
    constexpr struct {SV declaration,rows;unsigned slot;} forms[]{
        {"cbuffer CB1:register(b1){float4 cb1_data[4096];};","cb1_data",1},
        {"cbuffer CB1:register(b2){float4 cb1_data[4096];};","cb1_data",2},
        {"cbuffer CB1:register(b3){float4 cb1_data[4096];};","cb1_data",3},
        {"cbuffer CB2:register(b2){float4 cb2_data[4096];};","cb2_data",2},
        {"cbuffer CaptureCB1:register(b1){float4 capture_cb1_data[4096];};","capture_cb1_data",1}
    };
    for (const auto &form:forms) {
        if (!vertex.starts_with(form.declaration)) continue;
        auto body=vertex.substr(form.declaration.size());
        if (!body.starts_with(prefix)) return 0;
        body.remove_prefix(prefix.size());
        if (body.starts_with(form.rows) && body.substr(form.rows.size())=="[id]);return o;}") return form.slot;
    }
    return 0;
}
}

// Only this color-neutral 64x64 point pass is equivalent to a bitwise
// constant-buffer copy. Any other pixel UAV keeps its graphics path.
unsigned extraction_slot(const File &file,const Section &section,const fs::path &root) {
    const auto &lines=section.lines;
    if (lines.size()!=10 || !assignment(lines[2],"ps-u7","resourcedumpedcb1_uav") ||
        !assignment(lines[3],"depth_enable","false") || !assignment(lines[4],"blend","add src_alpha inv_src_alpha") ||
        !assignment(lines[5],"cull","none") || !assignment(lines[6],"topology","point_list") ||
        !assignment(lines[8],"ps-u7","null") || !assignment(lines[9],"resourcedumpedcb1_srv","copy resourcedumpedcb1_uav"))
        return 0;
    const auto [draw,args]=pair_of(lines[7]);
    const auto counts=split(args);
    if (draw!="draw" || counts.size()!=2 || counts[0]!="4096" || counts[1]!="0" || !declarations(file)) return 0;
    const auto [vs,vpath]=pair_of(lines[0]);
    const auto [ps,ppath]=pair_of(lines[1]);
    if (vs!="vs" || ps!="ps") return 0;
    const string pixel=shader_text(asset(root,file.dir,ppath));
    if (!pixel.starts_with(interfaceText) || SV(pixel).substr(interfaceText.size())!=
        "RWStructuredBuffer<uint4>DumpedCB1_UAV:register(u7);float4 main(V2P i):SV_Target{"
        "DumpedCB1_UAV[i.id]=i.raw_bits;return float4(0,0,0,0);}") return 0;
    return vertex_slot(shader_text(asset(root,file.dir,vpath)));
}
} // namespace ef::script
