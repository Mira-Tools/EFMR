#pragma once
#include <array>
#include <atomic>

namespace ef::world {
// CameraManager.TailLateTick runs once per frame of the game world, on the
// game's main thread, after the game's own late tick. One hook serves every
// module that works there. Each listener runs after the game's tick, in
// slot order, whichever module installed the hook first. Modules that pose
// the skeleton come before Nodes, which adds to the pose it finds. Rules
// follow Dance, which works them out for the dancers itself. Cloth follows
// Dance too, whose start and end switch its numbers, and has to be done
// before the game moves cloth, right after this tick. Dash gives way to
// Dance, and the rules take its pose for the game's own. Sounds come last:
// they are heard from where the camera and the bones ended up. Login is for
// the title screen, where none of the others has work.
enum Slot : unsigned {Dance,Dash,Rules,Cloth,Camera,Squad,Ink,Nodes,Materials,State,Layers,Phone,Effects,Voices,Sounds,Login,SlotCount};
using Listener=void (*)(void *manager,float dt);
using Original=void (*)(void *,float,const void *);
using Update=void (*)(void *,const void *);

struct Dispatch {
    std::atomic<Original> original{};
    std::array<std::atomic<Listener>,SlotCount> listeners{};
    // TailGameLoop.LateUpdate, which runs the tick above. Unity calls it in
    // each frame, also while the game is paused and skips its ticks.
    std::atomic<Update> update{};
    std::array<std::atomic<bool>,SlotCount> paused{};
    // Main thread only.
    mutable bool ticked{};
    void run(void *self,float dt,const void *method) const {
        ticked=true;
        if (const auto tick=original.load(std::memory_order_acquire)) tick(self,dt,method);
        for (const auto &listener:listeners)
            if (const auto f=listener.load(std::memory_order_acquire)) f(self,dt);
    }
    // Listeners that asked for paused frames get them here, without a
    // manager and without elapsed time.
    void frame(void *self,const void *method) const {
        ticked=false;
        if (const auto next=update.load(std::memory_order_acquire)) next(self,method);
        if (ticked) return;
        for (unsigned i=0;i<SlotCount;++i)
            if (paused[i].load(std::memory_order_relaxed))
                if (const auto f=listeners[i].load(std::memory_order_acquire)) f(nullptr,0);
    }
};

// Hooks the generated entry of TailLateTick once, then registers the
// listener of the slot. Returns whether the hook is enabled on that entry.
// Any thread; modules connect on threads of their own.
bool attach(void *entry,Slot slot,Listener listener);
// Lets an attached slot also run in frames the game does not tick. `entry`
// is the generated entry of TailGameLoop.LateUpdate.
bool attach_paused(void *entry,Slot slot);
}
