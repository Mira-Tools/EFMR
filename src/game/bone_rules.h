#pragma once
#include "motion/vmd.h"
#include "engine_link.h"
#include <iosfwd>
#include <span>
#include <string>

namespace ef {
class Scripts;
// The [NativeBoneRule...] sections of native packages: bones of a character
// that give way to others, such as a shoulder pad to a raised arm. They run
// after the game posed the body and before its cloth moves. Squad members and
// the characters of menus are covered, and who dances beside them.
//
// Without such a section there is no thread, hook or per-frame work.
namespace rules {
using il2cpp::Object;
// Render thread.
void configure(const Scripts &scripts,std::ostream &log);
void publish(const Scripts &scripts,bool hidden);
void on_frame();
void report(std::ostream &log);

// For the module that poses a dancer, on the main thread. Between `lend` and
// `take_back` it runs the rules of that character itself, after its own pose
// and before anything that depends on the result. Both hand the bones back
// first. None of them throws for a character without rules.
void lend(Object animator);
void take_back(Object animator);
// `bones` are the transforms the caller writes, `poses` their new poses
// against the parent. True when a rule ran.
bool pose(Object animator,std::span<Object const> bones,std::span<motion::Transform> poses);
// A rule turns bones of this character now. Main thread.
bool turns(Object animator);
}
}
