#pragma once

#include "maicord/core/base.hpp"
#include "maicord/core/win32_process.hpp"
#include "maicord/platform/audio/endpoint_watch.hpp"
#include "maicord/sys/wasapi.hpp"

namespace maicord {

// The WASAPI half of endpoint watching: the change bits (kAudioEndpoint*) and the ID comparison are shared with
// Linux in maicord/platform/audio/endpoint_watch.hpp.

// The COM-owned endpoint observer of an audio thread, in CoTaskMem storage. It owns a duplicate of the thread's wake
// event, so a callback racing unregistration never touches the thread's runtime; `active` gates signals after
// unregistration. A voice thread's observer (no `id`) signals device arrival and state changes and, unless the user
// chose a device, the change of its flow/role default. The media and notification playback threads' observer is
// pinned to one render endpoint (`id`, written before registration and immutable through the final Release): it
// signals the console render default's change and that endpoint's state change, removal or device-format change.
struct AudioEndpointNotify final : IMMNotificationClient {
    static void* operator new(usize, void* p) noexcept {
        return p;
    }
    volatile LONG references{1}, dirty{}, active{1};
    HANDLE event{};
    LPWSTR id{};
    usize id_chars{};
    EDataFlow flow{}; // zero: eRender
    ERole role{};     // zero: eConsole
    bool device_chosen{};
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** p) override {
        if (!p)
            return E_POINTER;
        *p = nullptr;
        if (iid != __uuidof(IUnknown) && iid != __uuidof(IMMNotificationClient))
            return E_NOINTERFACE;
        *p = static_cast<IMMNotificationClient*>(this);
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&references));
    }
    ULONG STDMETHODCALLTYPE Release() override {
        const LONG count = InterlockedDecrement(&references);
        if (!count) {
            if (event)
                CloseHandle(event);
            CoTaskMemFree(id);
            this->~AudioEndpointNotify();
            CoTaskMemFree(this);
        }
        return static_cast<ULONG>(count);
    }
    void signal(LONG flags) noexcept {
        if (!InterlockedCompareExchange(&active, 0, 0))
            return;
        InterlockedOr(&dirty, flags);
        SetEvent(event);
    }
    bool matches(LPCWSTR value) const noexcept {
        return audio_endpoint_id_matches(value, id, id_chars);
    }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow changed_flow, ERole changed_role, LPCWSTR) override {
        if (!device_chosen && changed_flow == flow && changed_role == role)
            signal(kAudioEndpointDefaultChanged);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR value, DWORD) override {
        if (!id || matches(value))
            signal(kAudioEndpointTopologyChanged);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override {
        if (!id)
            signal(kAudioEndpointTopologyChanged);
        return S_OK;
    }
    // A voice thread learns of the loss of its open endpoint from AUDCLNT_E_DEVICE_INVALIDATED.
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR value) override {
        if (matches(value))
            signal(kAudioEndpointTopologyChanged);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR value, const PROPERTYKEY key) override {
        // SDK PKEY_AudioEngine_DeviceFormat, as a local value to avoid a propsys/GUID import. Volume
        // and name changes do not restart active playback.
        constexpr GUID format{0xf19f064d, 0x082c, 0x4e27, {0xbc, 0x73, 0x68, 0x82, 0xa1, 0xbb, 0x8e, 0x4c}};
        if (!key.pid && key.fmtid == format && matches(value))
            signal(kAudioEndpointTopologyChanged);
        return S_OK;
    }
};

// Unregisters and releases the observer.
__declspec(noinline) inline void pinned_endpoint_close(IMMDeviceEnumerator* enumerator,
                                                       AudioEndpointNotify** callback) noexcept {
    AudioEndpointNotify* const observer = *callback;
    if (observer)
        InterlockedExchange(&observer->active, 0);
    if (enumerator && observer)
        enumerator->UnregisterEndpointNotificationCallback(observer);
    com_release(*callback);
}

// A new observer in *callback (null when out of memory) whose wake event is a duplicate of `wake`.
inline HRESULT endpoint_notify_create(HANDLE wake, AudioEndpointNotify** callback) noexcept {
    void* memory = CoTaskMemAlloc(sizeof(AudioEndpointNotify));
    if (!memory)
        return E_OUTOFMEMORY;
    *callback = new (memory) AudioEndpointNotify;
    return DuplicateHandle(current_process(), wake, current_process(), &(*callback)->event, 0, FALSE,
                           DUPLICATE_SAME_ACCESS)
               ? S_OK
               : HRESULT_FROM_WIN32(thread_last_error());
}

// The media and notification playback threads share the life of their pinned observer. Each owns the observer
// (*callback) and its device enumerator. One out-of-line body of each serves both threads.

// Pins the observer to the endpoint `*id` (taking over the ID's memory), unless it already is; its wake event is a
// duplicate of `wake`.
__declspec(noinline) inline HRESULT pinned_endpoint_refresh(IMMDeviceEnumerator* enumerator,
                                                            AudioEndpointNotify** callback, HANDLE wake,
                                                            LPWSTR* id) noexcept {
    if (!*id || !**id)
        return E_UNEXPECTED;
    if (*callback && (*callback)->matches(*id))
        return S_OK;
    pinned_endpoint_close(enumerator, callback);
    HRESULT h = endpoint_notify_create(wake, callback);
    if (!*callback)
        return h;
    AudioEndpointNotify* const pinned = *callback;
    pinned->id = *id;
    *id = nullptr;
    // GetId supplies a terminated full opaque ID; no guessed truncation/hash.
    while (pinned->id[pinned->id_chars])
        ++pinned->id_chars;
    if (SUCCEEDED(h))
        h = enumerator->RegisterEndpointNotificationCallback(pinned);
    if (FAILED(h))
        pinned_endpoint_close(enumerator, callback);
    return h;
}

// Whether the console render default is no longer the endpoint the observer is pinned to (the notification of the
// change is advisory: revalidated on the worker before an unchanged stream is disturbed).
__declspec(noinline) inline bool pinned_endpoint_default_changed(IMMDeviceEnumerator* enumerator,
                                                                 const AudioEndpointNotify* callback) noexcept {
    IMMDevice* device = nullptr;
    LPWSTR id = nullptr;
    HRESULT h = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    if (SUCCEEDED(h))
        h = device->GetId(&id);
    const bool changed = FAILED(h) || !callback || !callback->matches(id);
    CoTaskMemFree(id);
    com_release(device);
    return changed;
}

// Creates the device enumerator and registers an observer of the voice thread's flow and role that signals wake. On
// failure the caller still releases whatever was acquired through audio_endpoint_unwatch.
inline HRESULT audio_endpoint_watch(EDataFlow flow, ERole role, bool device_chosen, HANDLE wake,
                                    IMMDeviceEnumerator** enumerator, AudioEndpointNotify** notify) noexcept {
    HRESULT h = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                 __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(enumerator));
    if (SUCCEEDED(h))
        h = endpoint_notify_create(wake, notify);
    if (FAILED(h))
        return h;
    (*notify)->flow = flow;
    (*notify)->role = role;
    (*notify)->device_chosen = device_chosen;
    return (*enumerator)->RegisterEndpointNotificationCallback(*notify);
}

inline void audio_endpoint_unwatch(IMMDeviceEnumerator*& enumerator, AudioEndpointNotify*& notify) noexcept {
    pinned_endpoint_close(enumerator, &notify);
    com_release(enumerator);
}

} // namespace maicord
