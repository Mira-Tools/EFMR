#include "compiler.h"
#include "post_flow.h"
#include "script/material_fields.h"
#include "target.h"
#include "verified_shader.h"
#include <algorithm>

namespace ef::script {
// The reviewed high-resolution printer has the same line and glyph ABI
// as EFMI Core, with a 1024 x 384 atlas and four-tap pixel interpolation.
// Check the complete source including all stages. Only CRLF may vary.
static bool linear_printer(const fs::path &path) {
    if (path.filename()!=L"hover_label_text_printer.hlsl") return false;
    constexpr std::array<unsigned char,32> expected{
        0x3a,0x33,0x9c,0xb8,0x75,0xcf,0xfa,0x62,0x59,0xe9,0x06,0x7c,0x1a,0x25,0x6c,0xde,
        0x0b,0xa2,0xb7,0x52,0x45,0xfe,0xa3,0x8f,0x0d,0xec,0xa0,0x72,0xe5,0xb4,0xf2,0xaa
    };
    return verified_shader(path,expected);
}

static bool linear_text_draw(const List &list,const fs::path &gs) {
    if (list.vertex!=gs || list.pixel!=gs || !list.graphics) return false;
    const auto &target=list.graphics->target;
    static const std::vector<std::pair<string,string>> states{
        {"depth_clip_enable","false"},{"cull","none"},
        {"blend","add one inv_src_alpha"},{"topology","point_list"}
    };
    return target.route==TargetRoute::BackBuffer && target.viewport && !target.references &&
        !target.secondaryMask && list.graphics->states==states && linear_printer(gs);
}

struct CopyOptions {
    bool copy{},description{},reference{},unlessNull{};
    bool consume(SV word) {
        if (word=="ref" || word=="reference") reference=true;
        // Every source here has a single sample.
        else if (word=="copy" || word=="resolve_msaa") copy=true;
        else if (word=="copy_desc" || word=="copy_description") description=true;
        else if (word=="unless_null") unlessNull=true;
        // XXMI drops the command's cached D3D view after binding. A VM
        // transfer only stores addresses and resolves a fresh view each time.
        // The shader decides between a typed and a raw view, nothing is
        // stereoscopic, and only a target can set the viewport.
        else if (word!="no_view_cache" && word!="raw" && word!="mono" && word!="set_viewport") return false;
        return true;
    }
};

static CopyOptions copy_options(string &source) {
    CopyOptions flags;
    // Options can appear on either side of the operand. Leave whitespace
    // inside resource names, pool expressions and ->Region() untouched.
    SV text=source;
    while (true) {
        auto i=text.find_first_of(" \t");
        if (i==SV::npos || !flags.consume(text.substr(0,i))) break;
        text.remove_prefix(text.find_first_not_of(" \t",i));
    }
    while (true) {
        auto i=text.find_last_of(" \t");
        if (i==SV::npos || !flags.consume(text.substr(i+1))) break;
        text=text.substr(0,text.find_last_not_of(" \t",i)+1);
    }
    if (text.size()!=source.size()) source.assign(text);
    return flags;
}

// The words in front of an operand that no option claimed. Only the first
// segment of a namespace may contain spaces.
static SV unknown_option(SV source) {
    const auto space=source.find_first_of(" \t");
    if (space==SV::npos || source.find_first_of("\\[(")<space) return {};
    return source.substr(0,space);
}

static bool implicit_copy(SV dst,SV src) {
    // Unqualified assignments follow the same ownership rules as the
    // D3D command lists: fetch into private storage, bind it by reference.
    if (src.empty() || src=="null") return false;
    if (dst.starts_with("resource") || dst.starts_with("pool")) return true;
    if (src.starts_with("resource") || dst=="o0" || dst=="o1") return false;
    auto category=[](SV name) {
        if (name.starts_with("vb")) return SV("vb");
        if (name.size()>3 && name[2]=='-') {
            if (name.substr(3).starts_with("cb")) return SV("cb");
            if (name[3]=='t') return SV("srv");
            if (name[3]=='u') return SV("uav");
        }
        return name;
    };
    const auto type=category(dst);
    if (type=="srv" && (src=="iniparams" || src=="cursor_mask" || src=="cursor_color")) return false;
    return type!=category(src);
}

// Settings of the D3D11 resource behind a hash. A replacement draws its own
// buffers here, so there is nothing to enlarge, convert or keep readable.
static bool resource_setting(SV key) {
    constexpr SV names[]={"override_vertex_count","override_byte_stride","uav_byte_stride","format","width","height",
                          "width_multiply","height_multiply","iteration","expand_region_copy","deny_cpu_read"};
    return std::find(std::begin(names),std::end(names),key)!=std::end(names);
}

// Slots of stages that the game's own pipelines do not have.
static bool absent_stage(SV key) {
    return key.starts_with("hs-") || key.starts_with("ds-") || key.starts_with("gs-cb") || slot(key,"so",4)>=0;
}

void Compiler::compile(Id id,const Section &section,const fs::path &dir,bool after) {
    auto &list=program.lists[id];
    auto &code=list.code;
    const auto first=code.size();
    list.custom=section.name.starts_with("customshader");
    list.pack=links.pack;
    list.native|=native;
    if (first==0) list.source={sourceFile,section.header};
    if (!after) locals.clear();
    if (!after && list.custom) graphics_pass(list,section,dir);
    struct Block { size_t test; std::vector<size_t> ends; };
    std::vector<Block> blocks;
    auto bad=[&](string why) {
        ++program.stats.invalid;
        ++program.failures["syntax "+why];
        code.push_back({Op::Invalid,program.intern(why)});
    };
    for (size_t at=0;at<section.lines.size();++at) {
        const auto &raw=section.lines[at];
        if (at<section.numbers.size()) sourceLine=section.numbers[at];
        string line=lower(raw);
        const bool postLine=take(line,"post ");
        const bool preLine=take(line,"pre ");
        const auto phase=preLine || postLine?Together:after?PostOnly:Inherit;
        if (postLine!=after && !line.starts_with("if ") && !line.starts_with("elif ") &&
            !line.starts_with("else") && line!="endif") {
            if (phase!=PostOnly) continue;
            const auto [key,value]=pair_of(line);
            if (key!="checktextureoverride" && !(key=="run" && value.starts_with("commandlist")) &&
                !(key=="handling" && value=="abort")) continue;
        }
        try {
            if (take(line,"if ")) {
                blocks.push_back({code.size(),{}});
                auto condition=expression(line);
                code.push_back({Op::Branch,condition});
                continue;
            }
            if (line=="else" || line.starts_with("else if ") || line.starts_with("elif ")) {
                if (blocks.empty()) throw Fault{"unpaired else"};
                auto &b=blocks.back();
                if (b.test>=code.size()) throw Fault{"invalid branch"};
                b.ends.push_back(code.size());
                code.push_back({Op::Jump});
                code[b.test].b=Id(code.size());
                if (line=="else") b.test=SIZE_MAX;
                else {
                    if (!take(line,"else if ")) take(line,"elif ");
                    b.test=code.size();
                    code.push_back({Op::Branch,expression(line)});
                }
                continue;
            }
            if (line=="endif") {
                if (blocks.empty()) throw Fault{"unpaired endif"};
                auto &b=blocks.back();
                if (b.test<code.size()) code[b.test].b=Id(code.size());
                for (auto pos:b.ends) code[pos].a=Id(code.size());
                blocks.pop_back();
                continue;
            }
            auto [key,value]=pair_of(line);
            // A cleared assignment leaves its target alone. Only a
            // declaration means something without a value.
            if (!native && value.empty() && line.find('=')!=string::npos && !key.starts_with("local ") &&
                !key.starts_with("global ") && !key.starts_with("persist ")) continue;
            if (!native && section.name.starts_with("textureoverride") && resource_setting(key)) {
                if (!after) ++program.stats.ignoredSettings;
                continue;
            }
            if (!native && absent_stage(key)) continue;
            // The loader draws its own overlay, and upscaling has its own setting.
            if (!native && key=="special" && (value=="draw_3dmigoto_overlay" || value=="upscaling_switch_bb")) continue;
            // D3D frame analysis is inactive in the Vulkan interpreter.
            if (!native && (key=="analyse_options" || key=="dump")) continue;
            if (!native && section.name.starts_with("shaderoverride") && (key=="hash_vulkan" || key=="hash_dx12")) continue;
            if (key=="hash" || key.starts_with("match_") || key=="filter_index" ||
                key=="allow_duplicate_hash" || key=="priority" || key=="condition" ||
                ((key=="only_when" || key=="model" || key=="depth_filter" || key=="disable_scissor") &&
                 section.name.starts_with("shaderoverride"))) continue;
            if (native && (key=="palette.layout" || key=="palette.draw")) {
                if (section.name!="present" && !section.name.starts_with("commandlist"))
                    throw Fault{"expected palette in Present or a command list"};
                code.push_back(palette_command(key=="palette.draw",pair_of(raw).second,dir));
            } else if (native && key=="drawindexed.translucent") {
                if (!section.name.starts_with("textureoverride") && !section.name.starts_with("commandlist") &&
                    !section.name.starts_with("shaderoverride")) throw Fault{"translucent draw outside a draw list"};
                code.push_back(translucent_draw(value));
            } else if (native && (key=="height" || key=="head")) {
                code.push_back(load_proportions(key=="head",value));
            } else if (native && (key=="follow" || key=="follow_anchor")) {
                if (section.name=="present" || section.name=="constants" || section.name.starts_with("key"))
                    throw Fault{"follow outside a draw"};
                code.push_back(load_follow(key=="follow_anchor",value));
            } else if (native && (key=="shape" || key=="shape.sparse" || key=="shape.quantized")) {
                code.push_back(load_shape(value,key));
            } else if (native && (key=="skeleton.lookup" || key=="skeleton.route")) {
                if (section.name=="present" || section.name=="constants" || section.name.starts_with("key") ||
                    (key=="skeleton.route" && after)) throw Fault{"identity query outside a draw"};
                code.push_back(identity_query(value,key=="skeleton.route"));
            } else if (native && key=="skeleton.require") {
                auto fields=split(value);
                if (section.name=="present" || section.name=="constants" || section.name=="key" ||
                    fields.empty() || fields.size()>3 || fields.front().empty() || fields.back().empty() ||
                    (fields.size()==3 && fields.back()!="keep")) throw Fault{"invalid pose dependency"};
                const bool keep=fields.back()=="keep";
                if (keep) fields.pop_back();
                if (fields.empty()) throw Fault{"invalid pose dependency"};
                code.push_back({Op::RequirePose,expression(fields[0]),fields.size()==2?expression(fields[1]):none,Id(keep)});
                program.stats.features.poseDependencies=true;
            } else if (native && key=="skeleton.retarget") {
                const auto index=number(value);
                if (section.name=="present" || section.name=="constants" || section.name.starts_with("key") || index<0)
                    throw Fault{"invalid retarget command"};
                code.push_back({Op::RetargetPose,u32(index)});
                program.stats.features.skeletonRetarget=true;
            } else if (native && (key=="skeleton" || key=="skeleton.observe")) {
                if (section.name=="present" || section.name=="constants" || section.name=="key")
                    throw Fault{"skeleton outside a draw"};
                auto op=import_skeleton(value);
                if (key=="skeleton.observe")
                    program.imports.at(op.a).observe=program.stats.features.poseStatus=true;
                code.push_back(op);
            } else if ((native && (key=="material" || key.starts_with("material."))) || moved_index(key)>=0) {
                if (section.name=="present" || section.name=="constants" || section.name=="key")
                    throw Fault{"material outside a draw"};
                code.push_back(material_command(key,std::move(value)));
            } else if (native && key=="transition") {
                if (section.name=="present" || section.name=="constants" || section.name.starts_with("key"))
                    throw Fault{"transition outside a draw"};
                code.push_back(transition_command(value));
            } else if (native && (key=="sound.play" || key=="sound.stop")) {
                code.push_back(sound_command(key=="sound.stop",value));
            } else if (key=="run") {
                code.push_back({Op::Call,resolve(value),0,value.starts_with("commandlist")?phase:Inherit});
            } else if (key=="preset" || key=="exclude_preset") {
                if (value.empty()) throw Fault{"missing preset"};
                if (!value.starts_with("preset")) value="preset"+value;
                code.push_back({Op::Preset,resolve(value),u32(key=="exclude_preset")});
            } else if (key=="handling" && value=="abort") {
                code.push_back({Op::Abort});
            } else if (key=="reset_per_frame_limits") {
                if (!value.starts_with("resource") && !value.starts_with("customshader"))
                    throw Fault{"invalid reset target"};
                code.push_back({Op::ResetLimit,resolve(value)});
            } else if (key=="handling" && value=="skip") {
                // Annotate just the validated command in this file. Other
                // Mods using the same geometry keep their own behaviour.
                const auto found=uidSkips.find(&raw);
                code.push_back({Op::Skip,found==uidSkips.end()?0u:found->second});
            }
            else if ((key=="draw" || key=="drawinstanced") && value=="from_caller") code.push_back({Op::Caller});
            else if (key=="draw" && value=="auto") code.push_back({Op::AutoVertices});
            else if (key=="drawindexed" || key=="drawindexedinstanced" || key=="dispatch") {
                const auto op=key=="dispatch"?Op::Dispatch:key=="drawindexed"?Op::Draw:Op::Instanced;
                if (value=="auto" && op!=Op::Dispatch) {
                    code.push_back({op==Op::Instanced?Op::AutoInstanced:Op::AutoIndexed});
                } else {
                    if (value=="from_caller" && op!=Op::Dispatch)
                        value=op==Op::Instanced?"index_count,instance_count,first_index,first_vertex,first_instance":
                            "index_count,first_index,first_vertex";
                    code.push_back({op,arguments(value)});
                }
            } else if (key=="drawindexedinstancedindirect" || key=="drawinstancedindirect" || key=="dispatchindirect") {
                code.push_back(indirect_command(key,value));
            } else if (key=="checktextureoverride") {
                auto a=address(value,true);
                const auto &name=program.symbols[a.name].name;
                if (name.starts_with("pool") && !a.index && !a.last) throw Fault{"missing pool element"};
                if (a.last) {
                    if (!range_limit(name) && !name.starts_with("pool"))
                        throw Fault{"unsupported texture check range"};
                    program.textureChecks.push_back(a);
                    code.push_back({Op::CheckRange,Id(program.textureChecks.size()-1),0,phase});
                } else code.push_back({Op::Check,a.name,a.index,phase});
            } else if (key=="store" || (key=="store_async" && !native)) {
                auto p=split(value);
                if (p.size()!=3 || !p[0].starts_with('$')) throw Fault{"store"};
                const auto dst=address(p[0]),src=address(p[1]);
                if (dst.index || src.index || src.offset) {
                    program.stores.push_back({dst,src,expression(p[2])});
                    code.push_back({Op::StoreElement,Id(program.stores.size()-1)});
                } else code.push_back({Op::Store,dst.name,src.name,expression(p[2])});
            } else if (key=="clear") {
                code.push_back(clear_command(std::move(value),section.name=="present"));
            } else if (key.starts_with("filter")) {
                const auto flags=copy_options(value);
                if ((!value.starts_with("filter") && value!="null") || flags.description || flags.unlessNull ||
                    (flags.copy && flags.reference)) throw Fault{"filter assignment"};
                code.push_back({Op::FilterAssign,resolve(key),resolve(value),u32(flags.copy)});
            } else if (key.starts_with("commandlist") || (key.starts_with("pool") && key.find('[')==string::npos)) {
                if (!take(value,"ref ")) take(value,"reference ");
                // A pool only takes a reference here, not copy_desc.
                if (const auto option=unknown_option(value);!native && !option.empty())
                    throw Fault{"unknown option "+string(option.substr(0,40))};
                code.push_back({Op::Alias,resolve(key),resolve(value)});
            } else if (key.starts_with("vb") && key.find("->elementoffset(")!=string::npos) {
                bad("element offset");
            } else if (key.starts_with("vb") && key.find("->elementformat(")!=string::npos) {
                if (key.starts_with("vb2->elementformat(blendindices") && value.ends_with("r16g16b16a16_uint"))
                    code.push_back({Op::Wide});
                else bad("element format");
            } else if (key=="max_executions_per_frame" && list.custom) {
                const int count=number(value);
                if (count<0) throw Fault{"invalid shader execution limit"};
                list.executions.maximum=u32(count);
            } else if (key=="cs") {
                if (value=="null") continue;
                auto file=pair_of(raw).second;
                list.shader=locate_file(dir,file);
                list.core=inside(root/"Core"/"EFMI"/"Shaders",list.shader);
                list.kernel=list.core?core_kernel(list.shader):CoreKernel::Unknown;
                list.textLayout=list.core && lower(utf(list.shader.filename()))=="textprinter.hlsl";
                if (!expandedDraw && !list.core && linear_printer(list.shader)) list.textLayout=true;
            } else if (key=="gs" && value!="null" && list.custom) {
                auto shader=locate_file(dir,pair_of(raw).second);
                list.textDraw=inside(root/"Core"/"EFMI"/"Shaders",shader) && lower(utf(shader.filename()))=="textprinter.hlsl";
                list.linearText=!expandedDraw && !list.textDraw && linear_text_draw(list,shader);
                list.textDraw|=list.linearText;
            } else if (key=="draw" || key=="drawinstanced") {
                code.push_back({Op::Render,arguments(value),u32(key=="drawinstanced")});
            } else if (key.starts_with('$') || key.starts_with("local ") || key.starts_with("global ") ||
                       key.starts_with("persist ") || key.starts_with("locked ") || param_index(key)>=0) {
                // The words before a declaration may have any order.
                bool local=false,global=false,keep=false;
                while (true) {
                    if (take(key,"local ")) local=true;
                    else if (take(key,"global ")) global=true;
                    else if (take(key,"persist ")) keep=true;
                    else if (!take(key,"locked ")) break;
                }
                // Older backends see an ordinary, zero-initialised variable.
                // Only this declaration in a legacy [Constants] opts in.
                const bool passId=!native && !local && global && section.name=="constants" &&
                    key=="$efvk_pass_id" && (value=="0" || value=="0.0");
                if (local) locals[key]=program.intern("#"+std::to_string(id)+key);
                auto dst=address(key,true);
                if (dst.last && dst.last!=allElements) throw Fault{"variable pool range"};
                if (passId) program.symbols[dst.name].passId=program.stats.features.posePass=true;
                if (keep) program.symbols[dst.name].persist=true;
                if (global) links.define(dst.name);
                if ((global || keep) && globalVariables.contains(key)) declaredVariables.insert(dst.name);
                const auto op=dst.last?Op::FillPool:dst.index?Op::SetPool:Op::Set;
                const bool initial=op==Op::Set && global && section.name=="constants" && !after;
                // Null gives every element of a pool its declared default.
                if (op==Op::FillPool && value=="null") {
                    code.push_back({op,dst.name,none,1u});
                    continue;
                }
                code.push_back({op,dst.name,expression(value),initial?1u:dst.index});
            } else if (key.starts_with("resource") || key.starts_with("pool") || key.starts_with("vb") ||
                       key=="ib" || key=="this" || key.starts_with("ps-") || key.starts_with("vs-") ||
                       key.starts_with("cs-") || key.starts_with("gs-t") || key.starts_with("o[") || slot(key,"o",8)>=0 || key=="od") {
                if (list.custom && value!="null" && (slot(key,"o",8)>=0 || key=="od") &&
                    list.graphics && list.graphics->redirected) {
                    auto operand=target_operand(value);
                    if (operand.route==TargetRoute::BackBuffer) {
                        code.push_back({Op::BindBackBuffer});
                        continue;
                    }
                    if (operand.route!=TargetRoute::Resource) continue; // rejected at the invocation boundary
                    value="ref "+value;
                }
                auto [copy,description,reference,unlessNull]=copy_options(value);
                if (const auto option=unknown_option(value);!native && !option.empty())
                    throw Fault{"unknown option "+string(option.substr(0,40))};
                // The window's image is a target only. An empty binding in
                // its place would draw something else without a word.
                if (!native && (value=="bb" || value=="r_bb" || value=="f_bb"))
                    throw Fault{"back buffer as a source"};
                if (key.starts_with("ps-t[") && key.ends_with(']')) {
                    auto filter=trim(SV(key).substr(5,key.size()-6));
                    if (filter.starts_with("filter")) {
                        auto src=address(value,true);
                        if (src.last || src.offset || description || (copy && reference)) throw Fault{"filter source"};
                        program.transfers.push_back({{resolve(filter)},src,copy,false,unlessNull});
                        code.push_back({Op::FilterSlots,Id(program.transfers.size()-1)});
                        program.stats.textureFiltering=true;
                        continue;
                    }
                }
                const auto dst=[&] {
                    const PackLinks::Filling filling(links);
                    return address(key,true);
                }();
                const auto src=address(value,true);
                // A shader writes what these registers refer to.
                if (const auto kind=program.symbols[dst.name].kind;src.name &&
                    (kind==Name::ComputeOutputs || kind==Name::Output || kind==Name::Depth)) links.fill(src.name);
                const bool pool=key.starts_with("pool");
                if (dst.last || src.last) {
                    const bool otherPool=value.starts_with("pool");
                    if (!dst.last || src.last==allElements || src.offset ||
                        (dst.last==allElements && src.last) ||
                        (pool && dst.last!=allElements && !src.last) ||
                        (!pool && (src.last?!otherPool:src.name && !value.starts_with("resource"))))
                        throw Fault{"invalid resource range pair"};
                    if (!description && !reference && pool) copy=true;
                } else if (!copy && !description && !reference) copy=implicit_copy(key,value);
                program.transfers.push_back({dst,src,copy,description,unlessNull});
                code.push_back({Op::Bind,Id(program.transfers.size()-1)});
            } else if (list.custom && (key=="vs" || key=="ps" || key=="hs" || key=="ds" || key=="gs" ||
                                       graphics_state(key))) continue;
            // Legacy command lists may contain unmarked headings and
            // separators. Unknown assignments and native entries stay strict.
            else if (!key.empty() && (native || line.find('=')!=string::npos || key=="if" ||
                     key=="elif" || key.starts_with("else") || key.starts_with("endif")))
                bad("unsupported "+key.substr(0,50));
        } catch (const Fault &e) {
            if (!blocks.empty() && blocks.back().test==code.size()) {
                code.push_back({Op::Branch,0});
                code.back().c=program.intern(e.what);
            } else bad(e.what+" in "+line.substr(0,80));
        }
    }
    if (!blocks.empty()) { code.resize(first); bad("unterminated condition"); }
    if (after) prune_post_branches(code,first);
    program.stats.actions+=code.size()-first;
}
} // namespace ef::script
