#include "gamemute.h"
#include <windows.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>

namespace gamemute {
namespace {

// Calls fn(ISimpleAudioVolume*) for every audio session of this process on every active render device.
// Returns the number of sessions visited.
template <typename Fn>
int ForEachSession(Fn fn) {
    HRESULT hrInit = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    int n = 0;
    IMMDeviceEnumerator* en = nullptr;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                   reinterpret_cast<void**>(&en)))) {
        IMMDeviceCollection* devs = nullptr;
        if (SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &devs))) {
            UINT count = 0;
            devs->GetCount(&count);
            for (UINT d = 0; d < count; d++) {
                IMMDevice* dev = nullptr;
                if (FAILED(devs->Item(d, &dev))) continue;
                IAudioSessionManager2* mgr = nullptr;
                if (SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager2), CLSCTX_ALL, nullptr, reinterpret_cast<void**>(&mgr)))) {
                    IAudioSessionEnumerator* sess = nullptr;
                    if (SUCCEEDED(mgr->GetSessionEnumerator(&sess))) {
                        int sc = 0;
                        sess->GetCount(&sc);
                        for (int i = 0; i < sc; i++) {
                            IAudioSessionControl* ctl = nullptr;
                            if (FAILED(sess->GetSession(i, &ctl))) continue;
                            IAudioSessionControl2* ctl2 = nullptr;
                            DWORD pid = 0;
                            if (SUCCEEDED(ctl->QueryInterface(__uuidof(IAudioSessionControl2), reinterpret_cast<void**>(&ctl2)))) {
                                ctl2->GetProcessId(&pid);
                                ctl2->Release();
                            }
                            if (pid == GetCurrentProcessId()) {
                                ISimpleAudioVolume* vol = nullptr;
                                if (SUCCEEDED(ctl->QueryInterface(__uuidof(ISimpleAudioVolume), reinterpret_cast<void**>(&vol)))) {
                                    fn(vol);
                                    vol->Release();
                                    n++;
                                }
                            }
                            ctl->Release();
                        }
                        sess->Release();
                    }
                    mgr->Release();
                }
                dev->Release();
            }
            devs->Release();
        }
        en->Release();
    }
    if (SUCCEEDED(hrInit)) CoUninitialize();
    return n;
}

}  // namespace

bool Set(bool muted) {
    return ForEachSession([&](ISimpleAudioVolume* v) { v->SetMute(muted ? TRUE : FALSE, nullptr); }) > 0;
}

bool Get() {
    bool any = false, muted = true;
    ForEachSession([&](ISimpleAudioVolume* v) {
        BOOL m = FALSE;
        v->GetMute(&m);
        any = true;
        if (!m) muted = false;
    });
    return any && muted;
}

}  // namespace gamemute
