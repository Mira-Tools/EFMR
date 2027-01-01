#include "compiler.h"
#include "entries.h"
#include "recursive.h"
#include "script/text_lines.h"
#include "script/functions.h"
#include "script/key_latch.h"
#include "script/vm/machine.h"
#include <algorithm>
#include <bit>

namespace ef::script {
// Conditions before the first section apply to the whole file, including
// nested includes. Do not resolve run-time state against an empty frame.
std::optional<bool> Compiler::include_condition(SV text) {
    try {
        auto vm=std::make_unique<Machine>();
        auto &program=vm->program;
        Compiler compiler(program);
        const auto id=compiler.expression(lower(string(text)));
        if (!id) return {};
        for (auto &expr:program.exprs) {
            if (expr.op==Code::Query || expr.op==Code::Index || expr.op==Code::Identity) return {};
            if (expr.op==Code::Func && !pure_function(expr)) return {};
            if (expr.op!=Code::Value) continue;
            const auto &name=program.symbols[expr.a].name;
            if (name=="true" || name=="false" || name.empty()) continue;
            if (name!="sli" && name!="stereo_active" && name!="stereo_available" && name!="dx12") return {};
            expr=Expr{Code::Num};
        }
        const auto result=vm->eval(id);
        if (std::isfinite(result)) return result!=0;
    } catch (const Fault &) {}
    return {};
}

static bool chord_line(SV line) {
    if (trimmed(line).starts_with(';')) return false;
    const auto [key,value]=pair_of(line);
    return (key=="key" || key=="back") && parse_chord(lower(value));
}

File read_file(const fs::path &path,const fs::path &base,const JoinedEntries &joined) {
    auto logical=path.lexically_relative(base);
    const bool native=lower(utf(path.extension()))==".efvk";
    if (native) logical.replace_extension(".ini");
    File f{lower(utf(logical)),utf(path.lexically_relative(base)),{},path.parent_path(),{},native};
    const auto found=joined.find(path);
    if (found!=joined.end())
        for (const auto &[line,part]:found->second.parts) f.parts.emplace_back(line,utf(part.lexically_relative(base)));
    TextLines in(path,found==joined.end()?nullptr:&found->second.text);
    u32 number=0;
    for (SV line;in.next(line);) {
        ++number;
        if (line.starts_with("\xef\xbb\xbf")) line.remove_prefix(3);
        auto comment=line.find(';');
        if (comment!=line.npos && line.find('"')<comment) {
            const auto end=line.find('"',line.find('"')+1);
            if (end!=line.npos && end>comment) comment=line.find(';',end+1);
        }
        // A semicolon is also a key. Only a binding that cannot be read
        // with it had a comment at the end.
        if (comment!=line.npos && !f.sections.empty() && f.sections.back().name.starts_with("key") &&
            chord_line(line)) comment=line.npos;
        line=trimmed(line.substr(0,comment));
        if (line.empty()) continue;
        if (line.front()=='[' && line.back()==']') {
            f.sections.push_back({lower(trim(SV(line).substr(1,line.size()-2)))});
            f.sections.back().header=number;
        } else if (!f.sections.empty()) {
            f.sections.back().lines.emplace_back(line);
            f.sections.back().numbers.push_back(number);
        }
        else {
            auto [key,value]=pair_of(line);
            if (key=="namespace") f.ns=lower(value);
            if (key=="condition") {
                f.enabled=Compiler::include_condition(value);
                if (!f.enabled.value_or(false)) break;
            }
        }
    }
    return f;
}

// Compile into a temporary symbol table before replacing any legacy
// entry. This pass never runs constants, shaders or file-backed resources.
string Compiler::check_native(const fs::path &base,const std::vector<fs::path> &paths,MaterialFeatures features,
                              const JoinedEntries &joined) {
    Program candidate;
    Compiler check(candidate);
    check.root=base;
    for (const auto &path:paths) {
        try {
            auto file=read_file(path,base,joined);
            if (!file.enabled) return "invalid include condition in "+utf(path.filename());
            if (!*file.enabled) continue;
            if (file.sections.empty()) return "empty "+utf(path.filename());
            check.load_file(file);
            if (candidate.stats.features.glow && !features.glow) return "missing glow capability";
            if (candidate.stats.features.cutout && !features.cutout) return "missing cutout capability";
            if (candidate.stats.features.translucentDraws && !features.translucentDraws)
                return "missing translucent-draws capability";
            if (candidate.stats.features.rain && !features.rain) return "missing rain capability";
            if (candidate.stats.features.state && !features.state) return "missing material-state capability";
            if (candidate.stats.features.active && !features.active) return "missing active-material capability";
            if (candidate.stats.features.discard && !features.discard) return "missing discard capability";
            if (candidate.stats.features.skeleton && !features.skeleton) return "missing skeleton capability";
            if (candidate.stats.features.identity && !features.identity) return "missing spatial-identity capability";
            if (candidate.stats.features.identityConfig && !features.identityConfig) return "missing identity-config capability";
            if (candidate.stats.features.identityOnly && !features.identityOnly) return "missing identity-only capability";
            if (candidate.stats.features.identityComponents && !features.identityComponents) return "missing identity-components capability";
            if (candidate.stats.features.wideIdentity && !features.wideIdentity) return "missing wide-identity capability";
            if (candidate.stats.features.identityQuery && !features.identityQuery) return "missing identity-query capability";
            if (candidate.stats.features.identityConfirmed && !features.identityConfirmed) return "missing identity-confirmed capability";
            if (candidate.stats.features.weightedBones && !features.weightedBones) return "missing weighted-bones capability";
            if (candidate.stats.features.poseStatus && !features.poseStatus) return "missing pose-status capability";
            if (candidate.stats.features.poseDependencies && !features.poseDependencies) return "missing pose-dependencies capability";
            if (candidate.stats.features.posePass && !features.posePass) return "missing pose-pass capability";
            if (candidate.stats.features.skeletonRetarget && !features.skeletonRetarget) return "missing skeleton-retarget capability";
            if (candidate.stats.features.bindCorrection && !features.bindCorrection) return "missing bind-correction capability";
            if (candidate.stats.features.shape && !features.shape) return "missing shape-keys capability";
            if (candidate.stats.features.sparseShape && !features.sparseShape) return "missing sparse-shape-keys capability";
            if (candidate.stats.features.quantizedShape && !features.quantizedShape) return "missing quantized-shape-keys capability";
            if (candidate.stats.features.proportions && !features.proportions) return "missing proportions capability";
            if (candidate.stats.features.proportionControls && !features.proportionControls)
                return "missing proportion-controls capability";
            if (candidate.stats.features.menu && !features.menu) return "missing menu capability";
            if (candidate.stats.features.menuActions && !features.menuActions) return "missing menu-actions capability";
            if (candidate.stats.features.menuInput && !features.menuInput) return "missing menu-input capability";
            if (candidate.stats.features.menuState && !features.menuState) return "missing menu-state capability";
            if (candidate.stats.features.menuPalette && !features.menuPalette) return "missing menu-palette capability";
            if (candidate.stats.features.menuVisuals && !features.menuVisuals) return "missing menu-visuals capability";
            if (candidate.stats.features.screenOpener && !features.screenOpener) return "missing screen-opener capability";
            if (candidate.stats.features.cameraFade && !features.cameraFade) return "missing camera-fade capability";
            if (candidate.stats.features.followScale && !features.followScale) return "missing follow-scale capability";
            if (candidate.stats.features.animation && !features.animation) return "missing animation capability";
            if (candidate.stats.features.animationDrivers && !features.animationDrivers) return "missing animation-drivers capability";
            if (candidate.stats.features.engineNodes && !features.engineNodes) return "missing engine-nodes capability";
            if (candidate.stats.features.engineMaterials && !features.engineMaterials) return "missing engine-materials capability";
            if (candidate.stats.features.boneRules && !features.boneRules) return "missing bone-rules capability";
            if (candidate.stats.features.engineEffects && !features.engineEffects) return "missing engine-effects capability";
            if (candidate.stats.features.prop && !features.prop) return "missing native-prop capability";
            if (candidate.stats.features.motionClock && !features.motionClock) return "missing motion-clock capability";
            if (candidate.stats.features.sound && !features.sound) return "missing native-sound capability";
            if (candidate.stats.features.uvTransform && !features.uvTransform) return "missing uv-transform capability";
            if (candidate.stats.features.dissolve && !features.dissolve) return "missing dissolve capability";
            if (candidate.stats.features.video && !features.video) return "missing video capability";
            if (candidate.stats.invalid) return "unsupported commands in "+utf(path.filename());
        } catch (const Fault &e) { return utf(path.filename())+": "+e.what; }
    }
    try {check.check_skeletons();} catch (const Fault &e) {return e.what;}
    check.link_phases();
    try {check.check_menu_commands();} catch (const Fault &e) {return e.what;}
    try {check.check_sounds();} catch (const Fault &e) {return e.what;}
    try {check.check_transitions();} catch (const Fault &e) {return e.what;}
    for (const auto &shape:candidate.shapes) {
        if (!candidate.declarations.contains(shape.base)) return "missing shape base";
        for (const auto &key:shape.keys) {
            if (!candidate.declarations.contains(key.source)) return "missing shape target";
            if (key.indices && !candidate.declarations.contains(key.indices)) return "missing shape index map";
        }
    }
    return {};
}

// A source that flows from a game SRV through named aliases to a compute
// input can outlive its staging buffer. A copy_desc destination supplies
// an extent hint for retaining uploads. It never selects the source image.
void Compiler::find_compute_inputs() {
    std::unordered_set<Id> compute,game;
    std::unordered_map<Id,std::vector<Id>> aliases;
    std::vector<Id> queue;
    for (auto &t:program.transfers) {
        if (t.description || !t.from.name) continue;
        auto &dst=program.symbols[t.to.name].name;
        auto &src=program.symbols[t.from.name].name;
        if (dst.starts_with("cs-t")) compute.insert(t.from.name);
        if (!dst.starts_with("resource") && !dst.starts_with("pool")) continue;
        if (src.starts_with("ps-t") || src.starts_with("vs-t") || src=="this") {
            if (game.insert(t.to.name).second) queue.push_back(t.to.name);
        } else if (src.starts_with("resource") || src.starts_with("pool")) {
            aliases[t.from.name].push_back(t.to.name);
        }
    }
    for (size_t i=0;i<queue.size();++i) {
        auto it=aliases.find(queue[i]);
        if (it==aliases.end()) continue;
        for (auto id:it->second) if (game.insert(id).second) queue.push_back(id);
    }
    auto literal=[&](Id id) {
        auto &e=program.exprs[id];
        return e.op==Code::Num && e.value>=1 && e.value<=16384?u32(e.value):0u;
    };
    for (const auto &t:program.transfers) {
        if (!t.description || !game.contains(t.from.name) || !compute.contains(t.from.name)) continue;
        auto it=program.declarations.find(t.to.name);
        if (it==program.declarations.end() || !it->second.image) continue;
        const auto width=literal(it->second.width),height=literal(it->second.height);
        if (width && height) program.computeExtents.insert((uint64_t(width)<<32)|height);
    }
}

// Explicit, private colour writers are distinct from saved game views,
// copy_desc targets and the native depth-copy compositor.
static size_t private_passes(const Program &p) {
    if (p.triggers.empty() && p.shaderOverrides.empty() && p.pipelinePredicates.empty()) return 0;
    size_t count=0;
    for (const auto &[_,list]:p.lists) {
        const auto &g=list.graphics;
        if (!g || g->unsupported || g->vertex.empty() || g->pixel.empty() ||
            g->target.route!=TargetRoute::Resource || g->target.references!=1 || !g->target.viewport ||
            g->target.depth || g->target.secondaryMask) continue;
        for (const auto &i:list.code) {
            if (i.op!=Op::Bind) continue;
            const auto &t=p.transfers[i.a];
            if (p.symbols[t.to.name].name!="o0") continue;
            auto it=p.declarations.find(t.from.name);
            if (it==p.declarations.end()) continue;
            if (it->second.private_color()) ++count;
            break;
        }
    }
    // A clear can be the only writer of a colour image.
    if (!count) for (const auto &command:p.clears) {
        if (command.window) continue;
        auto it=p.declarations.find(command.dest.name);
        if (it!=p.declarations.end() && it->second.private_color()) return 1;
    }
    return count;
}

// A $ variable gets a value only from a declaration or assignment (Set,
// Store), a key or preset step, a native menu field or state output, a
// palette field, a follow result, an actor route or identity result, or a
// legacy UID flag. Saved values only apply to declared persistent variables.
void Compiler::check_reads() {
    std::vector<bool> provided(program.symbols.size());
    auto give=[&](Id id){if (id<provided.size()) provided[id]=true;};
    for (const auto &[_,list]:program.lists)
        for (const auto &i:list.code) if (i.op==Op::Set || i.op==Op::Store) give(i.a);
    for (const auto &store:program.stores) if (!store.to.index) give(store.to.name);
    auto steps=[&](const Key &key){for (const auto &step:key.steps) for (const auto &[id,_]:step.values) give(id);};
    for (const auto &key:program.keys) steps(key);
    for (const auto &[_,preset]:program.presets) steps(preset.action);
    for (const auto &menu:program.menus) {
        for (auto id:menu.variables) give(id);
        for (auto id:menu.outputs) give(id);
    }
    program.animation_outputs(give);
    for (const auto &[_,palette]:program.palettes) for (auto id:palette.ids) give(id);
    for (const auto &op:program.follows) give(op.moved);
    for (const auto &q:program.identityQueries) {
        give(q.slot);
        if (q.callback) give(q.record);
    }
    for (const auto &[id,_]:program.legacyUidFlags) give(id);
    program.unprovided.clear();
    for (Id id=0;id<scalarReads.size();++id) {
        auto [file,line]=scalarReads[id].first;
        if (file==UINT32_MAX || provided[id]) continue;
        auto [path,at]=program.locate({file,line});
        program.unprovided.push_back({program.symbols[id].name,std::move(path),at});
    }
    std::sort(program.unprovided.begin(),program.unprovided.end(),[](const auto &a,const auto &b) {
        return std::tie(a.file,a.line,a.name)<std::tie(b.file,b.line,b.name);
    });
    program.stats.unprovided=program.unprovided.size();
}

// The section kinds that other files may use, plus the lists that scripts
// written for the DX11 loader take for granted.
static bool shared_section(SV name) {
    for (SV kind:{"commandlist","customshader","resource","pool"}) if (name.starts_with(kind)) return true;
    return false;
}
static const std::vector<Section> &builtin_sections() {
    static const std::vector<Section> sections{
        {"commandlistunbindallrendertargets",{"run = BuiltInCommandListUnbindAllRenderTargets"}},
        {"customshader builtin disablescissorclipping",
            {"scissor_enable = false","draw = from_caller","handling = skip"}},
        {"customshader builtin enablescissorclipping",
            {"scissor_enable = true","draw = from_caller","handling = skip"}}
    };
    return sections;
}

void Compiler::load_globals(const File &main) {
    File constants{{},main.path,{},root};
    for (const auto &section:main.sections) {
        if (shared_section(section.name)) globalSections.try_emplace(section.name,&section);
        if (section.name!="constants" || section.lines.empty()) continue;
        constants.sections.push_back(section);
        for (const auto &line:section.lines) {
            auto name=pair_of(line).first;
            bool declared=false;
            while (take(name,"global ") || take(name,"persist ") || take(name,"locked ")) declared=true;
            if (declared && name.starts_with('$')) globalVariables.insert(name);
        }
    }
    for (const auto &section:builtin_sections()) globalSections.try_emplace(section.name,&section);
    if (!constants.sections.empty()) load_file(constants);
}

// Compile the shared sections that some file really uses, then point every
// undeclared name at them. Most libraries have none.
void Compiler::resolve_globals() {
    std::unordered_map<Id,Id> targets;
    std::unordered_set<const Section *> loaded;
    // A shared section can use another one and extend the list.
    for (size_t i=0;i<undeclared.size();++i) {
        const auto [id,name]=undeclared[i];
        if (name.front()=='$') {
            if (!declaredVariables.contains(id)) targets.emplace(id,program.intern(name));
            continue;
        }
        if (program.lists.contains(id) || program.declarations.contains(id) || program.pools.contains(id)) continue;
        const auto *section=globalSections.at(name);
        if (loaded.insert(section).second) {
            File file{{},"d3dx.ini",{},root};
            file.sections.push_back(*section);
            const auto files=program.stats.files;
            load_file(file);
            program.stats.files=files;
        }
        if (const auto shared=program.intern(name);shared!=id) targets.emplace(id,shared);
    }
    if (targets.empty()) return;
    const auto move=[&](Id &id) {if (const auto it=targets.find(id);it!=targets.end()) id=it->second;};
    for (auto &[_,list]:program.lists) for (auto &op:list.code) switch (op.op) {
    case Op::Alias: case Op::Store: case Op::FilterAssign: move(op.a);move(op.b);break;
    case Op::Set: case Op::SetPool: case Op::FillPool: case Op::Call: case Op::Check: case Op::ResetLimit:
        move(op.a);break;
    default:break;
    }
    for (auto &e:program.exprs) switch (e.op) {
    case Code::Value: case Code::Index: case Code::Query: case Code::Identity: move(e.a);break;
    default:break;
    }
    for (auto &t:program.transfers) {move(t.to.name);move(t.from.name);}
    for (auto *list:{&program.textureChecks,&program.indirectSources}) for (auto &a:*list) move(a.name);
    for (auto &clear:program.clears) move(clear.dest.name);
    for (auto &store:program.stores) {move(store.to.name);move(store.from.name);}
    const auto steps=[&](Key &key) {for (auto &step:key.steps) for (auto &[id,_]:step.values) move(id);};
    for (auto &key:program.keys) steps(key);
    for (auto &[_,preset]:program.presets) steps(preset.action);
    // Packs that meet in a shared resource depend on each other.
    links.rename(move);
    // Report a read of the shared variable at its first use anywhere.
    for (auto [id,shared]:targets) if (id<scalarReads.size() && scalarReads[id].first.file!=UINT32_MAX) {
        if (scalarReads.size()<=shared) scalarReads.resize(size_t(shared)+1);
        auto &read=scalarReads[shared].first;
        if (read.file==UINT32_MAX) read=scalarReads[id].first;
        scalarReads[id].first={UINT32_MAX,0};
    }
}

// A command that names a section nobody declares does nothing, as in the
// DX11 loader, instead of taking the draw back to the original. See
// Machine::omitted for the one exception.
// Native entries keep the fault. References may precede declarations and
// aliases, so this runs after the last file.
void Compiler::drop_missing_references() {
    std::vector<bool> aliased(program.symbols.size()),written(program.symbols.size());
    for (const auto &[_,list]:program.lists) for (const auto &op:list.code) {
        if (op.op==Op::Alias) aliased[op.a]=true;
        else if (op.op==Op::ExtractConstants) written[op.b]=written[op.c]=true;
    }
    for (const auto &t:program.transfers) written[t.to.name]=true;
    for (const auto &shape:program.shapes) written[shape.destination]=true;
    const auto listed=[&](Id id) {return !id || aliased[id] || program.lists.contains(id);};
    const auto missing=[&](const Instruction &op)->Id {
        switch (op.op) {
        case Op::Call: {
            const auto kind=program.symbols[op.a].kind;
            const bool builtin=kind==Name::SaveTextures || kind==Name::RestoreTextures || kind==Name::UnbindTargets;
            return builtin || listed(op.a)?none:op.a;
        }
        case Op::Alias: return program.symbols[op.a].kind!=Name::CommandList || listed(op.b)?none:op.b;
        case Op::Preset: return program.presets.contains(op.a)?none:op.a;
        case Op::ResetLimit:
            return program.lists.contains(op.a) || program.declarations.contains(op.a) ||
                   program.copyLimits.contains(op.a)?none:op.a;
        case Op::Bind: {
            // Other slots fall back to an empty binding. Geometry that is
            // half replaced would draw the caller's vertices by new indices.
            const auto &t=program.transfers[op.a];
            if (!t.from.name || written[t.from.name]) return none;
            const auto &dst=program.symbols[t.to.name];
            if (dst.kind!=Name::Indices && !dst.name.starts_with("vb")) return none;
            return program.symbols[t.from.name].kind!=Name::Resource || program.declarations.contains(t.from.name)?
                none:t.from.name;
        }
        default: return none;
        }
    };
    for (auto &[_,list]:program.lists) {
        if (list.native) continue;
        for (size_t pc=0;pc<list.code.size();++pc) {
            const auto id=missing(list.code[pc]);
            if (!id) continue;
            list.code[pc]={Op::Missing,id};
            ++program.stats.missingReferences;
            const auto [path,line]=program.locate(list.source);
            ++program.failures["missing "+program.symbols[id].name+", left out of "+path+":"+std::to_string(line)];
        }
    }
}

// DX11 runs overrides of one hash and priority by name, this runtime by
// file and position. List the pairs that swap places and can both match a
// draw. Only those that share a variable or a slot really notice.
void Compiler::note_override_order() {
    for (const auto &[hash,rules]:program.triggers) {
        if (!hash || rules.size()<2) continue;
        for (size_t i=0;i<rules.size();++i) for (size_t j=i+1;j<rules.size();++j) {
            const auto &a=rules[i],&b=rules[j];
            if (a.priority!=b.priority) break;
            const auto first=overrideNames.find(a.command),second=overrideNames.find(b.command);
            if (first==overrideNames.end() || second==overrideNames.end() || first->second<=second->second) continue;
            const auto apart=[](const DrawTest &x,const DrawTest &y) {
                return x.op==DrawTest::Equal && y.op==DrawTest::Equal && x.value!=y.value;
            };
            const auto &x=a.range,&y=b.range;
            if (apart(x.indices,y.indices) || apart(x.first,y.first) || apart(x.base,y.base) || apart(x.instances,y.instances) ||
                apart(x.start,y.start) || apart(x.vertices,y.vertices)) continue;
            program.reordered.push_back({hash,first->second,second->second,program.lists.at(a.command).source,
                                         program.lists.at(b.command).source});
        }
    }
    std::sort(program.reordered.begin(),program.reordered.end(),[](const auto &a,const auto &b) {
        return std::tie(a.hash,a.first,a.second)<std::tie(b.hash,b.first,b.second);
    });
    program.stats.reorderedOverrides=program.reordered.size();
}

// A section whose first unconditional commands contain one that could not
// be compiled fails on every draw. Knowing this up front saves a draw with
// several sections from running them all twice.
void Compiler::find_broken_triggers() {
    std::unordered_set<Id> aliased;
    for (const auto &[_,list]:program.lists)
        for (const auto &op:list.code) if (op.op==Op::Alias) aliased.insert(op.a);
    const auto reason=[&](auto &&self,Id id,unsigned depth)->Id {
        const auto found=program.lists.find(id);
        if (depth>8 || aliased.contains(id) || found==program.lists.end()) return none;
        const auto &code=found->second.code;
        for (size_t pc=0;pc<code.size();++pc) {
            const auto &op=code[pc];
            if (op.op==Op::Invalid) return op.a;
            if (op.op==Op::Branch && op.c) return op.c;
            if (op.op==Op::Branch || op.op==Op::BranchInstances || op.op==Op::Jump || op.op==Op::Abort ||
                op.op==Op::Check || op.op==Op::CheckRange || op.op==Op::CheckPixels) return none;
            if (op.op!=Op::Call) continue;
            if (op.c==PostOnly) return none;
            // A callee may abort, or not run at all once its limit is used up.
            const auto callee=program.lists.find(op.a);
            if (callee==program.lists.end()) continue;
            if (callee->second.executions.maximum) return none;
            if (const auto fault=self(self,op.a,depth+1)) return fault;
            for (const auto &inner:callee->second.code)
                if (inner.op==Op::Abort || inner.op==Op::Call) return none;
        }
        return none;
    };
    for (auto &[_,rules]:program.triggers) for (auto &t:rules) t.broken=reason(reason,t.command,0);
}

// Only specialize after resolving pass IDs and projecting the post lists.
// Keep variable IDs live so writes and per-expression proportion defaults
// are visible without classifying each operand by name on every read.
static void specialize_reads(Program &p) {
    for (auto &e:p.exprs) if (e.op==Code::Value) {
        const auto &s=p.symbols[e.a];
        if (!s.passId && (s.name.starts_with('$') || s.name.starts_with('#'))) e.op=Code::Scalar;
    }
    // Unrolled instance loops test "instance_count > N" before each body.
    // Follow only false edges to equal or larger literal thresholds. Keep
    // every true path and independent entry point intact.
    for (auto &[_,list]:p.lists) {
        auto &code=list.code;
        for (size_t pc=code.size();pc>0;) {
            auto &i=code[--pc];
            if (i.op!=Op::Branch || i.c || i.b<=pc) continue;
            const auto &e=p.exprs[i.a];
            if (e.op!=Code::Gt || p.exprs[e.b].op!=Code::Num) continue;
            const auto &lhs=p.exprs[e.a];
            if (lhs.op!=Code::Value || p.symbols[lhs.a].name!="instance_count") continue;
            i.op=Op::BranchInstances;
            i.a=e.b;
            if (i.b>=code.size()) continue;
            const auto &next=code[i.b];
            if (next.op==Op::BranchInstances && p.exprs[next.a].value>=p.exprs[i.a].value) {
                i.b=next.b;
                i.c=next.c+1;
            }
        }
    }
}

// Run after phase projection, copy-limit discovery and graphics analysis.
// Keep each source instruction in place so every jump and implicit post
// still has the same entry point and command budget.
static void specialize_operands(Program &p) {
    const bool exactImages=!p.bufferCommands && p.imageCommands.empty();
    for (auto &[_,list]:p.lists) {
        auto &code=list.code;
        for (size_t pc=0;pc<code.size();++pc) {
            auto &i=code[pc];
            if (i.op==Op::Set && !i.c) {
                const auto &e=p.exprs[i.b];
                const auto &s=p.symbols[i.a];
                if (e.op==Code::Num && std::isfinite(e.value) && s.kind==Name::Scalar && !s.persist && !s.passId)
                    i={Op::SetLiteral,i.a,std::bit_cast<u32>(e.value)};
            } else if (i.op==Op::Bind) {
                const auto &t=p.transfers[i.a];
                if (t.to.last || t.to.index || t.to.offset) continue;
                const auto &dst=p.symbols[t.to.name];
                if (!t.from.name && dst.kind==Name::Resource)
                    i={Op::ClearBinding,i.a,t.to.name,Id(t.unlessNull)};
                else if (!t.copy && !t.description && !t.from.index && !t.from.offset && !t.from.last &&
                         p.copyLimits.empty() && p.symbols[t.from.name].kind==Name::Resource &&
                         (dst.kind==Name::Vertices || dst.kind==Name::Indices))
                    i={Op::BindGeometry,i.a,t.from.name,dst.kind==Name::Indices?16u:dst.slot};
            } else if (exactImages && i.op==Op::Check && !i.b && p.symbols[i.a].kind==Name::PixelViews) {
                // Only the first check owns the shortcut. A callback may
                // rebind any later slot, requiring the ordinary sequence.
                const auto first=p.symbols[i.a].slot;
                size_t n=1;
                while (pc+n<code.size()) {
                    const auto &next=code[pc+n];
                    if (next.op!=Op::Check || next.b || next.c!=i.c) break;
                    const auto &s=p.symbols[next.a];
                    if (s.kind!=Name::PixelViews || s.slot!=first+n) break;
                    ++n;
                }
                if (n>=4) { i.op=Op::CheckPixels; i.b=Id(n); }
                pc+=n-1;
            }
        }
    }
}

void Compiler::load(const fs::path &mods,std::stop_token stop) {
    root=fs::absolute(mods).parent_path();
    RecursiveIncludes search(fs::absolute(mods),choices);
    links.active=true;
    modsFolder=lower(utf(fs::absolute(mods).filename()));
    load_globals(*search.main);
    search.walk([&](const File &file) {
        const auto first=program.keys.size();
        load_file(file);
        // Leave the compiled actions and their control indices intact.
        // Releasing both bindings also frees conflicting runtime shortcuts.
        if (first==program.keys.size()) return;
        bool silent=search.entries.menu_only(file.dir);
        if (file.pack!=Pack::none) {
            auto &pack=search.packs[file.pack];
            pack.bindings+=u32(program.keys.size()-first);
            if (const auto chosen=choices.keys.find(lower(pack.path));chosen!=choices.keys.end()) silent=!chosen->second;
        }
        if (silent) for (auto i=first;i<program.keys.size();++i) {
            program.keys[i].forward.chords.clear();
            program.keys[i].back.chords.clear();
        }
    },stop);
    if (stop.stop_requested()) return;
    // Legacy material callbacks must be scoped by their own file first.
    program.stats.nativeTranslucency|=program.stats.features.translucentDraws;
    program.userConfig=std::move(search.userConfig);
    program.packs=std::move(search.packs);
    auto &entries=search.entries;
    program.stats.fallbackPacks=entries.warnings.size();
    for (auto &warning:entries.warnings) ++program.failures["native fallback "+warning];
    for (auto &file:search.invalidConditions) ++program.failures["invalid include condition in "+file];
    resolve_globals();
    links.finish(program);
    drop_missing_references();
    link_phases();
    find_broken_triggers();
    find_compute_inputs();
    find_iterations();
    check_reads();
    specialize_reads(program);
    if (program.bufferCommands) {
        program.stats.shaderPredicates+=indexChecks.size();
        for (auto &rule:indexChecks) program.predicates.push_back(std::move(rule));
    }
    std::stable_sort(program.predicates.begin(),program.predicates.end(),
        [](const auto &a,const auto &b){return a.name<b.name;});
    program.pipelinePredicates.clear();
    for (const auto &p:program.predicates) {
        if (p.materialScope || p.single || p.fade || p.compositePoint) continue;
        if (p.commands.before || p.commands.after) program.pipelinePredicates.push_back(p);
    }
    program.stats.privatePasses=private_passes(program);
    std::stable_sort(program.bufferRules.begin(),program.bufferRules.end(),
        [](const auto &a,const auto &b){return a.priority<b.priority;});
    for (auto &[hash,v]:program.triggers)
        std::stable_sort(v.begin(),v.end(),[](auto &a,auto &b){return a.priority<b.priority;});
    note_override_order();
    program.imageCommands.clear();
    if (auto it=program.triggers.find(0);it!=program.triggers.end())
        for (const auto &t:it->second)
            if (t.post || !program.lists.at(t.command).code.empty()) program.imageCommands.push_back(t);
    specialize_operands(program);
    program.specialize();
    // These grew with every file. Nothing is added to them after the load.
    program.exprs.shrink_to_fit();
    program.transfers.shrink_to_fit();
    program.args.shrink_to_fit();
}
} // namespace ef::script
