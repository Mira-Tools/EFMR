#include "machine.h"
#include "script/redirect.h"
#include "efmi/core_kernels.h"
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstring>

namespace ef::script {
static void extract_constants(Machine &vm,const Instruction &op) {
    if (!vm.input || !vm.out) throw Fault{"CrossIB extraction outside draw"};
    const auto &in=*vm.input;
    const auto slot=vm.program.symbols[op.a].slot;
    constexpr size_t rows=4096,rowBytes=16;
    const auto declared=in.vsDeclaredBytes.at(slot);
    if (!in.vertex.declared || !in.vertex.bound || in.vertex.cbType[slot]!=2 ||
        (declared!=4091*rowBytes && declared!=rows*rowBytes) ||
        !in.vsSize[slot] || in.vsSize[slot]>declared/rowBytes)
        throw Fault{"CrossIB constant layout"};
    // A second component in the same draw can already be using a redirected
    // Mod buffer. Its 4096th row is real even on a 4091-row game pipeline.
    const bool rebound=vm.slots.vsCB[slot].data && vm.slots.vsCB[slot].original==-1;
    const auto &source=vm.view(op.a);
    if (!source.data || source.data->image || source.data->stride!=rowBytes || source.offset%rowBytes)
        throw Fault{"CrossIB constant source"};
    const auto bytes=source.read();
    const bool fullCopy=rebound && !source.data->mapped && !source.data->gameMemory &&
        source.data->bytes && bytes.size()==rows*rowBytes;
    if (bytes.size()!=declared && !fullCopy) throw Fault{"CrossIB constant range"};
    for (auto id:{op.b,op.c}) {
        auto it=vm.program.declarations.find(id);
        if (it==vm.program.declarations.end() || vm.program.symbols[id].alias ||
            vm.program.copyLimits.contains(id)) throw Fault{"CrossIB output declaration"};
        const auto &d=it->second;
        if (d.image || !d.fmt.empty() || !d.initial.empty() || !d.path.empty() ||
            d.structured!=(id==op.b) || vm.eval(d.stride)!=rowBytes || vm.eval(d.array)!=rows)
            throw Fault{"CrossIB output layout"};
    }
    // asuint preserves every bit. DX11 reads zero only beyond a complete
    // shorter declaration, never to compensate for missing mapped bytes.
    View output{Data::make()};
    output.data->stride=rowBytes;
    output.data->structured=true;
    output.data->bytes=std::make_shared<Bytes>(rows*rowBytes);
    auto *dst=output.data->bytes->data();
    if (source.data->mapped) copy_mapped(dst,bytes.data(),bytes.size());
    else std::memcpy(dst,bytes.data(),bytes.size());
    output.data->zeroFrom=bytes.size();
    // The shader writes its UAV and then copies it into a separate SRV.
    // Publish only after both versions are ready, using the draw journal.
    auto copy=output.copy();
    copy.data->structured=false;
    vm.assign_binding(op.b,vm.program.symbols[op.b].resource(),std::move(output));
    vm.assign_binding(op.c,vm.program.symbols[op.c].resource(),std::move(copy));
}

void Machine::dispatch_shader(const List &list,const Instruction &i) {
    computeTouched=true;
    if (i.op==Op::DispatchIndirect) {
        const auto args=indirect_arguments(i);
        if (!args[0] || !args[1] || !args[2]) return;
        cs.groups={args[0],args[1],args[2]};
    } else {
        const auto &values=program.args[i.a];
        for (size_t j=0;j<3;++j) cs.groups[j]=positive(eval(values[j]));
    }
    const auto &path=list.shader;
    // A streamed game texture can arrive after the first mesh draw. Avoid
    // submitting a known-incomplete copy_desc, but keep the rollback below
    // for a staging range whose checksum changes during the real read.
    if (!imageCopies.empty() && !list.core && !list.textLayout && omit_unavailable_texture()) return;
    ++program.stats.dispatches;
    std::string_view coreReason;
    if (list.core) {
        const auto start=std::chrono::steady_clock::now();
        const bool done=core_dispatch(list.kernel,cs,input?&instance:nullptr,&coreReason);
        program.stats.coreNs+=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
        if (done) return;
    }
    if (list.textLayout && dispatch) {
        // The formatter reads to the first zero. Vulkan texel buffer
        // reads past the declared length need not return zero.
        auto source=cs.inputs[113].read();
        if (source.empty()) return;
        auto data=Data::make();
        data->stride=1;data->format="r8_uint";
        data->bytes=std::make_shared<Bytes>(source.begin(),source.end());
        data->bytes->push_back(0);
        auto saved=std::exchange(cs.inputs[113],View{std::move(data)});
        const bool ok=dispatch(path,cs);
        cs.inputs[113]=std::move(saved);
        if (ok) return;
        throw Fault{"text layout"};
    }
    if (!(dispatch && dispatch(path,cs)) && !omit_unavailable_texture()) {
        auto message="compute "+utf(path.filename());
        if (!coreReason.empty()) {
            message+=" [CPU ";
            message+=coreReason;
            message+=']';
        }
        throw Fault{std::move(message)};
    }
}

void Machine::run(Id id,unsigned depth) {
    // Abort terminates the current call chain without rolling back the work
    // already done. A later independent top-level invocation starts fresh.
    if (!depth) aborted=false;
    else if (aborted) return;
    if (menuTransaction && program.symbols[id].alias) throw Fault{"aliased menu command"};
    id=target(id);
    if (!id) return;
    auto *list=program.symbols[id].list;
    if (!list) {
        // Compiled lists never move, so the first run can keep the address.
        auto found=program.lists.find(id);
        if (found==program.lists.end()) throw Fault{"missing "+program.symbols[id].name};
        list=program.symbols[id].list=&found->second;
    }
    if (menuTransaction && !list->nativeCommand) throw Fault{"ambiguous menu command"};
    if (depth>128) throw Fault{"command recursion"};
    if (!list->custom) return interpret(*list,depth);
    struct Restore {
        const List *&target;
        const List *before;
        std::array<View,9> &outputs;
        std::optional<std::array<View,9>> saved;
        ~Restore(){if (saved) outputs=std::move(*saved);target=before;}
    } restore{drawing,drawing,targets};
    // A nested custom pass cannot inherit an unverified attachment change.
    if (out && drawing && drawing->graphics && drawing->graphics->redirected) throw KeepOriginal{};
    if (!acquire(list->executions)) return;
    if (const auto &g=list->graphics;g && (g->redirected || g->target.secondaryMask)) {
        if (g->redirected) {
            if (!out && g->target.route!=TargetRoute::BackBuffer &&
                (g->target.route!=TargetRoute::Resource || g->target.depth || (g->target.references&0xfeu))) return;
            if (out && (g->target.route!=TargetRoute::Resource || !input ||
                        (!input->redirect && !input->knownTargets)))
                throw KeepOriginal{};
        }
        restore.saved=targets;
    }
    drawing=list;
    interpret(*list,depth);
}

void Machine::interpret(List &list,unsigned depth) {
    if (!tolerant || list.native) return run_commands<false>(list,depth,0,nullptr);
    for (size_t at=0,next=0;;) try {
        return run_commands<true>(list,depth,next,&at);
    } catch (const Fault &e) {
        if (!budget) throw;
        record_fault(e.what);
        // The body of a condition that cannot be tested does not run.
        const auto &failed=list.code[at];
        const bool condition=failed.op==Op::Branch || failed.op==Op::Test || failed.op==Op::TestAll || failed.op==Op::TestAny;
        next=condition?failed.b:at+1;
    }
}

template<bool Tolerant> void Machine::run_commands(List &list,unsigned depth,size_t pc,size_t *at) {
    auto &commands=list.code;
    auto charge=[&](size_t count) {
        const auto skipped=std::min(count,budget);
        budget-=skipped;
        program.stats.instructions+=skipped;
        if (skipped!=count) throw Fault{"command limit"};
    };
    while (!aborted && pc<commands.size()) {
        if (!budget) throw Fault{"command limit"};
        --budget;
        ++program.stats.instructions;
        if constexpr (Tolerant) *at=pc;
        auto &i=commands[pc++];
        switch(i.op) {
        case Op::Abort: aborted=true;return;
        case Op::ResetLimit: {
            const auto resolved=target(i.a);
            const auto reset=[&](FrameLimit &limit) {
                if (out) savedLimits.emplace_back(&limit,limit);
                limit.used=0;
            };
            if (auto it=program.lists.find(resolved);it!=program.lists.end() && it->second.custom)
                reset(it->second.executions);
            else if (auto copy=program.copyLimits.find(resolved);copy!=program.copyLimits.end())
                reset(copy->second);
            else if (!program.declarations.contains(resolved)) throw Fault{"unknown reset target"};
            break;
        }
        case Op::Branch:
            if (i.c) throw Fault{program.symbols[i.c].name};
            if (!eval(i.a)) pc=i.b;
            break;
        case Op::Test: case Op::TestAll: case Op::TestAny: {
            const float value=program.symbols[i.c].val,literal=i.literal;
            bool pass=false;
            switch (i.test) {
            case Code::ScalarEq: pass=value==literal;break;
            case Code::ScalarNe: pass=value!=literal;break;
            case Code::ScalarLt: pass=value<literal;break;
            case Code::ScalarLe: pass=value<=literal;break;
            case Code::ScalarGt: pass=value>literal;break;
            case Code::ScalarGe: pass=value>=literal;break;
            default: pass=value!=0;break;
            }
            if (i.op!=Op::Test && pass==(i.op==Op::TestAll)) pass=eval(i.a)!=0;
            if (!pass) pc=i.b;
            break;
        }
        case Op::BranchInstances: {
            const float count=input?float(input->instances):0.f;
            if (count>program.exprs[i.a].value) break;
            // Charge the skipped comparisons just as individual branches.
            charge(i.c);
            pc=i.b;
            break;
        }
        case Op::Jump: pc=i.a;break;
        case Op::Set:
            set(i.a,eval(i.b));
            if (i.c) program.symbols[i.a].hasDefault=true;
            break;
        case Op::SetScalar:
            set(i.a,program.symbols[i.b].val);
            if (i.c) program.symbols[i.a].hasDefault=true;
            break;
        case Op::SetLiteral: {
            // The compiler excluded parameters, defaults, persistence,
            // pass IDs and non-finite values. Preserve signed zero and undo.
            auto &s=program.symbols[i.a];
            if (std::bit_cast<u32>(s.val)!=i.b) {
                if ((out || menuTransaction) && !s.savedValue) remember_value(i.a);
                s.val=std::bit_cast<float>(i.b);
            }
            break;
        }
        case Op::FillPool: fill_pool(i.a,i.c?pool_state(target(i.a)).initial:eval(i.b));break;
        case Op::Preset:
            if (!program.presets.contains(i.a)) throw Fault{"unknown preset"};
            presetEvents.push_back(&i);
            break;
        case Op::Sound: sound(i);break;
        case Op::SetPool: {
            Id pool=target(i.a);
            int key=pool_index(pool,eval(i.c),true);
            program.pools[pool].values[key]=eval(i.b);
            break;
        }
        case Op::Alias:
            remember_value(i.a);
            program.symbols[i.a].alias=i.b?target(i.b):0;
            if (program.symbols[i.a].alias==i.a) program.symbols[i.a].alias=0;
            break;
        case Op::Call: {
            const auto kind=program.symbols[i.a].kind;
            if (kind==Name::SaveTextures) {
                snapshot_textures();
                break;
            }
            if (kind==Name::RestoreTextures) {
                if (snapshots.empty()) break;
                slots.ps.clear();
                while (snapshots.back().slot<slots.ps.size()) {
                    auto &saved=snapshots.back();
                    if (!saved.sampled) slots.ps[saved.slot]=std::move(saved.view);
                    snapshots.pop_back();
                }
                snapshots.pop_back();
                break;
            }
            if (kind==Name::UnbindTargets) {
                for (auto &v:targets) {v={};v.original=-2;}
                break;
            }
            if (i.c!=Inherit) {
                const auto resolved=target(i.a);
                if (!resolved) break;
                auto callee=program.lists.find(resolved);
                if (i.c==Together) run(i.a,depth+1);
                if (callee!=program.lists.end() && callee->second.post)
                    run(callee->second.post,depth+1);
                break;
            }
            if (i.b && dispatch && !program.symbols[i.a].alias && !program.symbols[commands[pc].a].alias) {
                const auto &step=program.iterations.at(i.b-1);
                if (budget>=step.instructions+program.lists.at(i.a).code.size()) {
                    struct Clear {Compute &cs;~Clear(){cs.iterations={};}} clear{cs};
                    cs.iterations={step.count,step.input,step.output};
                    run(i.a,depth+1);
                    if (cs.iterations.completed) {
                        pc+=step.count-1;
                        budget-=step.instructions;
                        program.stats.instructions+=step.instructions;
                        program.stats.dispatches+=step.count-1;
                    }
                    break;
                }
            }
            run(i.a,depth+1);
            break;
        }
        case Op::Bind: bind(program.transfers[i.a]);break;
        case Op::ClearBinding: {
            auto &s=program.symbols[i.b];
            if (!s.assigned || s.alias) {bind(program.transfers[i.a]);break;}
            if (i.c) break; // unless_null
            auto &dst=s.resource();
            if (!dst.data && dst.original==-2 && !dst.offset && !dst.length &&
                !dst.viewFormat && !std::bit_cast<u32>(dst.filter)) break;
            assign_binding(i.b,dst,View{nullptr,0,0,-2});
            break;
        }
        case Op::BindGeometry: {
            // Only whole-slot REF with no copy limits. Keep lazy loading,
            // missing geometry checks and alias resolution on the full path.
            const auto &s=program.symbols[i.b];
            if (!s.assigned || s.alias || !s.binding || !*s.binding || !imageCopies.empty()) {
                bind(program.transfers[i.a]);
                break;
            }
            if (i.c==16) slots.ib=*s.binding;
            else slots.vb[i.c]=*s.binding;
            break;
        }
        case Op::ExtractConstants: extract_constants(*this,i);break;
        case Op::FilterAssign: filter_assign(i);break;
        case Op::FilterSlots: filter_slots(program.transfers[i.a]);break;
        case Op::BindBackBuffer:
            // Present owns the actual swapchain image. Make o0 visible to
            // conditionals without fabricating a readable texture.
            if (out || !drawing || !drawing->graphics ||
                drawing->graphics->target.route!=TargetRoute::BackBuffer) throw Fault{"backbuffer outside Present"};
            targets[0]={nullptr,0,0,400};
            break;
        case Op::MaterialTexture: case Op::ApplyTextures: case Op::ClearMaterial:
        case Op::GlowTexture: case Op::GlowParameter: case Op::ApplyEffects:
        case Op::CutoutTexture: case Op::RainTexture: case Op::ClearTextures: case Op::ClearEffects:
        case Op::SaveMaterial: case Op::RestoreMaterial: case Op::DiscardTexture:
        case Op::ActiveTexture: case Op::ActiveParameter: case Op::NoFade:
            set_material(i);break;
        case Op::MoveCoordinates: move_coordinates(i);break;
        case Op::Dissolve: dissolve(i);break;
        case Op::Transition: run_transition(i,depth);break;
        case Op::Store: {
            auto &src=view(i.b);
            auto data=src.read();
            const size_t at=positive(eval(i.c))*4ull;
            if (at+4>data.size()) throw Fault{"store bounds"};
            float v;memcpy(&v,data.data()+at,4);
            set(i.a,v);
            break;
        }
        case Op::StoreElement: {
            const auto &command=program.stores.at(i.a);
            const auto src=source(command.from);
            const auto data=src.read();
            const size_t offset=positive(eval(command.at))*4ull;
            if (offset+4>data.size()) throw Fault{"store bounds"};
            float v;memcpy(&v,data.data()+offset,4);
            if (!command.to.index) {set(command.to.name,v);break;}
            const auto pool=target(command.to.name);
            const int key=pool_index(pool,eval(command.to.index),true);
            program.pools[pool].values[key]=v;
            break;
        }
        case Op::Clear: clear_resource(program.clears.at(i.a));break;
        case Op::Skip:
            if (out && !(input->uidControlled&i.a)) out->skip=true;
            break;
        case Op::Wide: slots.wideBlend=true;break;
        case Op::CaptureOrOpaque: {
            if (!input || !out || !input->redirect || input->redirect->privateOnly || input->redirectAfterCopy || !input->depth ||
                (input->outputs!=1 && input->outputs!=3) || read(program.translucency.kind)!=1 ||
                target(i.a)!=i.a || target(i.b)!=i.b) {
                run(i.a,depth+1);
                break;
            }
            if (!input->redirect->capture(*input,frameNo)) throw KeepOriginal{};
            const auto &commandsForTarget=input->redirect->commands;
            const auto first=commandsForTarget.size();
            run(i.b,depth+1);
            if (aborted || commandsForTarget.size()==first || !commandsForTarget.back().packet ||
                commandsForTarget.back().packet->nonIndexed) throw KeepOriginal{};
            break;
        }
        case Op::ImportSkeleton: import_skeleton(i.a);break;
        case Op::Palette: palette_command(i.a,i.b!=0,depth);break;
        case Op::IdentityQuery: query_identity(i.a);break;
        case Op::RequirePose: require_pose(i.a,i.b,i.c!=0);break;
        case Op::RetargetPose: retarget_pose(i.a);break;
        case Op::Shape: apply_shape(i.a);break;
        case Op::Proportions: apply_proportions(i.a);break;
        case Op::FollowAnchor: follow_anchor(i.a);break;
        case Op::Follow: follow(i.a);break;
        case Op::NativeTranslucent: case Op::Translucent: case Op::Draw: case Op::Instanced: case Op::Caller:
        case Op::AutoVertices: case Op::AutoIndexed: case Op::AutoInstanced: case Op::DrawIndirect:
            emit(i);break;
        case Op::Dispatch: case Op::DispatchIndirect: dispatch_shader(list,i);break;
        case Op::CheckPixels: {
            // No descriptor or buffer rules apply here. A span with no
            // bound resources and no matching game hashes has no callbacks.
            const auto first=program.symbols[i.a].slot;
            bool possible=false;
            if (input) {
                slots.ps.each([&](u32 slot,const View &v){
                    if (slot-first<i.b && v.data) possible=true;
                });
                for (u32 j=0;j<i.b && !possible;++j) {
                    const auto hash=input->imageHashes[first+j];
                    possible=hash && program.triggers.contains(hash);
                }
            }
            if (possible) check_texture(i.a,{},depth,i.c);
            else {
                charge(i.b-1);
                pc+=i.b-1;
            }
            break;
        }
        case Op::Check:
            if (i.b && program.symbols[i.a].name.starts_with("pool"))
                check_texture(i.a,integer(eval(i.b)),depth,i.c);
            else check_texture(indexed_slot(i.a,i.b),{},depth,i.c);
            break;
        case Op::CheckRange: {
            const auto range=resolve_range(program.textureChecks.at(i.a));
            for (u32 n=0;n<range.count && !aborted;++n) {
                const int k=range.first+int(n);
                if (range.pool) check_texture(range.name,k,depth,i.c);
                else check_texture(program.element(range.name,k),{},depth,i.c);
            }
            break;
        }
        case Op::Render: case Op::RenderIndirect:
            if (out) emit(i);
            else draw_overlay(i);
            break;
        case Op::Missing: omitted=i.a;break;
        case Op::Invalid:
            if constexpr (Tolerant) {record_fault(program.symbols[i.a].name);break;}
            throw Fault{program.symbols[i.a].name};
        }
    }
}
} // namespace ef::script
