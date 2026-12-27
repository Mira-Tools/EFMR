#include "controllers.h"
#include "dualsense.h"
#include "steam_controller.h"
#include "script/options.h"
#include <atomic>
#include <ostream>
#include <thread>

namespace ef::controllers {
namespace {
bool edge{},steam{};
enum class State {Off,Waiting,Connecting,Done,Failed};
std::atomic<State> state{State::Off};
std::atomic<bool> edgeReady{},panelReady{};

bool install(HMODULE game) {
    uid::UnityApi api;
    if (!api.bind(game)) return false;
    const auto domain=api.domain_get();
    const auto thread=domain?api.thread_attach(domain):nullptr;
    if (!thread) return false;
    struct Detach {
        const uid::UnityApi &api;
        void *thread;
        ~Detach() {api.thread_detach(thread);}
    } detach{api,thread};
    if (edge) edgeReady=dualsense::install(api,game,domain);
    if (steam) panelReady=triton::install_panel(api,game,domain);
    return true;
}
}

void start(const NativeOptions &options,std::ostream &log) {
    edge=options.dualSenseEdge;
    steam=options.steamController && triton::start(!options.steamInput,log);
    log<<"Controller support DualSense Edge="<<edge<<" Steam Controller="
       <<(steam?(options.steamInput?"Steam Input":"direct"):options.steamController?"unavailable":"off")<<std::endl;
    state=(edge || steam)?State::Waiting:State::Off;
}

void connect() {
    // Unity may still be loading IL2CPP when it creates the Vulkan device.
    // Retry on the first frames, including when the window is unfocused.
    if (state.load()!=State::Waiting) return;
    static ULONGLONG retry{};
    static unsigned attempts{};
    const auto now=GetTickCount64();
    if (now<retry) return;
    retry=now+100;
    const auto game=GetModuleHandleW(L"GameAssembly.dll");
    const auto corlib=game?reinterpret_cast<void *(*)()>(GetProcAddress(game,"il2cpp_get_corlib")):nullptr;
    if (!corlib || !corlib()) {
        if (++attempts>=100) state=State::Failed;
        return;
    }
    state=State::Connecting;
    try {
        std::thread([game] {
            try {state=install(game)?State::Done:State::Failed;}
            catch (...) {state=State::Failed;}
        }).detach();
    } catch (...) {state=State::Failed;}
}

void report(std::ostream &log) {
    const auto current=state.load();
    if (current!=State::Done && current!=State::Failed) return;
    static bool reported{};
    if (!reported) {
        if (edge && !edgeReady) log<<"DualSense Edge Rewired unavailable"<<std::endl;
        if (steam && !panelReady) log<<"Steam Controller touch panel unavailable"<<std::endl;
        reported=true;
    }
    if (edgeReady) dualsense::report(log);
    if (steam) triton::report(log);
}
}
