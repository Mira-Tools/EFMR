#include "steam_controller.h"
#include "steam_mapping.h"
#include <MinHook.h>
#include <atomic>
#include <mutex>
#include <ostream>
#include <thread>
#include <type_traits>

namespace ef::triton {
namespace {
constexpr DWORD noSlot=XUSER_MAX_COUNT;
using GetState=decltype(&XInputGetState);
struct Bridge {
    std::mutex guard;
    Input input;
    std::atomic<DWORD> slot{noSlot};
    std::atomic<DWORD> motors{};
    std::atomic<unsigned> ports{},connections{},presses{};
    bool direct{};
    GetState state{},extended{};
    decltype(&XInputGetCapabilities) capabilities{};
    decltype(&XInputSetState) vibration{};
};

// EFMR stays loaded until process exit, including during Vulkan device recreation.
Bridge &bridge() {static auto *b=new Bridge;return *b;}

DWORD read(DWORD user,XINPUT_STATE *out,GetState original) {
    auto &b=bridge();
    if (user>=noSlot || user!=b.slot.load() || !out) return original(user,out);
    std::lock_guard lock(b.guard);
    *out=b.input.state;
    return ERROR_SUCCESS;
}
DWORD WINAPI get_state(DWORD user,XINPUT_STATE *out) {return read(user,out,bridge().state);}
DWORD WINAPI get_extended(DWORD user,XINPUT_STATE *out) {return read(user,out,bridge().extended);}
DWORD WINAPI get_capabilities(DWORD user,DWORD flags,XINPUT_CAPABILITIES *out) {
    auto &b=bridge();
    if (user>=noSlot || user!=b.slot.load() || !out || (flags&~XINPUT_FLAG_GAMEPAD))
        return b.capabilities(user,flags,out);
    *out={};
    out->Type=XINPUT_DEVTYPE_GAMEPAD;
    out->SubType=XINPUT_DEVSUBTYPE_GAMEPAD;
    out->Flags=XINPUT_CAPS_FFB_SUPPORTED;
    out->Gamepad={0xf3ff,255,255,-1,-1,-1,-1};
    out->Vibration={65535,65535};
    return ERROR_SUCCESS;
}
DWORD WINAPI set_state(DWORD user,XINPUT_VIBRATION *motors) {
    auto &b=bridge();
    if (user>=noSlot || user!=b.slot.load() || !motors) return b.vibration(user,motors);
    b.motors.store(motors->wLeftMotorSpeed|(DWORD(motors->wRightMotorSpeed)<<16));
    return ERROR_SUCCESS;
}

bool enable_xinput(Bridge &b) {
    auto module=LoadLibraryExW(L"xinput1_4.dll",nullptr,LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!module) return false;
    void *entries[4]{};
    unsigned count{};
    auto add=[&](LPCSTR name,auto detour,auto &original) {
        auto address=reinterpret_cast<void *>(GetProcAddress(module,name));
        void *next{};
        if (!address || MH_CreateHook(address,reinterpret_cast<void *>(detour),&next)!=MH_OK) return false;
        entries[count++]=address;
        original=reinterpret_cast<std::remove_reference_t<decltype(original)>>(next);
        return true;
    };
    bool ok=add("XInputGetState",get_state,b.state) &&
            add("XInputGetCapabilities",get_capabilities,b.capabilities) &&
            add("XInputSetState",set_state,b.vibration);
    // Some clients ask for the extended state (Guide button) by ordinal.
    if (ok) add(MAKEINTRESOURCEA(100),get_extended,b.extended);
    for (unsigned i=0;ok && i<count;++i) ok=MH_EnableHook(entries[i])==MH_OK;
    if (!ok) for (unsigned i=0;i<count;++i) MH_RemoveHook(entries[i]);
    return ok;
}

// A physical pad that appears in our slot takes precedence. Query Windows
// on the reader thread, never from the game's frame or button polling path.
DWORD free_slot(Bridge &b,DWORD current) {
    XINPUT_CAPABILITIES caps{};
    auto vacant=[&](DWORD i) {return b.capabilities(i,0,&caps)==ERROR_DEVICE_NOT_CONNECTED;};
    if (current<noSlot && vacant(current)) return current;
    for (DWORD i=0;i<noSlot;++i) if (vacant(i)) return i;
    return noSlot;
}

void poll(Bridge &b) {
    Reader reader;
    // Sleep(4) alone may take a full desktop timer tick. Only request
    // high resolution while receiving reports from a live controller.
    struct Timer {
        HANDLE handle=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_ALL_ACCESS);
        ~Timer() {if (handle) CloseHandle(handle);}
    } timer;
    ULONGLONG probe{},lastInput{};
    bool wasActive{};
    for (;;) {
        DWORD pid{};
        GetWindowThreadProcessId(GetForegroundWindow(),&pid);
        const bool focused=pid==GetCurrentProcessId();
        Sample sample{};
        const bool active=reader.poll(b.direct,focused,sample);
        b.ports=unsigned(reader.interfaces());
        const auto now=GetTickCount64();
        DWORD slot=b.slot.load();
        if (b.direct) {
            if (active) lastInput=now;
            if (!active && focused && now-lastInput>250) slot=noSlot;
            if (active && (!wasActive || now>=probe)) {
                slot=free_slot(b,slot);
                probe=now+1000;
            }
            if (!active || slot!=b.slot.load()) b.motors=0;
            const DWORD motors=b.motors.load();
            reader.rumble(WORD(motors),WORD(motors>>16));
        }
        {
            std::lock_guard lock(b.guard);
            if (active && !wasActive) ++b.connections;
            b.input.update(sample,active && (!b.direct || slot<noSlot),b.direct);
            b.slot=slot;
        }
        wasActive=active;
        LARGE_INTEGER due{};
        due.QuadPart=-40000;
        if (active && timer.handle && SetWaitableTimer(timer.handle,&due,0,nullptr,nullptr,FALSE))
            WaitForSingleObject(timer.handle,INFINITE);
        else Sleep(!focused?80:active?4:24);
    }
}
}

bool start(bool direct,std::ostream &log) {
    auto &b=bridge();
    b.direct=direct;
    if (direct && !enable_xinput(b)) {
        log<<"Steam Controller XInput unavailable"<<std::endl;
        return false;
    }
    try {
        std::thread([&b] {
            try {poll(b);}
            catch (...) {b.slot=noSlot; b.ports=0; std::lock_guard lock(b.guard); b.input={};}
        }).detach();
        return true;
    } catch (...) {return false;}
}

Touch read_touch() {
    auto &b=bridge();
    std::lock_guard lock(b.guard);
    const auto touch=b.input.consume();
    if (touch.press) ++b.presses;
    return touch;
}
void report(std::ostream &log) {
    auto &b=bridge();
    struct Status {
        unsigned ports,connections,presses;
        DWORD slot;
        bool operator==(const Status &) const=default;
    };
    static Status previous{0,0,0,noSlot};
    const Status now{b.ports.load(),b.connections.load(),b.presses.load(),b.slot.load()};
    if (now==previous) return;
    previous=now;
    log<<"Steam Controller interfaces="<<now.ports<<" activations="<<now.connections<<" clicks="<<now.presses;
    if (b.direct) log<<" slot="<<(now.slot==noSlot?-1:int(now.slot));
    log<<std::endl;
}
}
