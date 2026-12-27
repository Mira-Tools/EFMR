#include "triton_hid.h"
#include <cfgmgr32.h>
#include <hidsdi.h>
#include <winioctl.h>
#include <hidclass.h>
#include <algorithm>
#include <array>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

namespace ef::triton {
// Valve Triton reports as documented in SDL's hidapi/steam/controller_structs.h.
// 0x47 puts a 16-bit sample timestamp immediately before the two pads.
bool decode(std::span<const uint8_t> r,Sample &out) {
    if (r.empty() || (r[0]!=0x42 && r[0]!=0x45 && r[0]!=0x47)) return false;
    if (r.size()<(r[0]==0x42?54:46)) return false;
    auto axis=[&](size_t offset) {
        int16_t value;
        std::memcpy(&value,r.data()+offset,sizeof(value));
        return value;
    };
    std::memcpy(&out.buttons,r.data()+2,sizeof(out.buttons));
    constexpr struct { uint32_t button; WORD mask; } keys[]={
        {A,XINPUT_GAMEPAD_A},{B,XINPUT_GAMEPAD_B},{X,XINPUT_GAMEPAD_X},{Y,XINPUT_GAMEPAD_Y},
        {View,XINPUT_GAMEPAD_BACK},{Menu,XINPUT_GAMEPAD_START},
        {LB,XINPUT_GAMEPAD_LEFT_SHOULDER},{RB,XINPUT_GAMEPAD_RIGHT_SHOULDER},
        {L3,XINPUT_GAMEPAD_LEFT_THUMB},{R3,XINPUT_GAMEPAD_RIGHT_THUMB},
        {Up,XINPUT_GAMEPAD_DPAD_UP},{Down,XINPUT_GAMEPAD_DPAD_DOWN},
        {Left,XINPUT_GAMEPAD_DPAD_LEFT},{Right,XINPUT_GAMEPAD_DPAD_RIGHT}
    };
    auto &p=out.pad;
    p.wButtons=0;
    for (auto key:keys) if (out.buttons&key.button) p.wButtons|=key.mask;
    p.bLeftTrigger=BYTE(std::max<int>(axis(6),0)>>7);
    p.bRightTrigger=BYTE(std::max<int>(axis(8),0)>>7);
    p.sThumbLX=axis(10);p.sThumbLY=axis(12);
    p.sThumbRX=axis(14);p.sThumbRY=axis(16);
    const size_t pads=r[0]==0x47?20:18;
    out.leftX=axis(pads);out.leftY=axis(pads+2);
    out.rightX=axis(pads+6);out.rightY=axis(pads+8);
    return true;
}

namespace {
constexpr USHORT valve=0x28de,wired=0x1302,puck=0x1304;

bool candidate(std::wstring_view path) {
    if (path.find(L"vid_28de&pid_1302")!=path.npos) return true;
    constexpr std::wstring_view slot=L"vid_28de&pid_1304&mi_0";
    const auto begin=path.find(slot);
    if (begin==path.npos) return false;
    const auto index=begin+slot.size();
    // The puck also exposes a management endpoint and keyboard/mouse collections.
    return index<path.size() && path[index]>=L'2' && path[index]<=L'5' && path.substr(index+1).starts_with(L"&col03#");
}

struct Transfer {
    OVERLAPPED io{};
    std::array<uint8_t,64> bytes{};
    bool pending{};
    Transfer() {io.hEvent=CreateEventW(nullptr,TRUE,FALSE,nullptr);}
    ~Transfer() {if (io.hEvent) CloseHandle(io.hEvent);}
    void cancel(HANDLE file) {
        if (!pending) return;
        CancelIoEx(file,&io);
        DWORD done;
        GetOverlappedResult(file,&io,&done,TRUE);
    }
};

// Addresses of pending OVERLAPPED requests must survive hotplug rescans.
struct Channel {
    std::wstring path;
    HANDLE file=INVALID_HANDLE_VALUE;
    HIDP_CAPS caps{};
    Transfer input,output;
    Sample sample{};
    ULONGLONG last{},maintenance{},resend{};
    uint16_t low{},high{};

    explicit Channel(std::wstring name):path(std::move(name)) {}
    ~Channel() {
        if (file==INVALID_HANDLE_VALUE) return;
        input.cancel(file);
        output.cancel(file);
        CloseHandle(file);
    }

    bool open(bool direct) {
        if (!input.io.hEvent || !output.io.hEvent) return false;
        file=CreateFileW(path.c_str(),direct?GENERIC_READ|GENERIC_WRITE:GENERIC_READ,
            FILE_SHARE_READ|FILE_SHARE_WRITE,nullptr,OPEN_EXISTING,FILE_FLAG_OVERLAPPED,nullptr);
        if (file==INVALID_HANDLE_VALUE) return false;
        HIDD_ATTRIBUTES a{sizeof(a)};
        PHIDP_PREPARSED_DATA data{};
        if (!HidD_GetAttributes(file,&a) || a.VendorID!=valve || (a.ProductID!=wired && a.ProductID!=puck) ||
            !HidD_GetPreparsedData(file,&data)) return false;
        const auto result=HidP_GetCaps(data,&caps);
        HidD_FreePreparsedData(data);
        return result==HIDP_STATUS_SUCCESS && caps.UsagePage==0xff00 && caps.Usage==1 &&
            caps.InputReportByteLength>=46 && caps.InputReportByteLength<=input.bytes.size();
    }

