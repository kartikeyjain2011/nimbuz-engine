// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK - Virtual Audio Sink selection (Windows Implementation)
 * Namespace: nsdk::audio
 *
 * Sunshine 1:1 (.sunshine-ref/src/platform/windows/audio.cpp). Selects the
 * "Steam Streaming Speakers" virtual render endpoint and sets it as the system
 * default for all roles via the undocumented IPolicyConfig interface - the same
 * private COM interface Sunshine uses, because Windows exposes NO public API to
 * set the default audio endpoint.
 *
 * Verified references:
 *   - Microsoft Core Audio MMDevice API (IMMDeviceEnumerator::EnumAudioEndpoints,
 *     IMMDevice::OpenPropertyStore, PKEY_Device_FriendlyName /
 *     PKEY_DeviceInterface_FriendlyName): learn.microsoft.com/windows/win32/coreaudio
 *   - IPolicyConfig (CLSID_CPolicyConfigClient / IID_IPolicyConfig) - the
 *     reverse-engineered private interface used by Sunshine, EarTrumpet, and
 *     nircmd to set the default endpoint. Sunshine: audio_control_t::set_sink ->
 *     policy->SetDefaultEndpoint(device_id, ERole) for every ERole.
 *
 * Requires: ole32.lib, mmdevapi.lib (linked in sdk/CMakeLists.txt).
 *
 * MIT License - Copyright (c) 2025 NimbusPlay
 */

#ifdef _WIN32

#include "VirtualAudioSink.h"
#include "transports/transport-nimbus/NLog.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <functiondiscoverykeys_devpkey.h>
#include <propvarutil.h>
#include <objbase.h>
#include <string>
#include <vector>

#pragma comment(lib, "ole32.lib")

namespace
{
    constexpr const char* LOG_TAG = "VirtualAudioSink";

    // -------------------------------------------------------------------------
    // IPolicyConfig - undocumented Windows interface for setting the default
    // audio endpoint. Same definition Sunshine / EarTrumpet / nircmd use.
    // CLSID_CPolicyConfigClient {870af99c-171d-4f9e-af0d-e63df40c2bc9}
    // IID_IPolicyConfig          {f8679f50-850a-41cf-9c72-430f290290c8}
    // We only need SetDefaultEndpoint; the rest of the vtable is declared so the
    // layout matches (calling convention + slot order verified against Sunshine).
    // -------------------------------------------------------------------------
    interface DECLSPEC_UUID("f8679f50-850a-41cf-9c72-430f290290c8") IPolicyConfig;

    const CLSID CLSID_CPolicyConfigClient_ =
        { 0x870af99c, 0x171d, 0x4f9e, { 0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9 } };
    const IID IID_IPolicyConfig_ =
        { 0xf8679f50, 0x850a, 0x41cf, { 0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8 } };

    MIDL_INTERFACE("f8679f50-850a-41cf-9c72-430f290290c8")
    IPolicyConfig : public IUnknown
    {
    public:
        virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, WAVEFORMATEX**) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, WAVEFORMATEX**) = 0;
        virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, WAVEFORMATEX*, WAVEFORMATEX*) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, struct DeviceShareMode*) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, struct DeviceShareMode*) = 0;
        virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR wszDeviceId, ERole eRole) = 0;
        virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
    };

    struct CoInit
    {
        bool ok = false;
        CoInit()
        {
            HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            // RPC_E_CHANGED_MODE: COM is usable but this call took no reference,
            // so it must not be balanced with CoUninitialize.
            ok = SUCCEEDED(hr);
        }
        ~CoInit() { if (ok) CoUninitialize(); }
    };

    std::string ToUtf8(const wchar_t* w)
    {
        if (!w) return {};
        int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
        if (n <= 0) return {};
        std::string s(static_cast<size_t>(n - 1), '\0');
        WideCharToMultiByte(CP_UTF8, 0, w, -1, s.data(), n, nullptr, nullptr);
        return s;
    }

    // Read a string property (PKEY) from a device's property store.
    std::wstring ReadStringProp(IMMDevice* dev, const PROPERTYKEY& key)
    {
        if (!dev) return {};
        IPropertyStore* store = nullptr;
        if (FAILED(dev->OpenPropertyStore(STGM_READ, &store)) || !store) return {};
        PROPVARIANT v; PropVariantInit(&v);
        std::wstring out;
        if (SUCCEEDED(store->GetValue(key, &v)) && v.vt == VT_LPWSTR && v.pwszVal)
            out = v.pwszVal;
        PropVariantClear(&v);
        store->Release();
        return out;
    }

    bool NameMatches(const std::wstring& endpointName, const std::wstring& adapterName,
                     const std::wstring& wanted)
    {
        // Sunshine matches the adapter friendly name exactly ("Steam Streaming Speakers")
        // and we additionally accept the endpoint name containing it ("Speakers (Steam
        // Streaming Speakers)") for robustness.
        if (!adapterName.empty() && adapterName == wanted) return true;
        if (!endpointName.empty() && endpointName.find(wanted) != std::wstring::npos) return true;
        return false;
    }
}

