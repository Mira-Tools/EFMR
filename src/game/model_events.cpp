#include "model_events.h"
#include <MinHook.h>
#include <array>
#include <mutex>
#include <utility>

namespace ef::models {
namespace {
using Void0=void (*)(il2cpp::Object,const void *);
struct Entry {
    void *hooked{};
    std::atomic<Void0> original{};
    std::array<std::array<std::atomic<Listener>,ModuleCount>,PhaseCount> listeners{};
    void notify(Phase phase,il2cpp::Object self) const {
        for (const auto &listener:listeners[phase])
            if (const auto f=listener.load(std::memory_order_acquire)) f(self);
    }
};
// The loader pins the runtime for the process lifetime: never destroyed.
std::array<Entry,EventCount> &entries() {static auto *e=new std::array<Entry,EventCount>;return *e;}

template<unsigned Event> void detour(il2cpp::Object self,const void *method) {
    const auto &e=entries()[Event];
    e.notify(Before,self);
    if (const auto next=e.original.load(std::memory_order_acquire)) next(self,method);
    e.notify(After,self);
}
template<size_t... I> constexpr std::array<Void0,sizeof...(I)> detours(std::index_sequence<I...>) {return {&detour<I>...};}
constexpr auto table=detours(std::make_index_sequence<EventCount>());
}

bool attach(void *entry,Event event,Phase phase,Module module,Listener listener) {
    static std::mutex guard;
    std::lock_guard lock(guard);
    auto &e=entries()[event];
    if (!e.hooked) {
        void *next{};
        if (!entry || MH_CreateHook(entry,reinterpret_cast<void *>(table[event]),&next)!=MH_OK) return false;
        e.original.store(reinterpret_cast<Void0>(next),std::memory_order_release);
        if (MH_EnableHook(entry)!=MH_OK) {
            MH_RemoveHook(entry);
            e.original.store(nullptr,std::memory_order_release);
            return false;
        }
        e.hooked=entry;
    } else if (entry!=e.hooked) return false;
    e.listeners[phase][module].store(listener,std::memory_order_release);
    return true;
}
}
