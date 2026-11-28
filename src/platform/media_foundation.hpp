#pragma once

#include "maicord/core/name_list.hpp"
#include "maicord/core/win32_kernel.hpp"
#include "maicord/core/win32_process.hpp"
#include "maicord/sys/media_foundation.hpp"

// mfplat.dll for the AAC decoder (decode/aac_decoder.cpp) and the Go Live encoder (encode/gpu_stream_encoder.cpp):
// the client never imports Media Foundation. The first start loads it and fills the table, and the process keeps
// both: Windows keeps mfplat.dll loaded after its first MFStartup, so a FreeLibrary would not unload it.

namespace maicord {

struct MfTypeInfo { // MFT_REGISTER_TYPE_INFO
    GUID major, subtype;
};

// One function pointer per name of media_foundation_start's list, in order.
struct MediaFoundation {
    HRESULT(WINAPI* startup)(ULONG, DWORD);
    HRESULT(WINAPI* shutdown)();
    HRESULT(WINAPI* enumerate)(GUID, UINT32, const MfTypeInfo*, const MfTypeInfo*, IMFAttributes*, IMFActivate***,
                               UINT32*);
    HRESULT(WINAPI* attributes)(IMFAttributes**, UINT32);
    HRESULT(WINAPI* media_type)(IMFMediaType**);
    HRESULT(WINAPI* sample)(IMFSample**);
    HRESULT(WINAPI* memory_buffer)(DWORD, DWORD, IMFMediaBuffer**); // aligned to a mask; 0 is byte alignment
    HRESULT(WINAPI* surface_buffer)(const IID&, IUnknown*, UINT, BOOL, IMFMediaBuffer**);
    HRESULT(WINAPI* device_manager)(UINT*, IMFDXGIDeviceManager**);
};

// MFStartup (lite): S_OK and *api, which the caller balances with api->shutdown(); else null and the failure of the
// load (a Win32 code), E_NOTIMPL for a missing function, or MFStartup's.
inline HRESULT media_foundation_start(const MediaFoundation** api) noexcept {
    static SRWLOCK lock;
    static MediaFoundation table;
    static HRESULT loaded = S_FALSE; // until the first start
    AcquireSRWLockExclusive(&lock);
    if (loaded == S_FALSE) {
        const HMODULE library = LoadLibraryExW(L"mfplat.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        loaded = library ? S_OK : HRESULT_FROM_WIN32(thread_last_error());
        void** slot = reinterpret_cast<void**>(&table);
        for (NameList names{"MFStartup\0MFShutdown\0MFTEnum2\0MFCreateAttributes\0MFCreateMediaType\0MFCreateSample\0"
                            "MFCreateAlignedMemoryBuffer\0MFCreateDXGISurfaceBuffer\0MFCreateDXGIDeviceManager\0"};
             loaded == S_OK && names; names.next(), ++slot)
            if (!(*slot = reinterpret_cast<void*>(GetProcAddress(library, names.at))))
                loaded = E_NOTIMPL;
    }
    HRESULT h = loaded;
    ReleaseSRWLockExclusive(&lock);
    if (SUCCEEDED(h))
        h = table.startup(MF_VERSION, MFSTARTUP_LITE);
    *api = SUCCEEDED(h) ? &table : nullptr;
    return h;
}

} // namespace maicord
