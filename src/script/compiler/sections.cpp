#include "compiler.h"
#include "uid/legacy.h"
#include <algorithm>
#include <cstdlib>

namespace ef::script {
static bool command_section(SV name) {
    return name.starts_with("commandlist") || name.starts_with("customshader") ||
        name=="present" || name=="constants" || name.starts_with("textureoverride");
}

static bool has_post(const Section &s) {
    return std::any_of(s.lines.begin(),s.lines.end(),[](const auto &l) {
        const auto line=lower(l);
        if (line.starts_with("post ")) return true;
        if (!line.starts_with("handling")) return false;
        const auto [key,value]=pair_of(line);
        return key=="handling" && value=="abort";
    });
}

string Compiler::section_site(const Section &s) const {
    return s.name+" ("+program.locate({sourceFile,s.header}).first+")";
}

fs::path Compiler::locate_file(const fs::path &dir,const string &file) {
    auto path=asset(root,dir,file);
    if (native || dir==root) return path;
    // Mods\Name\part.buf means the loader directory unless the script has a
    // Mods folder of its own. Compare names first. Nearly every path is
    // relative to its script and needs no disk access here.
    if (!rootEntries) {
        rootEntries.emplace();
        std::error_code ec;
        for (fs::directory_iterator it(root,ec),end;!ec && it!=end;it.increment(ec))
            rootEntries->insert(lower(utf(it->path().filename())));
    }
    auto name=lower(file);
    if (name.starts_with(".\\") || name.starts_with("./")) name.erase(0,2);
    if (!rootEntries->contains(name.substr(0,name.find_first_of("\\/")))) return path;
    std::error_code ec;
    if (!path.empty() && fs::is_regular_file(path,ec)) return path;
    auto other=asset(root,root,file);
    return !other.empty() && fs::is_regular_file(other,ec)?other:path;
}

// The folder of the manifest that a native script belongs to.
static fs::path package_folder(fs::path dir,const fs::path &root) {
    std::error_code ec;
    for (auto at=dir;inside(root,at) && at!=root;at=at.parent_path())
        if (fs::is_regular_file(at/"ef-vulkan.mod",ec)) return at;
    return dir;
}

void Compiler::load_resource(const Section &s,const fs::path &dir) {
    const auto id=resolve(s.name);
    auto &d=program.declarations[id];
    if (native && std::any_of(s.lines.begin(),s.lines.end(),[](const string &line) {
            const auto [key,value]=pair_of(line);
            return key=="type" && lower(value)=="video";
        })) {
        d.video=d.image=true;
        program.stats.features.video=true;
        try {
            for (size_t i=0;i<s.lines.size();++i) {
                if (i<s.numbers.size()) sourceLine=s.numbers[i];
                const auto [key,value]=pair_of(s.lines[i]);
                if (key=="type") continue;
                if (value.empty()) throw Fault{"missing video setting"};
                if (key=="filename") d.path=asset(root,dir,value);
                else if (key=="format") {
                    auto format=lower(value);
                    take(format,"dxgi_format_");
                    d.viewFormat=format_code(format);
                    // The two readings of its stored bytes.
                    if (d.viewFormat!=87 && d.viewFormat!=91) throw Fault{"unsupported video format"};
                } else if (key=="loop") d.loop=expression(lower(value)=="on"?"1":lower(value)=="off"?"0":lower(value));
                else if (key=="time") d.time=expression(lower(value));
                else throw Fault{"unknown video setting"};
            }
            // Media Foundation opens it. Nothing but this package's own file.
            if (d.path.empty() || !inside(package_folder(dir,root),d.path)) throw Fault{"video outside of its package"};
        } catch (const Fault &e) {
            ++program.stats.invalid;
            ++program.failures[e.what+" in "+section_site(s)];
        }
        return;
    }
    for (auto &line:s.lines) {
        auto [k,raw]=pair_of(line);
        if (raw.empty()) continue;
        auto v=lower(raw);
        try {
            if (k=="filename") {
                d.path=locate_file(dir,raw);
                if (d.path.extension()==L".png") program.imageHints[fs::hash_value(d.path)]=id;
            }
            else if (k=="format") {
                take(v,"dxgi_format_");
                d.viewFormat=format_code(v);
                // A number becomes the name that the other settings expect.
                d.fmt=d.viewFormat?string(format_name(d.viewFormat)):v;
                if (!d.viewFormat && v!="unknown")
                    ++program.failures["unknown format "+v.substr(0,40)+" in "+section_site(s)];
            }
            else if (k=="type") {
                d.image=v.find("texture")!=string::npos;
                d.texture2D=v=="texture2d";
                d.volume=v=="texture3d" || v=="rwtexture3d";
                d.structured=v.find("structured")!=string::npos;
            }
            else if (k=="msaa" || k=="msaa_quality") d.multisample|=number(v)!=(k=="msaa"?1:0);
            else if (k=="data") d.initial=raw;
            else if (k=="array") d.array=expression(v);
            else if (k=="stride") d.stride=expression(v);
            else if (k=="byte_width") d.byteWidth=expression(v);
            else if (k=="width") d.width=expression(v);
            else if (k=="height") d.height=expression(v);
            else if (k=="mips") d.mips=expression(v);
            else if (k=="width_multiply") d.widthMultiplier=expression(v);
            else if (k=="height_multiply") d.heightMultiplier=expression(v);
            else if (k=="max_copies_per_frame") {
                const int count=number(v);
                if (count<0) throw Fault{"invalid resource copy limit"};
                if (count) program.copyLimits[id].maximum=u32(count);
                else program.copyLimits.erase(id);
            }
        } catch (const Fault &) { ++program.stats.invalid; }
    }
}

void Compiler::load_pool(const Section &s) {
    const auto id=resolve(s.name);
    auto &p=program.pools[id];
    for (auto &line:s.lines) {
        auto [k,v]=pair_of(lower(line));
        if (v.empty()) continue;
        if (k=="pool_index_type") p.mode=v=="spatial"?Pool::Spatial:v=="fifo"?Pool::Fifo:Pool::Ring;
        else if (k=="pool_size") p.sizeExpr=expression(v);
        else if (k=="pool_spatial_radius") p.radiusExpr=expression(v);
        else if (k=="pool_expiration_timeout_frames") p.expireExpr=expression(v);
        else if (k=="pool_expiration_refresh_on_read") p.refreshExpr=expression(v);
        else if (k=="pool_expiration_reset_elements") p.resetExpr=expression(v);
        else if (k=="pool_allocate_slot_on_missing") p.allocateExpr=expression(v);
        else if (k=="pool_variable_default_value") p.initialExpr=expression(v);
        else if (k=="format") {
            take(v,"dxgi_format_");
            const auto code=format_code(v);
            program.declarations[id].fmt=code?string(format_name(code)):v;
        }
        else if (k=="array") program.declarations[id].array=expression(v);
    }
    // A declared pool defaults to one slot. Undeclared legacy variable
    // pools remain sparse and accept arbitrary indices.
    if (!p.sizeExpr) p.sizeExpr=program.expr({Code::Num,0,0,0,1.f});
}

static void load_filter(Program &program,const Section &section,Id id) {
    auto &entry=program.filters[id];
    TextureFilter::Metadata data;
    auto invalid=[&](const string &key) {
        entry={};
        ++program.stats.invalid;
        ++program.failures["invalid "+key+" in "+section.name];
    };
    for (const auto &line:section.lines) {
        auto [key,value]=pair_of(lower(line));
        if (key=="match_format") {
            take(value,"dxgi_format_");
            data.format=format_code(value);
            if (!data.format || data.format>=program.stats.differenceFormats.size()) return invalid(key);
        } else if (key=="match_dhash") {
            take(value,"0x");
            const auto end=value.data()+value.size();
            const auto parsed=std::from_chars(value.data(),end,data.difference,16);
            if (value.size()>16 || parsed.ec!=std::errc{} || parsed.ptr!=end) return invalid(key);
            data.hasDifference=true;
        } else if (key=="match_confidence") {
            const auto end=value.data()+value.size();
            const auto parsed=std::from_chars(value.data(),end,data.confidence);
            if (parsed.ec!=std::errc{} || parsed.ptr!=end || !std::isfinite(data.confidence)) return invalid(key);
            data.confidence=std::clamp(data.confidence,0.f,1.f);
        } else if (key.starts_with("match_") || value.size()) return invalid(key);
        else continue;
        data.configured=true;
    }
    entry.values=data;
    if (data.hasDifference) {
        if (data.format) program.stats.differenceFormats.set(data.format);
        else program.stats.differenceFormats.set();
    }
}

void Compiler::load_override(const Section &s,Id key,const fs::path &dir) {
    u32 hash=0;
    bool explicitHash=false;
    bool buffer=false;
    DrawTest bytes,stride;
    Trigger t{key};
    t.native=native;
    t.file=sourceFile;
    auto invalid=[&](const string &k) {
        ++program.stats.invalid;
        ++program.failures["invalid "+k+" in "+s.name];
    };
    for (auto &l:s.lines) {
        auto [k,v]=pair_of(lower(l));
        if (k=="hash") {
            // Leading zeros are optional, and so is 0x.
            explicitHash=true;
            SV digits=v;
            if (digits.starts_with("0x")) digits.remove_prefix(2);
            const auto end=digits.data()+digits.size();
            const auto parsed=std::from_chars(digits.data(),end,hash,16);
            if (parsed.ec!=std::errc{} || parsed.ptr!=end || !hash) {
                hash=0;
                ++program.failures["invalid hash "+v.substr(0,24)+" in "+section_site(s)];
            }
        } else if (auto *test=t.range.field(k)) {
            if (!test->parse(v,test==&t.range.base)) {
                // A malformed guard must not turn a narrow match into an
                // unrestricted skip for every instance of the same mesh.
                return invalid(k);
            }
        } else if (native && k=="condition" && v=="follow_scale") {
            t.range.scaledOnly=true;
            program.stats.features.followScale=true;
        } else if (k=="match_priority") t.priority=number(v,0);
        else if (k=="match_format") {
            take(v,"dxgi_format_");
            t.format=format_code(v);
            if (!t.format) return invalid(k);
        } else if (k=="match_type") {
            take(v,"d3d11_resource_dimension_");
            if (v=="buffer") buffer=true;
            else if (v=="texture2d") t.image.required=true;
            else return invalid(k);
        } else if (k=="match_byte_width" || k=="match_stride") {
            auto &rule=k=="match_byte_width"?bytes:stride;
            if (!rule.parse(v,false)) return invalid(k);
            buffer=true;
        } else if (k=="match_width" || k=="match_height" || k=="match_mips") {
            auto &test=k=="match_width"?t.image.width:k=="match_height"?t.image.height:t.image.mips;
            if (!test.parse(v,false)) return invalid(k);
            t.image.required=true;
        } else if (k.starts_with("match_")) return invalid(k);
        else if (k=="filter_index") t.filter=std::strtof(v.c_str(),nullptr);
        else if ((k=="handling" && v=="skip") || (native &&
                 (k=="skeleton.observe" || k=="skeleton.lookup" || k=="skeleton.route"))) t.indexRule=true;
        else if (k=="commandlist\\efmiv1\\callback_component_drawcustom") ++program.stats.callbacks;
    }
    if (buffer && (explicitHash || t.format || t.image.required)) return invalid("mixed buffer selector");
    if (!buffer && !hash && ((!t.format && !t.image.required) || explicitHash)) return;
    ++program.stats.overrides;
    if (!buffer && t.range.indices.op!=DrawTest::Any) {
        ++program.stats.selectors;
        t.indexRule=true;
        if (t.range.indices.op==DrawTest::Equal) t.count=t.range.indices.value;
    }
    if (hash && !t.image.required && t.range.vertices.op!=DrawTest::Any && t.range.indices.matches(0) &&
        !(t.range.vertices.op==DrawTest::Equal && !t.range.vertices.value)) {
        ++program.stats.vertexSelectors;
        t.vertexRule=true;
        auto &options=t.range.vertices.op==DrawTest::Equal?
            program.vertexRanges[t.range.vertices.value]:program.anyVertices;
        if (std::find(options.begin(),options.end(),t.range)==options.end()) options.push_back(t.range);
    }
    if (!hash || t.image.required || !t.range.vertices.matches(0) ||
        (t.format && t.format!=57 && t.format!=42)) t.indexRule=false;
    // Follow-only exact IB selectors can bypass index hashing while all owners
    // are at native scale. Retain independent ranges for other users of this count.
    if (t.range.scaledOnly && (!t.indexRule || !t.count || t.vertexRule || t.filter || t.format))
        return invalid("follow_scale selector");
    if (t.indexRule) {
        auto &options=t.count?program.ranges[t.count]:program.anyCount;
        if (std::find(options.begin(),options.end(),t.range)==options.end()) options.push_back(t.range);
    }
    compile(key,s,dir);
    if (has_post(s)) {
        t.post=program.intern("#drawpost"+std::to_string(program.stats.sections));
        compile(t.post,s,dir,true);
        program.lists.at(key).post=t.post;
    }
    if (buffer) {
        program.bufferRules.push_back({key,t.post,t.priority,t.range,bytes,stride,t.filter});
        if (t.post || !program.lists.at(key).code.empty()) program.bufferCommands=true;
    } else {
        if (native && hash && t.indexRule && t.count && !t.range.scaledOnly) wardrobe_selector(t);
        if (!native && hash) overrideNames.emplace(key,space+"\\"+s.name.substr(SV("textureoverride").size()));
        program.triggers[hash].push_back(t);
    }
}

// Both loaders read a repeated global section as a continuation. The DX11
// one ignores any other section whose name its namespace already used. This
// runtime runs or merges them, which existing packs may rely on.
void Compiler::note_section(const Section &s) {
    constexpr SV kinds[]={"textureoverride","commandlist","customshader","shaderoverride","shaderregex",
                          "resource","pool","filter","key","preset"};
    if (std::none_of(std::begin(kinds),std::end(kinds),[&](SV kind){return s.name.starts_with(kind);})) return;
    const std::hash<SV> hash;
    const auto key=uint64_t(hash(s.name))^(uint64_t(hash(space))*0x9e3779b97f4a7c15ull);
    const SectionSource here{sourceFile,s.header};
    const auto [it,added]=seenSections.try_emplace(key,here);
    if (added) return;
    program.repeated.push_back({space.empty()?s.name:space+"\\"+s.name,it->second,here});
    ++program.stats.repeatedSections;
}

void Compiler::load_file(const File &f) {
    ++program.stats.files;
    sourceFile=u32(program.sources.size());
    program.sources.push_back({f.path,f.parts,f.pack});
    links.pack=f.pack;
    const bool mod=lower(f.path.substr(0,f.path.find_first_of("\\/")))==modsFolder;
    const auto firstExpression=program.exprs.size(),firstAnimation=program.animations.size();
    sourceLine=0;
    space=f.ns;
    native=f.native;
    expandedDraw=native || f.nativePackage;
    if (native) ++program.stats.nativeEntries;
    const auto uidPlan=uid::classify_legacy(f);
    if (uidPlan.status==uid::LegacyStatus::Conflict) ++program.stats.uidConflicts;
    if (uidPlan.status==uid::LegacyStatus::Verified) {
        ++program.stats.uidLegacy;
        locals.clear();
        if (mod && !expandedDraw) program.legacyHud=resolve("$hide_ui");
        program.legacyUidFlags.emplace_back(resolve("$hideuid"),unsigned(uid::LegacyField::Menu));
        program.legacyUidFlags.emplace_back(resolve("$hideuid1"),unsigned(uid::LegacyField::Card));
        for (const auto &skip:uidPlan.skips)
            uidSkips.emplace(&f.sections[skip.section].lines[skip.line],unsigned(skip.field));
    }
    unsigned extractionSlots=0;
    std::vector<Id> legacyLists;
    const auto firstPredicate=program.predicates.size();
    load_shader_rules(f);
    for (const auto &s:f.sections) {
        ++program.stats.sections;
        if (!native) note_section(s);
        sourceLine=s.numbers.empty()?0:s.numbers.front();
        locals.clear();
        proportionScope=nullptr;
        if (f.proportionSections) {
            auto found=f.proportionSections->find(s.name);
            if (found!=f.proportionSections->end()) proportionScope=&found->second;
        }
        if (native && s.name.starts_with("nativeskeleton")) {load_skeleton(s);continue;}
        if (native && s.name.starts_with("nativemenu")) {load_menu(f,s);continue;}
        if (native && (s.name.starts_with("nativeanimation") || s.name.starts_with("nativecurve"))) {
            if (mod || modsFolder.empty()) load_animation(f,s);
            continue;
        }
        if (native && (s.name.starts_with("nativenode") || s.name.starts_with("nativeenginematerial") ||
                       s.name.starts_with("nativebonerule") || s.name.starts_with("nativeeffect"))) {
            if (!mod && !modsFolder.empty()) continue;
            if (s.name.starts_with("nativenode")) load_engine_node(f,s);
            else if (s.name.starts_with("nativebonerule")) load_bone_rule(f,s);
            else if (s.name.starts_with("nativeeffect")) load_engine_effect(f,s);
            else load_engine_material(f,s);
            continue;
        }
        if (native && s.name.starts_with("nativeprop")) {load_prop(s);continue;}
        if (native && s.name.starts_with("nativemotionclock")) {load_motion_clock(s);continue;}
        if (native && s.name.starts_with("nativetransition")) {
            if (mod || modsFolder.empty()) load_transition(f,s);
            continue;
        }
        if (native && s.name.starts_with("nativesound")) {
            if (mod || modsFolder.empty()) load_sound(f,s);
            continue;
        }
        if (s.name.starts_with("resource")) { load_resource(s,f.dir); continue; }
        if (s.name.starts_with("pool")) { load_pool(s); continue; }
        if (s.name.starts_with("filter")) {load_filter(program,s,resolve(s.name));continue;}
        const auto key=program.intern("#section"+std::to_string(program.stats.sections));
        if (s.name.starts_with("key") || s.name.starts_with("preset")) { load_key(s,key,f.dir); continue; }
        if (s.name.starts_with("shaderoverride")) {load_shader_override(s,key,f.dir);continue;}
        if (!command_section(s.name)) continue;
        if (s.name=="present" || s.name=="constants") {
            compile(key,s,f.dir);
            (s.name=="constants"?program.constants:program.present).push_back(key);
            if (native && s.name=="present") wardrobe_present(key);
            if (has_post(s)) {
                auto id=program.intern("#post"+std::to_string(program.stats.sections));
                compile(id,s,f.dir,true);
                program.lists.at(key).post=id;
            }
        } else if (s.name.starts_with("textureoverride")) {
            load_override(s,key,f.dir);
            if (mod && !expandedDraw) legacyLists.push_back(key);
        } else {
            const auto id=resolve(s.name);
            if (mod && !expandedDraw && s.name.starts_with("commandlist")) legacyLists.push_back(id);
            if (!expandedDraw && s.name.starts_with("customshader") && !program.lists.contains(id)) {
                if (const auto slot=extraction_slot(f,s,root)) {
                    extractionSlots|=1u<<slot;
                    auto &list=program.lists[id];
                    list.custom=true;
                    list.code.push_back({Op::ExtractConstants,resolve("vs-cb"+std::to_string(slot)),
                                         resolve("resourcedumpedcb1_uav"),resolve("resourcedumpedcb1_srv")});
                    // The source pass unbinds its pixel UAV before returning.
                    program.transfers.push_back({{resolve("ps-u7")},{}});
                    list.code.push_back({Op::Bind,Id(program.transfers.size()-1)});
                    ++program.stats.shaders;
                    program.stats.actions+=2;
                    continue;
                }
            }
            const bool unique=native && s.name.starts_with("commandlist") && !program.lists.contains(id);
            compile(id,s,f.dir);
            program.lists.at(id).nativeCommand=unique;
            if (s.name.starts_with("customshader")) {
                ++program.stats.shaders;
                // Both phases run inside this invocation. Appending the
                // post phase keeps the shader, local values and nested calls
                // in scope until all explicit restores have completed.
                if (has_post(s)) {
                    compile(id,s,f.dir,true);
                    program.lists.at(id).inlinePost=true;
                }
            } else if (has_post(s)) {
                auto &post=program.lists.at(id).post;
                if (!post) post=program.intern("#commandpost"+std::to_string(id));
                compile(post,s,f.dir,true);
                program.lists.at(post).nativeCommand=unique;
            }
        }
    }
    if (links.active) for (const auto &s:f.sections) {
        constexpr SV names[]={"resource","commandlist","customshader","pool","filter","nativeskeleton","preset"};
        locals.clear();
        if (std::any_of(std::begin(names),std::end(names),[&](SV kind) {return s.name.starts_with(kind);}))
            links.define(resolve(s.name));
    }
    uidSkips.clear();
    proportionScope=nullptr;
    const bool owned=program.stats.nativeTranslucency;
    init_translucency(f);
    if (mod && !expandedDraw) {
        if (extractionSlots!=14) legacyLists.clear();
        local_vertex_reads(f.dir,firstExpression,legacyLists);
    }
    if (mod && firstAnimation==program.animations.size()) script_clock(f,firstExpression);
    if (!owned && program.stats.nativeTranslucency) {
        // The verified translucency program already routes its material
        // selectors on participant draws. Do not schedule its bookkeeping
        // on every unrelated mesh using a similar sample sequence.
        for (auto i=firstPredicate;i<program.predicates.size();++i) {
            auto &p=program.predicates[i];
            p.materialScope=p.signature || p.factor || !p.samples.empty();
        }
    }
}
} // namespace ef::script
