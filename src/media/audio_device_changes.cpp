#include "audio_device_changes.hpp"
#include <atomic>
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <functiondiscoverykeys_devpkey.h>

class AudioDeviceChanges::Listener final : public IMMNotificationClient {
  public:
    std::atomic<unsigned> changed{0};
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG left = --refs;
        if (!left)
            delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void **out) override {
        if (!out)
            return E_POINTER;
        *out = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(IMMNotificationClient))
            return E_NOINTERFACE;
        *out = static_cast<IMMNotificationClient *>(this);
        AddRef();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (role != eCommunications)
            changed.fetch_or(flow == eRender ? playback : flow == eCapture ? microphone : both);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return topologyChanged(); }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return topologyChanged(); }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY key) override {
        // Some analog jacks retask an existing endpoint instead of changing its ID.
        if (IsEqualPropertyKey(key, PKEY_AudioEngine_DeviceFormat) ||
            IsEqualPropertyKey(key, PKEY_Device_FriendlyName))
            return topologyChanged();
        return S_OK;
    }
  private:
    static constexpr unsigned both = playback | microphone;
    std::atomic<ULONG> refs{1};
    HRESULT topologyChanged() {
        changed.fetch_or(both);
        return S_OK;
    }
};

void AudioDeviceChanges::start() {
    stop();
    HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    initializedCom = SUCCEEDED(init);
    if (FAILED(init) && init != RPC_E_CHANGED_MODE)
        return;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&devices))))
        return;
    listener = new Listener;
    if (FAILED(devices->RegisterEndpointNotificationCallback(listener))) {
        listener->Release();
        listener = nullptr;
    }
}
unsigned AudioDeviceChanges::take() { return listener ? listener->changed.exchange(0) : 0; }
void AudioDeviceChanges::stop() {
    if (listener) {
        devices->UnregisterEndpointNotificationCallback(listener);
        listener->Release();
        listener = nullptr;
    }
    if (devices)
        devices->Release();
    devices = nullptr;
    if (initializedCom)
        CoUninitialize();
    initializedCom = false;
}
