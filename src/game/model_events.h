#pragma once
#include "il2cpp.h"

// Moments in the life of a model that several modules follow. Each entry is
// hooked once, by whichever module needs it first.
namespace ef::models {
enum Event : unsigned {
    // CharUIModelMono.OnAwake: a character of a menu or a display scene.
    UiAwake,
    // EntityRenderHelper._InitRenderAndMaterial, where the game collects the
    // renderers of a model and their materials.
    HelperInit,
    EventCount
};
enum Phase : unsigned {Before,After,PhaseCount};
// The order of the listeners within one phase.
enum Module : unsigned {Lod,Ink,Nodes,BoneRules,Materials,Effects,ModuleCount};
// Runs on the thread that calls the game's method. It must not throw.
using Listener=void (*)(il2cpp::Object self);

// Registers a listener and hooks the event's generated entry the first
// time. Returns whether the hook is enabled on that entry. Any thread.
bool attach(void *entry,Event event,Phase phase,Module module,Listener listener);
}
