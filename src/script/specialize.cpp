#include "program.h"

namespace ef::script {
// Outfit conditions repeatedly compare a live variable with a literal.
// Keep the symbol ID and literal together, without caching the result.
static void specialize(Program &p,Expr &e) {
    Code op;
    switch (e.op) {
    case Code::Not:
        if (const auto &x=p.exprs[e.a];x.op==Code::Scalar)
            e={Code::ScalarEq,x.a};
        return;
    case Code::Eq: op=Code::ScalarEq; break;
    case Code::Ne: op=Code::ScalarNe; break;
    case Code::Lt: op=Code::ScalarLt; break;
    case Code::Le: op=Code::ScalarLe; break;
    case Code::Gt: op=Code::ScalarGt; break;
    case Code::Ge: op=Code::ScalarGe; break;
    default: return;
    }
    const auto &left=p.exprs[e.a],&right=p.exprs[e.b];
    if (left.op!=Code::Scalar) return;
    if (right.op==Code::Num) e={op,left.a,0,0,right.value};
    else if (right.op==Code::Neg && p.exprs[right.a].op==Code::Num)
        e={op,left.a,0,0,-p.exprs[right.a].value};
}

// The expression that a command tests or copies first.
static Id first_operand(const Program &p,const Instruction &i) {
    if (i.op==Op::Set) return i.b;
    if (i.op!=Op::Branch || i.c) return none;
    const auto &e=p.exprs[i.a];
    return e.op==Code::And || e.op==Code::Or?e.a:i.a;
}

// Most commands test one variable or copy one. Keep the operand in the
// command, so that neither needs a second look at the expression table.
// Conditions keep their order: the first test decides before the rest runs.
static void specialize(const Program &p,Instruction &i,Id first) {
    const auto &e=p.exprs[first];
    if (i.op==Op::Set) {
        if (e.op==Code::Scalar) {i.op=Op::SetScalar;i.b=e.a;}
        return;
    }
    int16_t literal=0;
    switch (e.op) {
    case Code::Scalar: break;
    case Code::ScalarEq: case Code::ScalarNe: case Code::ScalarLt:
    case Code::ScalarLe: case Code::ScalarGt: case Code::ScalarGe:
        if (!(e.value>=-32768.f && e.value<=32767.f) || e.value!=float(int16_t(e.value))) return;
        literal=int16_t(e.value);
        break;
    default: return;
    }
    const auto &whole=p.exprs[i.a];
    i.op=first==i.a?Op::Test:whole.op==Code::And?Op::TestAll:Op::TestAny;
    i.a=first==i.a?none:whole.b;
    i.test=e.op;
    i.literal=literal;
    i.c=e.a;
}

void Program::specialize() {
    // Whether a proportion stays live is known only when the program starts.
    // Everything that looks at one of these reads waits until then.
    std::vector<bool> waits(exprs.size());
    for (auto id:proportionReads) waits[id]=true;
    for (Id id=1;id<exprs.size();++id) {
        auto &e=exprs[id];
        bool late=false;
        switch (e.op) {
        case Code::Not: late=waits[e.a];break;
        case Code::Eq: case Code::Ne: case Code::Lt: case Code::Le: case Code::Gt: case Code::Ge:
            late=waits[e.a] || waits[e.b] || (exprs[e.b].op==Code::Neg && waits[exprs[e.b].a]);
            break;
        default: break;
        }
        if (late) lateExprs.push_back(id);
        else script::specialize(*this,e);
    }
    for (auto id:lateExprs) waits[id]=true;
    // The parser shares leaves, but each logical operator belongs to
    // a single expression. Once the compiler has inspected its original
    // shape, rotate (a && b) && c into a && (b && c), and likewise for
    // ||. Start at the roots so the first test stays first at any depth.
    for (size_t id=exprs.size();id>1;) {
        auto &parent=exprs[--id];
        if (parent.op!=Code::And && parent.op!=Code::Or) continue;
        while (exprs[parent.a].op==parent.op) {
            const auto left=parent.a;
            auto &child=exprs[left];
            parent.a=child.a;
            child.a=child.b;
            child.b=parent.b;
            parent.b=left;
        }
    }
    for (auto &[_,list]:lists) for (auto &i:list.code) {
        const auto first=first_operand(*this,i);
        if (first==none) continue;
        if (waits[first]) lateCommands.push_back(&i);
        else script::specialize(*this,i,first);
    }
}

void Program::finish_specialization() {
    // A frozen proportion must never be turned back into a live read.
    for (auto id:std::exchange(lateExprs,{})) script::specialize(*this,exprs[id]);
    for (auto *i:std::exchange(lateCommands,{})) script::specialize(*this,*i,first_operand(*this,*i));
}
} // namespace ef::script
