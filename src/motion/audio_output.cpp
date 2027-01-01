#include "audio_output.h"
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>
#include <cstdio>
#include <stdexcept>

namespace ef::motion {
using Microsoft::WRL::ComPtr;
void check(HRESULT result,const char *step) {
    if (result==AUDCLNT_E_DEVICE_INVALIDATED || result==AUDCLNT_E_RESOURCES_INVALIDATED) throw DeviceLost{};
    if (FAILED(result)) {
        char text[96];
        sprintf_s(text,"%s 0x%08lx",step,static_cast<unsigned long>(result));
        throw std::runtime_error(text);
    }
}
struct AudioOutput::State {
    ComPtr<IAudioClient> client;
    ComPtr<IAudioRenderClient> render;
    ComPtr<IAudioClock> clock;
    UINT32 capacity{};
    UINT64 frequency{};
};
AudioOutput::AudioOutput(double seconds):state(std::make_unique<State>()) {
    auto &s=*state;
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator),nullptr,CLSCTX_ALL,IID_PPV_ARGS(&devices)),"audio devices");
    check(devices->GetDefaultAudioEndpoint(eRender,eMultimedia,&device),"audio output");
    check(device->Activate(__uuidof(IAudioClient),CLSCTX_ALL,nullptr,&s.client),"audio output");
    WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT,WORD(channels),rate,rate*channels*4,WORD(channels*4),32,0};
    check(s.client->Initialize(AUDCLNT_SHAREMODE_SHARED,AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM|AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                     REFERENCE_TIME(seconds*1e7),0,&format,nullptr),"audio format");
    check(s.client->GetBufferSize(&s.capacity),"audio buffer");
    check(s.client->GetService(IID_PPV_ARGS(&s.render)),"audio buffer");
    check(s.client->GetService(IID_PPV_ARGS(&s.clock)),"audio clock");
    check(s.clock->GetFrequency(&s.frequency),"audio clock");
}
AudioOutput::~AudioOutput() {state->client->Stop();}
uint32_t AudioOutput::capacity() const {return state->capacity;}
uint32_t AudioOutput::queued() const {
    UINT32 n{};
    check(state->client->GetCurrentPadding(&n),"audio output");
    return n;
}
float *AudioOutput::lock(uint32_t frames) {
    BYTE *data{};
    check(state->render->GetBuffer(frames,&data),"audio buffer");
    return reinterpret_cast<float *>(data);
}
void AudioOutput::unlock(uint32_t frames) {check(state->render->ReleaseBuffer(frames,0),"audio buffer");}
void AudioOutput::run(bool on) {check(on?state->client->Start():state->client->Stop(),"audio output");}
double AudioOutput::heard(uint64_t &when) const {
    UINT64 at{},moment{};
    check(state->clock->GetPosition(&at,&moment),"audio clock");
    when=moment;
    return double(at)/double(state->frequency);
}
}
