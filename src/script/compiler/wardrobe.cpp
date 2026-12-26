#include "compiler.h"
#include <algorithm>

namespace ef::script {
namespace {
// Only native modular exports use these two entry layouts. Do not promote
// arbitrary Present lists, key bindings or registration handshakes.
bool modular_namespace(SV parent) {
    return parent.ends_with("\\modularmenumod") || parent.ends_with("\\modular") ||
           parent.ends_with("\\modularv2");
}
bool one(const Program &p,const Instruction &op) {
    return op.op==Op::Set && !op.c && p.exprs[op.b].op==Code::Num && p.exprs[op.b].value==1;
}
bool reads(const Program &p,const Instruction &op,Id id) {
    return op.op==Op::Branch && p.exprs[op.a].op==Code::Value && p.exprs[op.a].a==id;
}
}

void Compiler::wardrobe_present(Id key) {
    const auto &code=program.lists.at(key).code;
    if (code.empty() || code.front().op!=Op::Branch) return;
    if (space.ends_with("\\megamenumodbodyadjust")) {
        const auto active=resolve("$active"),dirty=resolve("$recalculateshapekeys");
        if (!std::any_of(code.begin(),code.end(),[&](auto &i){return i.op==Op::Set && i.a==dirty;})) return;
        auto &plan=wardrobes[space];
        if (!plan) plan=std::make_shared<WardrobeStart>();
        plan->active=active;
        plan->dirty=dirty;
        plan->prepare.push_back(key);
        return;
    }
    const auto parent=space.substr(0,space.rfind('\\'));
    if (!modular_namespace(parent)) return;
    auto &plan=wardrobes[parent];
    if (!plan) plan=std::make_shared<WardrobeStart>();
    auto &start=*plan;
    if (space.ends_with("\\efmi_default")) {
        // Some exports always reset detection in post, others reset it
        // only after enablement. Both have exactly one pre-phase write.
        const auto detected=resolve("$object_detected"),enabled=resolve("$mod_enabled");
        if (!reads(program,code.front(),detected) || code.front().b!=code.size() ||
            !one(program,code.back()) || code.back().a!=enabled) return;
        if (code.size()!=2 && (code.size()!=4 || !reads(program,code[1],enabled) || code[1].b!=3 ||
            code[2].op!=Op::Jump || code[2].a!=4)) return;
        start.detected=detected;
        start.enabled=enabled;
        start.gate=key;
        return;
    }
    // A module's whole initializer must be guarded by its own Core\Active.
    // Retain additional outfit conditions and the original manifest order.
    if (code.front().b!=code.size() || space.ends_with("\\core")) return;
    auto test=code.front().a;
    while (program.exprs[test].op==Code::And) test=program.exprs[test].a;
    const auto &e=program.exprs[test];
    if (e.op!=Code::Ge || program.exprs[e.b].op!=Code::Num || program.exprs[e.b].value!=1) return;
    const auto &left=program.exprs[e.a];
    const auto core="$\\"+parent+"\\core\\";
    if (left.op!=Code::Value || program.symbols[left.a].name!=core+"active") return;
    start.active=left.a;
    start.dirty=program.intern(core+"recalculateshapekeys");
    for (const auto &i:code)
        if (one(program,i) && program.symbols[i.a].name==core+"basebodymoduleloaded") start.ready=i.a;
    start.prepare.push_back(key);
}

void Compiler::wardrobe_selector(Trigger &t) {
    const bool single=space.ends_with("\\megamenumodbodyadjust");
    if (!single && !space.ends_with("\\efmi_default")) return;
    const auto parent=single?space:space.substr(0,space.rfind('\\'));
    if (!single && !modular_namespace(parent)) return;
    std::span<const Instruction> code=program.lists.at(t.command).code;
    if (single && !code.empty() && code.front().op==Op::Branch) {
        const auto &test=program.exprs[code.front().a];
        if (test.op!=Code::Eq || program.exprs[test.a].op!=Code::Value ||
            program.symbols[program.exprs[test.a].a].name!="draw_type" ||
            program.exprs[test.b].op!=Code::Num || program.exprs[test.b].value!=4) return;
        code=code.subspan(1);
    }
    for (const auto &op:code) {
        if (op.op!=Op::Set) break;
        if (!one(program,op)) continue;
        const auto &name=program.symbols[op.a].name;
        if (single ? !name.ends_with("\\lod\\object_detected") : name!="$\\"+space+"\\object_detected") continue;
        auto &plan=wardrobes[parent];
        if (!plan) plan=std::make_shared<WardrobeStart>();
        plan->detected=op.a;
        t.wardrobe=plan;
        break;
    }
}
} // namespace ef::script
