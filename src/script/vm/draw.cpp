#include "machine.h"
#include "script/redirect.h"
#include "script/setup.h"
#include <algorithm>
#include <set>

namespace ef::script {
// If a single, newly allocated image cannot be populated because
// its game source disappeared, keep the geometry and the original
// material. Do not commit a script's "already processed" marker.
bool Machine::omit_unavailable_texture() {
    if (!out || imageCopies.empty()) return false;
    const Data *output=nullptr;
    for (auto &v:cs.uav) if (v.data) {
        if (output && output!=v.data.get()) return false;
        output=v.data.get();
    }
    for (auto &copy:imageCopies) {
        if (copy.target.get()!=output || copy.missing || copy.source->gamePixels(nullptr)) continue;
        if (std::none_of(cs.inputs.begin(),cs.inputs.end(),[&](const auto &v){return v.data==copy.source;})) continue;
        copy.missing=true;
        out->missingTexture=true;
        ++program.stats.missingTextures;
        return true;
    }
    return false;
}

void Machine::run_measured(Id id) {
    const auto list=program.lists.find(target(id));
    const auto pack=list==program.lists.end()?Pack::none:list->second.pack;
    if (pack>=packCosts.size()) return run(id);
    struct Charge {
        Machine &vm;
        u32 pack;
        size_t draws;
        std::chrono::steady_clock::time_point start=std::chrono::steady_clock::now();
        ~Charge() {
            auto &cost=vm.packCosts[pack];
            cost.ns+=uint64_t((std::chrono::steady_clock::now()-start).count());
            if (!vm.out || vm.out->draws.size()<=draws) return;
            cost.draws+=vm.out->draws.size()-draws;
            vm.packDraws.emplace_back(pack,vm.out->draws.size()-draws);
            vm.out->pack=pack;
        }
    } charge{*this,pack,out?out->draws.size():0};
    run(id);
}

void Machine::remember_value(Id id) {
    auto &s=program.symbols[id];
    if ((!out && !menuTransaction) || s.savedValue) return;
    savedValues.push_back({id,s.alias,s.val,s.persist && changedValues.contains(id)});
    s.savedValue=true;
}

void Machine::finish_values(bool failed) {
    for (const auto &previous:savedValues) {
        auto &s=program.symbols[previous.id];
        s.savedValue=false;
        if (failed) {
            s.val=previous.value;
            s.alias=previous.alias;
            if (s.kind==Name::Filter) {
                auto &filter=program.filters.at(previous.id);
                filter.values=filter.previous;
            }
            if (s.persist && !previous.dirty) changedValues.erase(previous.id);
        }
    }
    savedValues.clear();
}

void Machine::finish_draw(bool failed) {
    routes.clear();
    collectingRoutes=false;
    routedInstance.reset();
    queriedInstance.reset();
    finish_values(failed);
    if (!savedElements.empty()) finish_ranges(failed);
    for (auto &previous:savedBindings) {
        auto &s=*previous.symbol;
        s.savedBinding=false;
        if (failed) {
            s.resource()=std::move(previous.view);
            s.assigned=previous.assigned;
        }
    }
    if (failed) {
        if (paramsSaved) cs.params=savedParams;
        cs.inputs={};cs.uav={};cs.cb={};
        slots.clear();targets={};snapshots.clear();
        computeTouched=false;
        checkedTexture={};material=nullptr;
    }
    paramsSaved=false;
    imageCopies.clear();
    native.reset();
    palette={};
    poseConfig={};
    poseSource={};
    poseMatrices={};
    rollingDraws.clear();
    pose={};
    poseSlot.reset();
    poseLayout=none;
    materialStack.clear();
    savedBindings.clear();
    savedLimits.clear();
    input=nullptr;out=nullptr;
}

void Machine::capture(Packet &packet) {
    capture_material(packet);
    // A custom shader reads what its author gives it.
    const auto own=native && !packet.graphics?native->edits:nullptr;
    if (own) packet.edits=own;
    const auto &sweep=layer?layer:upcoming;
    if (!sweep) return;
    auto edits=sweep;
    if (own && own->moved) {
        auto both=std::make_shared<DrawEdits>(*sweep);
        std::copy_n(own->rows.begin(),DrawEdits::moves,both->rows.begin());
        both->moved=own->moved;
        edits=std::move(both);
    }
    (layer?packet.edits:packet.upcoming)=std::move(edits);
}

void Machine::capture_material(Packet &packet) {
    if (!input->normalChecks.empty() && !out->nativeOnly && smooth_normal_enabled())
        packet.smoothNormal=true;
    if (drawing && drawing->graphics) {
        if (drawing->graphics->unsupported) throw Fault{"unsupported graphics stage"};
        packet.graphics=drawing->graphics->redirected?active_graphics(*drawing->graphics,packet.slots):drawing->graphics;
    }
    if (packet.graphics) {
        if (auto &ids=packet.graphics->blendExpressions;ids) {
            // The VM can update a variable before the next draw in this batch.
            auto &color=packet.blendConstants.emplace();
            for (unsigned i=0;i<color.size();++i) {
                color[i]=eval((*ids)[i]);
                if (!(color[i]>=0.f && color[i]<=1.f)) throw Fault{"invalid blend factor"};
            }
        } else {
            packet.params=std::make_shared<std::array<float,1024>>(cs.params);
            if (!packet.graphics->vertex_only()) return;
        }
        // A state-only operation still needs the current pixel resources.
        if (!packet.blendConstants && (!native || !native->applied)) return;
    }
    if (native && native->applied) {
        native->capture(*input,packet,options);
        // An explicit value wins, then a legacy rule or switch, then the preference.
        packet.noFade=native->noFade.value_or(input->fade?cs.params[input->fade->parameter]!=0:
            material && material->fadeSwitch?read(material->fadeSwitch)!=0:options.noFade && input->fadeFamily);
        return;
    }
    if (out->nativeOnly) return;
    capture_legacy(packet);
}
static bool changed_bindings(const Slots &slots) {
    const auto changed=[](const auto &registers,DrawSlots::Stage stage) {
        bool result=false;
        registers.each([&](u32 i,const View &v){result|=DrawSlots::changed(v,stage,i);});
        return result;
    };
    if (slots.ib.data && (slots.ib.original!=16 || slots.ib.offset)) return true;
    bool vertex=false;
    slots.vb.each([&](u32 i,const View &v){vertex|=v.data && (v.original!=int(i) || v.offset);});
    if (vertex) return true;
    return changed(slots.vsCB,DrawSlots::VertexConstants) || changed(slots.psCB,DrawSlots::PixelConstants)
        || changed(slots.vs,DrawSlots::VertexViews) || changed(slots.ps,DrawSlots::PixelViews);
}

// Prepare materials and geometry outside the draw transaction. A rejected
// pose can roll back the draw without discarding the prepared resources.
static bool prepare_wardrobe(Machine &vm,WardrobeStart &start) {
    start.started=true;
    auto &symbols=vm.program.symbols;
    if (!start.active || !start.dirty || !start.detected || start.prepare.empty() ||
        !symbols[start.active].hasDefault || !symbols[start.dirty].hasDefault ||
        !symbols[start.dirty].val || symbols[start.active].persist || symbols[start.detected].persist ||
        symbols[start.dirty].persist) return false;
    const bool split=start.gate || start.ready;
    if (split && (!start.gate || !start.ready || symbols[start.ready].val || symbols[start.enabled].persist ||
        symbols[start.ready].persist)) return false;
    if (!split) {
        if (start.prepare.size()!=1 || !symbols[start.active].name.ends_with("\\megamenumodbodyadjust\\active")) return false;
        const auto &name=symbols[start.detected].name;
        const auto lod=vm.program.names.find(name.substr(0,name.rfind('\\'))+"\\mod_enabled");
        if (lod==vm.program.names.end() || !symbols[lod->second].val) return false;
    }
    struct Restore {
        float &active,&detected;
        float previous=active,seen=detected;
        ~Restore() { active=previous; detected=seen; }
    } restore{symbols[start.active].val,symbols[start.detected].val};
    restore.active=2;
    restore.detected=1;
    auto invoke=[&](Id id) {
        vm.budget=500000;
        vm.run(id);
    };
    try {
        if (start.gate) invoke(start.gate);
        for (auto id:start.prepare) invoke(id);
        return true;
    } catch (const Fault &e) { vm.record_fault(e.what); }
    return false;
}

Output Machine::execute(const Input &draw) {
    Output result;
    const auto it=program.triggers.find(draw.hash);
    std::span<Trigger> triggers;
    if (draw.hash && it!=program.triggers.end()) triggers=it->second;
    const auto overrides=draw.overrides?std::span<const ShaderCommands>(draw.overrides->commands):
                                        std::span<const ShaderCommands>{};
    if (draw.redirectAfterCopy) {
        if (!draw.redirect || !program.stats.opaqueTranslucency || !program.translucency.composite ||
            !draw.resolve || draw.vertices!=3 || draw.count || draw.first || draw.base || draw.start || draw.instances!=1 ||
            draw.outputs!=1 || draw.depth) return result;
    } else if (triggers.empty() && overrides.empty() && draw.shaderCommands.empty()) return result;
    if (!modsSwitch) {
        const auto found=program.names.find("$\\efmiv1\\enable_mods");
        modsSwitch=found==program.names.end()?none:found->second;
    }
    if (*modsSwitch && !program.symbols[*modsSwitch].val) return result;
    if (!draw.redirectAfterCopy && !draw.vertices && draw.instances && draw.instances<=32 && !draw.start && draw.width) {
        for (const auto &t:triggers) {
            if (t.wardrobe && !t.wardrobe->started && t.accepts(draw.arguments()))
                prepare_wardrobe(*this,*t.wardrobe);
        }
    }
    if (!draw.redirectAfterCopy) {
        if (draw.number) serial=draw.number; else ++serial;
    }
    excluded.clear();
    expectedPackets=triggers.empty()?8:triggers.front().packets;
    while (!execute(draw,triggers,overrides,result)) result={};
    if (!triggers.empty() && !result.draws.empty()) triggers.front().packets=u32(result.draws.size());
    return result;
}

// Hooks and sections go by their first list, also after the draw.
static Id name_of(const ShaderCommands &hook) {return hook.before?hook.before:hook.after;}

// Leaves the failed section out if the draw has another one to run. The
// sections of one native entry only work together.
bool Machine::exclude(const Input &draw,std::span<const Trigger> triggers,std::span<const ShaderCommands> overrides,bool scaled) {
    const auto failed=participant;
    if (!failed || draw.redirectAfterCopy) return false;
    excluded.push_back(failed);
    for (const auto &t:triggers) if (t.command==failed && t.native)
        for (const auto &other:triggers)
            if (other.native && other.file==t.file && other.command!=failed) excluded.push_back(other.command);
    for (const auto &t:triggers) if (t.accepts(draw.arguments(),scaled) && !left_out(t.command)) return true;
    for (const auto &hook:overrides) if ((scaled || !hook.scaled) && !left_out(name_of(hook))) return true;
    for (const auto &hook:draw.shaderCommands) if (!left_out(name_of(hook))) return true;
    return false;
}

bool Machine::execute(const Input &draw,std::span<const Trigger> triggers,std::span<const ShaderCommands> overrides,Output &result) {
    RedirectBatch::Scope redirects(draw.redirect);
    if (!redirects.owns(draw.redirect)) return true;
    // Clear the registers materialized by the last draw. Avoid building
    // temporary arrays of empty views for every unused shader slot.
    auto unbind=[](auto &range) {
        for (auto &v:range) if (v.data || v.original!=-1) v={};
    };
    slots.clear();
    unbind(targets);
    snapshots.clear();
    if (computeTouched) {
        unbind(cs.inputs);unbind(cs.uav);unbind(cs.cb);
        computeTouched=false;
    }
    // A mapped buffer can change between two calls even in one frame.
    instance.source.reset();
    input=&draw;
    checkedTexture={};
    out=&result;
    struct DrawScope {
        Machine &vm;
        size_t events=vm.presetEvents.size();
        bool failed=true;
        ~DrawScope(){
            if (failed) vm.presetEvents.resize(events);
            vm.finish_draw(failed);
        }
    } scope{*this};
    budget=500000;
    packDraws.clear();
    participant=omitted=none;
    const bool scaled=follow_active();
    try {
        material=nullptr;
        if (draw.redirectAfterCopy) {
            // Run just the deferred post list. No hash lookup, ordinary
            // shader callbacks or second draw of the depth-copy triangle.
            const auto post=program.translucency.composite;
            if (target(post)!=post) throw KeepOriginal{};
            run(post);
            if (aborted || result.skip || !result.draws.empty() || !materialStack.empty() ||
                !redirects.pending() || !redirects.finish(draw,result,frameNo)) throw KeepOriginal{};
            result.matched=true;
            scope.failed=false;
            return true;
        }
        // The same shader can serve native and legacy characters. Keep the
        // legacy material callbacks only for draws with a legacy participant.
        result.nativeOnly=program.stats.nativeEntries && !triggers.empty() && std::none_of(triggers.begin(),triggers.end(),
            [&](const Trigger &t){return !t.native && t.accepts(draw.arguments(),scaled) && !left_out(t.command);});
        result.matched=!overrides.empty() || !draw.shaderCommands.empty();
        // Every one below can fail without stopping the others.
        const auto part=[&](Id name,Id command) {
            if (left_out(name)) return;
            participant=name;
            enter(command);
            participant=none;
        };
        for (auto hook:overrides) if (scaled || !hook.scaled) part(name_of(hook),hook.before);
        for (auto hook:draw.shaderCommands) if (hook.before) part(name_of(hook),hook.before);
        if (!draw.single) for (const auto &rule:program.materials) if (draw.pixelFilter==rule.filter) {
            material=&rule;
            if (!result.nativeOnly) run(rule.before);
            break;
        }
        collectingRoutes=true;
        for (const auto &t:triggers) {
            if (!t.accepts(draw.arguments(),scaled) || left_out(t.command)) continue;
            result.matched=true;
            ++program.stats.matches;
            participant=t.command;
            if (t.broken) throw Fault{program.symbols[t.broken].name};
            enter(t.command);
        }
        participant=none;
        collectingRoutes=false;
        if (!routes.empty()) resolve_routes();
        if (result.matched && result.draws.empty() && !result.skip &&
            (!redirects.pending() || draw.redirect->privateOnly)) {
            // Height and material helpers may replace a binding and rely on
            // the caller's original draw. Capture it before post restores.
            if (changed_bindings(slots) || (native && native->bind(draw,nullptr,options)) ||
                (!result.nativeOnly && smooth_normal_enabled())) {
                emit({Op::Caller});
                result.skip=true;
            }
        }
        for (const auto &t:triggers) if (t.post && t.accepts(draw.arguments(),scaled)) part(t.command,t.post);
        if (material && !result.nativeOnly) run(material->after);
        for (auto hook:draw.shaderCommands) if (hook.after) part(name_of(hook),hook.after);
        for (auto hook:overrides) if (hook.after && (scaled || !hook.scaled)) part(name_of(hook),hook.after);
        if (!materialStack.empty()) throw Fault{"unpaired material save"};
        if (draw.sharedPoseConfigs && !rollingDraws.bind(result,draw.sharedPoseConfigs)) throw KeepOriginal{};
        if ((aborted && redirects.pending()) || !redirects.finish(draw,result,frameNo)) throw KeepOriginal{};
        // One section of a file often hides the mesh that another replaces.
        // Do not leave a hole when only the replacement failed.
        if (!excluded.empty() && result.skip && result.draws.empty() &&
            std::any_of(triggers.begin(),triggers.end(),[&](const Trigger &failed) {
                return left_out(failed.command) && std::any_of(triggers.begin(),triggers.end(),[&](const Trigger &t) {
                    return t.file==failed.file && t.accepts(draw.arguments(),scaled) && !left_out(t.command);
                });
            })) {
            result.failed=true;
            throw KeepOriginal{};
        }
        if (omitted && result.skip && result.draws.empty())
            throw Fault{"missing "+program.symbols[omitted].name};
    } catch (const KeepOriginal &) {
        result.poses.reset();
        // Keep the identity observations across frames. Roll back all
        // ordinary script changes and discard the entire partial batch.
        result.draws.clear();
        result.skip=false;
        return true;
    } catch (const Fault &e) {
        result.poses.reset();
        record_fault(e.what);
        if (exclude(draw,triggers,overrides,scaled)) {
            for (auto it=savedLimits.rbegin();it!=savedLimits.rend();++it) *it->first=it->second;
            for (const auto &[pack,draws]:packDraws) packCosts[pack].draws-=draws;
            return false;
        }
        result.draws.clear();
        result.skip=false;
    }
    scope.failed=result.failed || result.missingTexture;
    if (!scope.failed && result.matched) hiddenUidThisFrame|=draw.uidControlled&draw.uidHidden;
    return true;
}
} // namespace ef::script

