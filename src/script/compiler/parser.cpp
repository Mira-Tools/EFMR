#include "compiler.h"
#include "script/functions.h"
#include "script/material_fields.h"
#include <optional>

namespace ef::script {
static constexpr SV kinds[]={"commandlist","customshader","resource","pool","filter","nativeskeleton","preset"};
static string qualify(SV space, SV name) {
    // The main INI has no namespace.
    if (name.empty() || space.empty()) return string(name);
    SV kind;
    if (name.front()=='$') kind="$";
    else for (auto k:kinds) if (name.starts_with(k)) {kind=k;break;}
    if (kind.empty() || name.substr(kind.size()).starts_with('\\')) return string(name);
    string result;
    result.reserve(name.size()+space.size()+2);
    result.append(kind).append("\\").append(space).append("\\").append(name.substr(kind.size()));
    return result;
}

Id Compiler::literal(float value) {
    if (value>=0 && value<smallNumbers.size() && float(int(value))==value) {
        auto &id=smallNumbers[int(value)];
        if (!id) id=program.expr({Code::Num,0,0,0,value});
        return id;
    }
    return program.expr({Code::Num,0,0,0,value});
}

Id Compiler::reference(Id id,bool proportion) {
    // A proportion read can freeze at its declared value. Never let that
    // rewrite touch an ordinary read, or share file-specific time clocks.
    const auto &name=program.symbols[id].name;
    if (name.starts_with('$') || name.starts_with('#')) {
        if (scalarReads.size()<=id) scalarReads.resize(size_t(id)+1);
        auto &read=scalarReads[id];
        if (name.starts_with('$') && read.first.file==UINT32_MAX) read.first={sourceFile,sourceLine};
        if (name.starts_with('$')) links.use(id);
        if (!proportion) {
            if (!read.expression) read.expression=program.expr({Code::Value,id});
            return read.expression;
        }
    }
    const auto result=program.expr({Code::Value,id});
    if (proportion) {
        program.proportionReads.push_back(result);
        program.stats.features.proportionControls=true;
    }
    return result;
}

// Operands of the DX11 loader that have one value on this runtime. A draw
// has no dispatch arguments and the game binds none of the other stages.
// The bridge's capability switches are off.
static std::optional<float> constant_operand(SV name) {
    constexpr struct {SV name;float value;} known[]={
        {"thread_group_count_x",0},{"thread_group_count_y",0},{"thread_group_count_z",0},{"dispatch_number",0},
        {"indirect_offset",0},{"dll_sampler_slots",0},{"dll_game_targets",0},{"dll_game_texture_copy",0},
        {"bb",0},{"r_bb",0},{"f_bb",0},
        {"cs",-0.f},{"gs",-0.f},{"hs",-0.f},{"ds",-0.f},{"so0",-0.f},{"so1",-0.f},{"so2",-0.f},{"so3",-0.f},
        {"d3d11_bind_vertex_buffer",1},{"d3d11_bind_index_buffer",2},{"d3d11_bind_constant_buffer",4},
        {"d3d11_bind_shader_resource",8},{"d3d11_bind_stream_output",16},{"d3d11_bind_render_target",32},
        {"d3d11_bind_depth_stencil",64},{"d3d11_bind_unordered_access",128},{"d3d11_bind_decoder",512},
        {"d3d11_bind_video_encoder",1024}
    };
    for (const auto &item:known) if (item.name==name) return item.value;
    return {};
}

struct Operator { SV token; int priority; Code code; };
constexpr Operator ops[]={
    {"||",1,Code::Or},{"&&",2,Code::And},{"===",6,Code::Identical},{"!==",6,Code::Different},
    {"==",6,Code::Eq},{"!=",6,Code::Ne},{"<=",7,Code::Le},{">=",7,Code::Ge},
    {"<<",8,Code::Shl},{">>",8,Code::Shr},{"**",11,Code::Pow},
    {"|",3,Code::Bor},{"^",4,Code::Bxor},{"&",5,Code::Band},
    {"<",7,Code::Lt},{">",7,Code::Gt},{"+",9,Code::Add},{"-",9,Code::Sub},
    {"*",10,Code::Mul},{"//",10,Code::FloorDiv},{"/",10,Code::Div},{"%",10,Code::Rem}
};

constexpr auto delimiters=[] {
    std::array<bool,256> all{};
    for (char c:SV(" \t!+-*/%<>|&^=,()[]~")) all[(unsigned char)c]=true;
    return all;
}();

struct Compiler::Parser {
    Compiler &compiler;
    SV s;
    unsigned depth{};
    void ws() { while(!s.empty() && (s[0]==' ' || s[0]=='\t')) s.remove_prefix(1); }
    bool eat(SV text) {
        ws();
        if (!s.starts_with(text)) return false;
        s.remove_prefix(text.size());
        return true;
    }
    // The position after the first segment of a namespace that starts at the
    // given backslash. That segment may hold any character.
    size_t segment(size_t at) const {
        const auto end=s.find('\\',at+1);
        return end==SV::npos || s.substr(at,end-at).find('$')!=SV::npos?at:end+1;
    }
    size_t name_end(size_t i,bool hyphens=false) const {
        while (i<s.size() && (!delimiters[(unsigned char)s[i]] ||
               (hyphens && s[i]=='-' && !(i+1<s.size() && s[i+1]=='>')))) ++i;
        return i;
    }
    // Names of resources, pools and lists may contain hyphens. Elsewhere one
    // is a minus sign, and "->" starts a property everywhere.
    size_t name_length() const {
        if (s.empty()) return 0;
        if (s[0]=='$') {
            constexpr SV pool="$pool";
            if (s.size()>1 && s[1]=='\\') return name_end(segment(1));
            if (s.starts_with(pool)) {
                const bool scoped=s.size()>pool.size() && s[pool.size()]=='\\';
                const auto end=name_end(scoped?segment(pool.size()):pool.size(),true);
                // Without an index this is a variable like any other.
                if (end<s.size() && s[end]=='[' && s.substr(1,end-1).find('$')==SV::npos) return end;
            }
            return name_end(1);
        }
        for (SV kind:{"resource","pool","commandlist","customshader","filter"}) if (s.starts_with(kind)) {
            const auto at=kind.size();
            return name_end(s.size()>at && s[at]=='\\'?segment(at):at,true);
        }
        // A slot such as ps-t0. Native entries only know the stages that exist.
        if (s.size()>3 && s[1]=='s' && s[2]=='-' && s[3]!='>' &&
            SV(compiler.native?"vpcg":"vpcghd").find(s[0])!=SV::npos) return name_end(3);
        return name_end(0);
    }
    string name() {
        ws();
        const auto len=name_length();
        if (!len) throw Fault{"expected identifier"};
        string token(s.substr(0,len)); s.remove_prefix(len);
        return token;
    }
    Id primary() {
        if (eat("(")) {
            auto v=parse(); if (!eat(")")) throw Fault{"parentheses"}; return v;
        }
        if (eat("-")) return compiler.program.expr({Code::Neg,parse(12)});
        if (eat("+")) return parse(12);
        if (eat("!")) return compiler.program.expr({Code::Not,parse(12)});
        if (eat("~")) return compiler.program.expr({Code::Inv,parse(12)});
        if (!s.empty() && ((s.front()>='0' && s.front()<='9') || s.front()=='.')) {
            float value{};
            if (s.starts_with("0x") || s.starts_with("0b")) {
                int radix=s[1]=='x'?16:2; s.remove_prefix(2);
                u32 bits;
                auto r=std::from_chars(s.data(),s.data()+s.size(),bits,radix);
                if (r.ec!=std::errc{}) throw Fault{"number"};
                value=float(bits); s.remove_prefix(r.ptr-s.data());
            } else {
                auto r=std::from_chars(s.data(),s.data()+s.size(),value);
                if (r.ec!=std::errc{}) throw Fault{"float"};
                s.remove_prefix(r.ptr-s.data());
                if (s.starts_with('f')) s.remove_prefix(1);
            }
            return compiler.literal(value);
        }
        bool exists=eat("@");
        const bool poolIndex=!exists && eat("#");
        string n=name();
        if (constexpr SV format="dxgi_format_";n.starts_with(format) && !exists && !poolIndex) {
            const auto code=format_code(SV(n).substr(format.size()));
            // A misspelt format must not compare equal to an empty slot.
            if (!code && n!="dxgi_format_unknown") throw Fault{"unknown format"};
            return compiler.literal(code);
        }
        if (!compiler.native && !exists && !poolIndex && n.front()!='$' && !s.starts_with("->"))
            if (const auto value=constant_operand(n)) return compiler.program.expr({Code::Num,0,0,0,*value});
        if (n=="proportion" && !exists && !poolIndex && eat("(")) {
            const auto source=name();
            if (!compiler.native || !source.starts_with('$') || source.size()<2 || !eat(")"))
                throw Fault{"proportion requires a native scalar variable"};
            const auto id=compiler.resolve(source);
            auto &program=compiler.program;
            if (!program.symbols[id].name.starts_with('$')) throw Fault{"local proportion source"};
            return compiler.reference(id,true);
        }
        Id index=0;
        if (eat("[")) {
            index=parse();
            if (!eat("]")) throw Fault{"index"};
            if (n.starts_with("$pool")) n.erase(0,1);
            else if (n.starts_with("$\\") && n.find_last_of('\\')!=string::npos) {
                n.erase(0,1);
                auto last=n.find_last_of('\\');
                if (n.substr(last+1).starts_with("pool")) n.erase(last+1,4);
                n="pool"+n;
            }
        }
        const Id id=compiler.resolve(n);
        if (exists) return compiler.program.expr({Code::Identity,id,index});
        const bool property=poolIndex || eat("->");
        if (property || s.starts_with('(')) {
            const auto method=property?compiler.program.intern(poolIndex?"index":name()):Id(function_of(n));
            if (property && compiler.program.symbols[method].name=="lastframe") compiler.program.poolFrames=true;
            if (property && compiler.program.symbols[method].name=="hammingdistance") {
                compiler.program.stats.textureFiltering=true;
                // Explicit distance queries can compare any two formats.
                compiler.program.stats.differenceFormats.set();
            }
            std::array<Id,5> a{};
            if (eat("(") && !eat(")")) {
                size_t i=0;
                do {
                    if (i==a.size()) throw Fault{"too many arguments"};
                    a[i++]=parse();
                } while (eat(","));
                if (!eat(")")) throw Fault{"arguments"};
            }
            compiler.program.args.push_back(a);
            return compiler.program.expr({property?Code::Query:Code::Func,id,method,Id(compiler.program.args.size()-1),float(index)});
        }
        if (index) return compiler.program.expr({Code::Index,id,index});
        return compiler.reference(id,compiler.proportionScope &&
            compiler.proportionScope->contains(compiler.program.symbols[id].name));
    }
    Id parse(int priority=1) {
        if (++depth>64) throw Fault{"expression depth"};
        auto left=primary();
        while(true) {
            ws();
            const Operator *op=nullptr;
            for (auto &candidate:ops) if (s.starts_with(candidate.token)) {op=&candidate;break;}
            if (!op || op->priority<priority) break;
            s.remove_prefix(op->token.size());
            auto right=parse(op->priority+(op->code==Code::Pow?0:1));
            left=compiler.program.expr({op->code,left,right});
        }
        --depth;
        return left;
    }
};

Id Compiler::resolve(const string &n) {
    if (n.empty() || n=="null") return none;
    // Shared INI helpers and native entry points must agree on the same
    // expanded draw. Native commands still require a real .efvk entry.
    if (!expandedDraw && n=="draw_type") return program.intern("source_draw_type");
    if (!native && (n=="cursor_mask" || n=="cursor_color")) {
        program.stats.cursorImages=true;
        return program.cursorImages[n=="cursor_color"]=program.intern(n);
    }
    // Existing native menus use the client pixel fallback even for the
    // screen names. Only a standalone EFMI script requests desktop pixels.
    if (n.starts_with("cursor_")) {
        if (expandedDraw && n=="cursor_screen_x") return program.intern("cursor_window_x");
        if (expandedDraw && n=="cursor_screen_y") return program.intern("cursor_window_y");
        if (n=="cursor_showing") program.stats.cursorShowing=true;
        if (n=="cursor_hotspot_x" || n=="cursor_hotspot_y") program.stats.cursorHotspot=true;
    }
    if (game_value(n)>=0) program.stats.gameState=true;
    if (n.starts_with("scissor") && !native) program.stats.scissorReads=true;
    if (n.starts_with("skeleton.")) {
        if (native && n=="skeleton.pass_id") program.stats.features.posePass=true;
        else if (native && pose_field(n)) program.stats.features.poseStatus=true;
        else if (!native || (n!="skeleton.palette" && n!="skeleton.config" &&
                        n!="skeleton.current" && n!="skeleton.history" && n!="skeleton.lod" && n!="skeleton.slot"))
            throw Fault{"invalid native skeleton field"};
        program.stats.features.skeleton=true;
    }
    if (n.starts_with(materialPrefix)) {
        const auto field=SV(n).substr(materialPrefix.size());
        if (!native) throw Fault{"native material field in legacy script"};
        if (field=="main" || field=="shadow") program.stats.features.active=true;
        else if (field.starts_with(activePrefix)) {
            if (!texture_field(field) && applied_index(field.substr(activePrefix.size()))<0)
                throw Fault{"unknown active material field"};
            program.stats.features.active=true;
        } else {
            if (!texture_field(field) && parameter_index(field)<0) throw Fault{"unknown material field"};
            program.stats.features.state=true;
        }
    }
    if (auto it=locals.find(n);it!=locals.end()) return it->second;
    // The loader's own shaders have no namespace. See builtin_sections.
    if (constexpr SV builtin="builtincustomshader";n.starts_with(builtin)) {
        const auto name="customshader builtin "+n.substr(builtin.size());
        const auto id=program.intern(name);
        if (globalSections.contains(name)) undeclared.push_back({id,name});
        return id;
    }
    const auto known=program.symbols.size();
    const auto id=program.intern(qualify(space,n));
    // Only the first use of a name needs the lookup.
    if (id==known && !native && (n.front()=='$'?globalVariables.contains(n) && !space.empty():
                                 globalSections.contains(n))) undeclared.push_back({id,n});
    links.mention(id,program.symbols[id].kind);
    return id;
}
Id Compiler::expression(SV text) {
    if (text.empty()) return none;
    Parser p{*this,text};
    auto id=p.parse(); p.ws();
    if (!p.s.empty()) throw Fault{"expression suffix"};
    return id;
}
Address Compiler::address(string text,bool ranges) {
    Address a;
    if (text.starts_with(materialPrefix) && !texture_field(SV(text).substr(materialPrefix.size())))
        throw Fault{"expected material texture"};
    if (auto pos=text.find("->region(");pos!=string::npos && text.back()==')') {
        auto v=split(SV(text).substr(pos+9,text.size()-pos-10));
        if (v.size()!=2) throw Fault{"region"};
        a.offset=expression(v[0]); a.length=expression(v[1]); text.resize(pos);
    }
    if (auto pos=text.find('[');pos!=string::npos && text.back()==']') {
        const auto inner=SV(text).substr(pos+1,text.size()-pos-2);
        const auto colon=inner.find(':');
        if (ranges && trim(inner)=="*") a.last=allElements;
        else if (ranges && colon!=SV::npos) {
            a.index=expression(trim(inner.substr(0,colon)));
            a.last=expression(trim(inner.substr(colon+1)));
            if (!a.index || !a.last) throw Fault{"missing range bound"};
        } else a.index=expression(inner);
        text.resize(pos);
        if (text.starts_with("$pool")) text.erase(0,1);
        else if (text.starts_with("$\\")) {
            auto k=text.find_last_of('\\');
            if (text.substr(k+1).starts_with("pool")) text.erase(k+1,4);
            text="pool"+text.substr(1);
        }
    }
    if (a.last && (a.offset || (!text.starts_with("pool") && (a.last==allElements || !range_limit(text)))))
        throw Fault{"unsupported resource range"};
    a.name=resolve(text);
    return a;
}
Instruction Compiler::indirect_command(SV key,SV value) {
    const auto fields=split(value);
    if (fields.size()!=2 || fields[0].empty() || fields[1].empty())
        throw Fault{"expected indirect buffer and byte offset"};
    const auto src=address(fields[0]);
    const auto &name=program.symbols[src.name].name;
    bool valid;
    if (src.index) valid=name.starts_with("pool") || name=="vb" || range_limit(name)>0;
    else {
        valid=name.starts_with("resource") || name=="ib" || name=="this" || slot(name,"vb",16)>=0;
        for (SV prefix:{"vs-t","ps-t","cs-t","vs-cb","ps-cb","cs-cb","cs-u"})
            if (slot(name,prefix,range_limit(prefix))>=0) valid=true;
    }
    if (!valid) throw Fault{"invalid indirect buffer"};
    const auto offset=expression(fields[1]);
    const auto op=key=="dispatchindirect"?Op::DispatchIndirect:
        key=="drawinstancedindirect"?Op::RenderIndirect:Op::DrawIndirect;
    program.indirectSources.push_back(src);
    return {op,Id(program.indirectSources.size()-1),offset};
}

Id Compiler::arguments(SV text) {
    auto parts=split(text);
    if (parts.size()>5) throw Fault{"argument count"};
    std::array<Id,5> a{};
    for (size_t i=0;i<parts.size();++i) a[i]=expression(parts[i]);
    program.args.push_back(a);
    return Id(program.args.size()-1);
}
} // namespace ef::script
