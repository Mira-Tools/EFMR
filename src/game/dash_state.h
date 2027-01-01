#pragma once
#include "dash_settings.h"
#include <array>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The rules of the sustained special dash, without the engine: when the
// picture goes back to the game, which dash can go on at all, and what the
// dash energy of the game did meanwhile (docs/dash.md).
namespace ef::dash {
// The game leaves its special dash by itself. Nothing holds it there. What
// these end is only the picture that goes on afterwards.
enum class Release : uint8_t {
    None, Off, Yielded, Scene, Gone, Switched, Hidden, Dead, Hit, Skill, Action, Jump, Fall, Teleport,
    Ended, KeyUp, Exhausted, Stopped, Again, Turn, Climb, Unknown, Failed, Count
};
std::string_view release_name(Release reason);
// Seconds in which the last picture fades into the game's own pose.
float fade_of(Release reason);

// What the game does in this frame.
struct Facts {
    bool wanted=true;      // switched on for this character
    bool yielded{};        // another module poses the body
    bool scene{};          // loading, a video, a cutscene, a dialog
    bool exists=true,leads=true,shown=true,alive=true;
    bool hit{},stunned{},skill{},action{}; // action: an animation played on top
    int mode=1;            // MovementComponent.MoveMode
    bool teleported{};
    bool ended{};          // the game ended its performance early, or plays another
    bool pressed=true;     // the sprint key
    bool exhausted{};      // no dash energy is left
    bool sprinting=true,moving=true;
    enum Motion : uint8_t {Nothing,Special,Sprint,Dash,Other} now=Special,next=Nothing;
    bool again{};          // the special dash started once more
};
// None while only the end of the clip would end the motion. Whatever is not
// known to belong to the dash counts as a reason.
Release judge(const Facts &facts);
// Further than anyone runs in that time.
bool teleported(float metres,float seconds);

// One step of the performance that comes with the dash, from the game's own
// description of it.
struct Action {
    enum Kind : uint8_t {Effect,Material,ShowProp,HideProp,MoveProp,ShowPart,HidePart,Harmless,Other} kind{};
    int index{};           // of the effect, the prop or the part of the model
    float delay{};         // seconds from the start
    bool event{};          // an event of the animation decides when
    bool onProp{};         // the effect belongs to a prop
    std::string name;      // for Other, what the game calls it
};
// The times of a dash between which its motion can repeat.
inline constexpr float settled=.3f,shortestLoop=.45f;
struct Content {
    float ending{};        // from here on the motion may lead to its end
    std::string blocker;   // what cannot go on without the game, if anything
    std::vector<std::pair<int,bool>> parts; // of the model, as the dash has them
    // Steps from `ending` on belong to the end.
    bool late(float delay) const {return delay>=ending;}
};
Content understand(std::span<const Action> actions,float length);

// None: no special dash. Looping: the game repeats it itself. Unseen: it
// has to play once before anything can be said. Untested: everything in it
// can go on, but nobody has looked at it.
enum class Support : uint8_t {None,Looping,Unseen,No,Untested,Verified};
std::string_view support_name(Support support);
struct Verdict {Support support{};std::string reason;};
Verdict verdict(std::string_view character,bool special,bool loops,const Content *content);
// Untested ones only go on when the settings name them.
bool goes_on(const Settings &settings,std::string_view character,Support support);

// The dash energy by the second after a dash, while the motion is held and
// while the game shows its own. Both have to come out the same.
class Energy {
public:
    static constexpr size_t Seconds=8;
    struct Bucket {double time{},gain{};};
    struct Side {std::array<Bucket,Seconds> by{};unsigned costs{};double paid{};};
    // `before` and `now` are the energy of two frames, `since` the time
    // after the last dash. Frames at the maximum say nothing.
    void sample(bool held,float since,float before,float now,float most,float seconds);
    const Side &side(bool held) const {return sides[held];}
    // "1s +0.00 2s +0.35", empty without samples.
    std::string rates(bool held) const;
private:
    std::array<Side,2> sides{};
};
}
