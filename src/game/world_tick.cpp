#include "world_tick.h"
#include <MinHook.h>
#include <mutex>

namespace ef::world {
namespace {
// The loader pins the runtime for the process lifetime: never destroyed.
Dispatch &dispatch() {static auto *d=new Dispatch;return *d;}
void detour(void *self,float dt,const void *method) {dispatch().run(self,dt,method);}
void frame_detour(void *self,const void *method) {dispatch().frame(self,method);}
std::mutex guard;
}

bool attach(void *entry,Slot slot,Listener listener) {
    static void *hooked{};
    std::lock_guard lock(guard);
    auto &d=dispatch();
    if (!hooked) {
        if (!entry) return false;
        void *next{};
        if (MH_CreateHook(entry,reinterpret_cast<void *>(&detour),&next)!=MH_OK) return false;
        d.original.store(reinterpret_cast<Original>(next),std::memory_order_release);
        if (MH_EnableHook(entry)!=MH_OK) {
            MH_RemoveHook(entry);
            d.original.store(nullptr,std::memory_order_release);
            return false;
        }
        hooked=entry;
    } else if (entry!=hooked) return false;
    d.listeners[slot].store(listener,std::memory_order_release);
    return true;
}

bool attach_paused(void *entry,Slot slot) {
    static void *hooked{};
    std::lock_guard lock(guard);
    auto &d=dispatch();
    if (!hooked) {
        void *next{};
        if (!entry || MH_CreateHook(entry,reinterpret_cast<void *>(&frame_detour),&next)!=MH_OK) return false;
        d.update.store(reinterpret_cast<Update>(next),std::memory_order_release);
        if (MH_EnableHook(entry)!=MH_OK) {
            MH_RemoveHook(entry);
            d.update.store(nullptr,std::memory_order_release);
            return false;
        }
        hooked=entry;
    } else if (entry!=hooked) return false;
    d.paused[slot].store(true,std::memory_order_relaxed);
    return true;
}
}
