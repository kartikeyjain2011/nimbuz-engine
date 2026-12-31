// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK - Virtual Audio Sink selection (Windows)
 * Namespace: nsdk::audio
 *
 * Sunshine 1:1 port of the virtual-audio-sink mechanism
 * (.sunshine-ref/src/platform/windows/audio.cpp: audio_control_t).
 *
 * WHY: A cloud gaming host has NO physical speakers. Windows will not produce an
 * audio mix (and WASAPI loopback yields silence) unless a render endpoint is the
 * default device. Sunshine solves this with a VIRTUAL audio sink - by default the
 * "Steam Streaming Speakers" driver (Valve, production-signed, WHQL) - which it
 * sets as the default render endpoint. The game then renders into that virtual
 * sink and our WASAPILoopbackCapture (default render endpoint + AUDCLNT_STREAMFLAGS_LOOPBACK)
 * captures the mix. This is exactly Sunshine's model and is verified present and
 * OK inside gs-test ("Steam Streaming Speakers", endpoint state OK).
 *
 * The VirtualDrivers "Virtual-Audio-Driver" (VAD) is the open alternative, but it
 * is test-signed; with Secure Boot ON (our golden image) it cannot load. The
 * Steam Streaming Speakers driver is production-signed and loads under Secure Boot,
 * so it is the correct enterprise choice for the sealed image - the same choice
 * Sunshine makes by default (config::audio.virtual_sink empty => match_steam_speakers()).
 *
 * Mechanism (Sunshine audio_control_t::set_sink 1:1):
 *   1. Enumerate active render endpoints (IMMDeviceEnumerator::EnumAudioEndpoints).
 *   2. Match by adapter friendly name (PKEY_DeviceInterface_FriendlyName ==
 *      "Steam Streaming Speakers") or endpoint friendly name contains it.
 *   3. Set that endpoint as the default for ALL roles (eConsole/eMultimedia/
 *      eCommunications) via the undocumented IPolicyConfig::SetDefaultEndpoint -
 *      the same private COM interface Sunshine uses (there is no public API to set
 *      the default audio device).
 *
 * Requires: ole32.lib, mmdevapi.lib (both already linked by sdk/CMakeLists.txt).
 *
 * MIT License - Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef _WIN32

#include <string>

namespace nsdk::audio
{
    class VirtualAudioSink
    {
    public:
        // Default virtual sink, matching Sunshine's default (adapter friendly name).
        static constexpr const wchar_t* kSteamStreamingSpeakers = L"Steam Streaming Speakers";

        // Find the virtual audio sink (by adapter/endpoint friendly name) and set it
        // as the default render endpoint for all roles, so the game outputs to it and
        // WASAPI loopback captures the mix.
        //
        // @param preferredName  Adapter/endpoint friendly name to match. Defaults to
        //                       "Steam Streaming Speakers" (Sunshine default).
        // @return true if a matching sink was found AND set as default for >=1 role.
        static bool SelectDefaultVirtualSink(const std::wstring& preferredName = kSteamStreamingSpeakers);

        // Query-only: is a render endpoint matching preferredName present + active?
        static bool IsVirtualSinkPresent(const std::wstring& preferredName = kSteamStreamingSpeakers);

        // Returns the friendly name of the current default render endpoint (UTF-8),
        // or empty string on error. For logging/verification.
        static std::string CurrentDefaultRenderName();
    };

} // namespace nsdk::audio

#endif // _WIN32