namespace nsdk::audio
{
    // Find the device id (CoTaskMem wstring) of the first ACTIVE render endpoint
    // whose adapter/endpoint friendly name matches `wanted`. Out param ownership:
    // caller must CoTaskMemFree the returned id (we copy into std::wstring instead).
    static bool FindRenderEndpointId(const std::wstring& wanted, std::wstring& outId,
                                     std::wstring& outFriendly)
    {
        IMMDeviceEnumerator* en = nullptr;
        HRESULT hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                      __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&en));
        if (FAILED(hr) || !en) return false;

        IMMDeviceCollection* coll = nullptr;
        hr = en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, &coll);
        bool found = false;
        if (SUCCEEDED(hr) && coll)
        {
            UINT count = 0; coll->GetCount(&count);
            for (UINT i = 0; i < count && !found; ++i)
            {
                IMMDevice* dev = nullptr;
                if (FAILED(coll->Item(i, &dev)) || !dev) continue;

                std::wstring endpointName = ReadStringProp(dev, PKEY_Device_FriendlyName);
                std::wstring adapterName  = ReadStringProp(dev, PKEY_DeviceInterface_FriendlyName);

                if (NameMatches(endpointName, adapterName, wanted))
                {
                    LPWSTR id = nullptr;
                    if (SUCCEEDED(dev->GetId(&id)) && id)
                    {
                        outId = id;
                        outFriendly = endpointName.empty() ? adapterName : endpointName;
                        CoTaskMemFree(id);
                        found = true;
                    }
                }
                dev->Release();
            }
            coll->Release();
        }
        en->Release();
        return found;
    }

    bool VirtualAudioSink::SelectDefaultVirtualSink(const std::wstring& preferredName)
    {
        CoInit co;

        std::wstring deviceId, friendly;
        if (!FindRenderEndpointId(preferredName, deviceId, friendly))
        {
            NLog::Warning(LOG_TAG,
                "Virtual audio sink '%s' not found among active render endpoints. "
                "Audio loopback may capture silence until a render endpoint exists.",
                ToUtf8(preferredName.c_str()).c_str());
            return false;
        }

        IPolicyConfig* policy = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_CPolicyConfigClient_, nullptr, CLSCTX_ALL,
                                      IID_IPolicyConfig_, reinterpret_cast<void**>(&policy));
        if (FAILED(hr) || !policy)
        {
            NLog::Error(LOG_TAG, "CoCreateInstance(IPolicyConfig) failed: hr=0x%08lx",
                        static_cast<unsigned long>(hr));
            return false;
        }

        // Set as default for every role (Sunshine: for x in 0..ERole_enum_count).
        const ERole roles[] = { eConsole, eMultimedia, eCommunications };
        int failures = 0;
        for (ERole r : roles)
        {
            HRESULT rh = policy->SetDefaultEndpoint(deviceId.c_str(), r);
            if (FAILED(rh)) ++failures;
        }
        policy->Release();

        if (failures == static_cast<int>(sizeof(roles) / sizeof(roles[0])))
        {
            NLog::Error(LOG_TAG, "SetDefaultEndpoint failed for all roles on '%s'",
                        ToUtf8(friendly.c_str()).c_str());
            return false;
        }

        NLog::Info(LOG_TAG, "Default render endpoint set to virtual sink '%s' (%d/%d roles)",
                   ToUtf8(friendly.c_str()).c_str(),
                   static_cast<int>(sizeof(roles) / sizeof(roles[0])) - failures,
                   static_cast<int>(sizeof(roles) / sizeof(roles[0])));
        return true;
    }

    bool VirtualAudioSink::IsVirtualSinkPresent(const std::wstring& preferredName)
    {
        CoInit co;
        std::wstring id, friendly;
        return FindRenderEndpointId(preferredName, id, friendly);
    }

    std::string VirtualAudioSink::CurrentDefaultRenderName()
    {
        CoInit co;
        IMMDeviceEnumerator* en = nullptr;
        if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
                                    __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&en))) || !en)
            return {};
        IMMDevice* dev = nullptr;
        std::string out;
        if (SUCCEEDED(en->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) && dev)
        {
            out = ToUtf8(ReadStringProp(dev, PKEY_Device_FriendlyName).c_str());
            dev->Release();
        }
        en->Release();
        return out;
    }

} // namespace nsdk::audio

#endif // _WIN32