bool ef::ScriptSetup::prepare_cloth(Scripts &scripts) {
    auto &vm=*scripts.impl;
    auto &p=vm.program;
    if (!vm.dispatch || vm.input || vm.frameNo!=1) return false;
    const auto enabled=p.names.find("$\\efmiv1\\enable_mods");
    if (enabled!=p.names.end() && !p.symbols[enabled->second].val) return false;
    // Reserve launch time for one heavy, self-contained fitting pass.
    // A split pack needs its ordinary Present ticks to commit the outfit.
    script::WardrobeStart *candidate=nullptr;
    std::set<script::Id> seen;
    for (auto &[_,rules]:p.triggers) for (auto &t:rules) {
        auto *start=t.wardrobe.get();
        if (!start || start->started || start->gate || start->ready || !start->active ||
            start->prepare.size()!=1 || !seen.insert(start->active).second) continue;
        unsigned fits=0,clearances=0;
        for (const auto &op:p.lists.at(start->prepare.front()).code) {
            if (op.op!=script::Op::Call) continue;
            auto list=p.lists.find(op.a);
            if (list==p.lists.end() || !list->second.custom) continue;
            const auto name=script::lower(script::utf(list->second.shader.filename()));
            fits+=name=="clothfitquality.hlsl";
            clearances+=name=="clothfitclearance.hlsl";
        }
        if (fits<3 || clearances<3) continue;
        if (!candidate || start->active<candidate->active) candidate=start;
    }
    return candidate && script::prepare_wardrobe(vm,*candidate);
}