    bool read(ULONGLONG now) {
        // Drain queued states after a scheduling gap without waiting on an empty slot.
        for (unsigned i=0;i<32;++i) {
            DWORD count{};
            if (input.pending) {
                if (!GetOverlappedResult(file,&input.io,&count,FALSE)) return GetLastError()==ERROR_IO_INCOMPLETE;
                input.pending=false;
            } else if (!ReadFile(file,input.bytes.data(),caps.InputReportByteLength,&count,&input.io)) {
                input.pending=GetLastError()==ERROR_IO_PENDING;
                return input.pending;
            }
            if (!count) return false;
            const auto &r=input.bytes;
            if (decode({r.data(),count},sample)) last=now;
            else if (count>=2 && (r[0]==0x46 || r[0]==0x79) && r[1]==1) last=0;
        }
        return true;
    }

    bool writable() {
        if (!output.pending) return true;
        DWORD count{};
        if (!GetOverlappedResult(file,&output.io,&count,FALSE) && GetLastError()==ERROR_IO_INCOMPLETE)
            return false;
        output.pending=false;
        return true;
    }

    void maintain(ULONGLONG now) {
        if (now<maintenance || caps.FeatureReportByteLength!=output.bytes.size() || !writable()) return;
        // SET_SETTINGS_VALUES: temporarily suspend firmware desktop mappings.
        // Stop renewing on blur or close so the controller's watchdog restores them.
        output.bytes={1,0x87,3,9,0,0};
        DWORD count{};
        if (!DeviceIoControl(file,IOCTL_HID_SET_FEATURE,output.bytes.data(),caps.FeatureReportByteLength,
                             nullptr,0,&count,&output.io))
            output.pending=GetLastError()==ERROR_IO_PENDING;
        maintenance=now+3000;
    }

    void vibrate(uint16_t left,uint16_t right) {
        const auto now=GetTickCount64();
        if (left==low && right==high && ((!left && !right) || now<resend)) return;
        const auto length=caps.OutputReportByteLength;
        if (length<10 || length>output.bytes.size() || !writable()) return;
        // The 10-byte rumble report needs padding to the collection's output length on Windows.
        output.bytes={0x80,0,0,0,BYTE(left),BYTE(left>>8),0,BYTE(right),BYTE(right>>8),0};
        DWORD count{};
        if (!WriteFile(file,output.bytes.data(),length,&count,&output.io))
            output.pending=GetLastError()==ERROR_IO_PENDING;
        low=left;high=right;resend=now+40;
    }
};
}

struct Reader::State {
    std::vector<std::unique_ptr<Channel>> slots;
    ULONGLONG nextScan{};
    Channel *active{};
    bool direct{};

    void scan() {
        GUID hid;
        HidD_GetHidGuid(&hid);
        ULONG size{};
        if (CM_Get_Device_Interface_List_SizeW(&size,&hid,nullptr,CM_GET_DEVICE_INTERFACE_LIST_PRESENT)!=CR_SUCCESS ||
            !size) return;
        std::vector<wchar_t> paths(size);
        if (CM_Get_Device_Interface_ListW(&hid,nullptr,paths.data(),size,CM_GET_DEVICE_INTERFACE_LIST_PRESENT)
            !=CR_SUCCESS) return;
        for (auto p=paths.data();*p;p+=std::wcslen(p)+1) {
            _wcslwr_s(p,std::wcslen(p)+1);
            if (!candidate(p) || std::any_of(slots.begin(),slots.end(),[&](auto &s){return s->path==p;})) continue;
            auto slot=std::make_unique<Channel>(p);
            if (slot->open(direct)) slots.push_back(std::move(slot));
        }
    }
};

Reader::Reader():state(std::make_unique<State>()) {}
Reader::~Reader()=default;
size_t Reader::interfaces() const {return state->slots.size();}

bool Reader::poll(bool direct,bool focused,Sample &out) {
    auto &s=*state;
    out={};
    if (!focused || s.direct!=direct) {
        s.slots.clear();
        s.active=nullptr;
        s.nextScan=0;
        s.direct=direct;
    }
    if (!focused) return false;
    const auto now=GetTickCount64();
    if (!s.active && now>=s.nextScan) {
        s.scan();
        s.nextScan=now+2000;
    }
    std::erase_if(s.slots,[&](auto &slot){
        const bool alive=slot->read(now);
        if (!alive || !slot->last || now-slot->last>=250) {
            if (s.active==slot.get()) s.active=nullptr;
            slot->maintenance=0;
        }
        return !alive;
    });
    if (!s.active) {
        for (auto &slot:s.slots) if (slot->last && now-slot->last<250) {
            s.active=slot.get();
            break;
        }
    }
    if (!s.active) return false;
    if (direct) s.active->maintain(now);
    out=s.active->sample;
    return true;
}

void Reader::rumble(uint16_t low,uint16_t high) {
    if (state->direct && state->active) state->active->vibrate(low,high);
}
}
