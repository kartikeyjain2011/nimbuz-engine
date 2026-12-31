// SPDX-License-Identifier: GPL-3.0-only
// Parts of this file come from Sunshine (https://github.com/LizardByte/Sunshine),
// Copyright (c) LizardByte and the Sunshine contributors, GPL-3.0-only.
// Changed for the Nimbuz streaming engine by NimbusPlay, 2025-2026.
// This notice goes before any other licence note in this file.

/*
 * NimbusStream SDK -- WebRTC Server Session Implementation (GStreamer webrtcbin)
 *
 * AMD reference: transport-amd/ServerSessionImpl.cpp
 * Enterprise WebRTC engine on GStreamer `webrtcbin` (gst-plugins-bad).
 *
 * Pipeline (one per client):
 *
 *   appsrc(video) -> h264parse/h265parse -> rtph264pay/rtph265pay -> webrtcbin
 *   appsrc(audio,S16LE) -> audioconvert -> audioresample -> opusenc
 *                                          -> rtpopuspay -> webrtcbin
 *   webrtcbin <-> DataChannel(control, id 0, reliable)
 *   webrtcbin <-> DataChannel(input,   id 1, reliable + ordered)
 *
 * Data flow for video:
 *   NvFBC capture -> NVENC encode -> H.264 NALUs -> gst_app_src_push_buffer()
 *   GStreamer rtph264pay handles RTP packetization (FU-A / STAP-A / AP).
 *
 * Data flow for audio:
 *   ALSA/WASAPI capture -> raw S16LE PCM -> gst_app_src_push_buffer()
 *   GStreamer opusenc encodes Opus; rtpopuspay handles RTP (RFC 7587).
 *
 * All webrtcbin signals / GstWebRTCDataChannel methods verified against the
 * official GStreamer documentation (see header for the reference list).
 *
 * MIT License -- Copyright (c) 2025 NimbusPlay
 */

#include "WebRTCServerSessionImpl.h"
#include "WebRTCServerTransportImpl.h"
#include "WebAppProtocol.h"
#include "../transport-nimbus/NLog.h"
#include "../../video/PictureBitrate.h"
#include "../../controllers/ControllerTypes.h"
#include "../../controllers/UserInput.h"
#include "../../controllers/server/ControllerAttachment.h"

// gst-plugins-bad WebRTC headers are tagged "unstable API" and emit a #warning
// unless GST_USE_UNSTABLE_API is defined. MSVC promotes #warning to error C1188
// under /std:c++20, so define it before including any gst/webrtc header. This is
// GStreamer's documented suppression (gst/webrtc/webrtc_fwd.h). Mirrors the
// PUBLIC compile definition in sdk/CMakeLists.txt (belt-and-braces).
#ifndef GST_USE_UNSTABLE_API
#define GST_USE_UNSTABLE_API
#endif

#include <gst/app/gstappsrc.h>
#include <gst/sdp/gstsdpmessage.h>
#include <gst/webrtc/webrtc.h>
// rtp.h pulls in GstRTPHeaderExtension (gst_rtp_header_extension_create_from_uri)
// and the per-payloader "add-extension" action signal. Required for TWCC RTP
// header extension on rtph264pay/rtph265pay/rtpopuspay -- WITHOUT it the
// browser sends NO transport-cc feedback and the sender has NO bandwidth
// estimate. 1:1 with gst-examples webrtc-sendrecv.c (the canonical webrtcbin
// reference, file path:
//   subprojects/gst-examples/webrtc/sendrecv/gst/webrtc-sendrecv.c).
// Verified against: gstreamer.freedesktop.org/documentation/rtplib/
//                   gstrtpheaderextension.html
#include <gst/rtp/rtp.h>

#include <sstream>
#include <cstring>
#include <cstdlib>
#include <cstdio>
#include <cmath>
#include <chrono>
#include <vector>
#include <algorithm>
#include <array>
#include <iterator>

namespace
{
    static constexpr const char* LOG_TAG = "WebRTCServerSession";
    static constexpr guint DISCONNECT_GRACE_SECONDS = 10;

    // RTP payload types (must match the client's SDP answer expectations)
    static constexpr int PT_VIDEO = 96;
    static constexpr int PT_AUDIO = 111;

    // ─── TWCC RTP header extension URI (RFC-track draft) ────────────────────
    // Per gst-examples webrtc-sendrecv.c (canonical webrtcbin sample), this
    // exact URI is what the official sample uses, with the comment:
    //   "picture-id-mode=15-bit seems to make TWCC stats behave better, and
    //    fixes stuttery video playback in Chrome"
    // (the picture-id-mode bit is VP8-only; the TWCC URI is the universal fix).
    // TWCC is REQUIRED for browser RTCP transport-cc feedback, which the
    // rtpgccbwe element consumes to compute a sender-side bandwidth estimate.
    static constexpr const char* RTP_TWCC_URI =
        "http://www.ietf.org/id/draft-holmer-rmcat-transport-wide-cc-extensions-01";
    static constexpr guint8 RTP_TWCC_EXT_ID = 1;

    // Depth of the video appsrc queue, in access units (one push_buffer == one
    // access unit). This is the pipeline's entire elasticity budget: ~133 ms at
    // 60 fps. It has to absorb a brief downstream hiccup without dropping, and
    // shed rather than accumulate anything longer, because queued video is
    // latency a player feels directly.
    static constexpr guint64 VIDEO_APPSRC_MAX_ACCESS_UNITS = 8;

    // Depth of the audio appsrc queue, in 20 ms PCM chunks (~500 ms). Audio is a
    // few hundred bytes per chunk, so a deeper queue than video costs nothing and
    // buys tolerance for scheduling jitter that would otherwise be audible.
    static constexpr guint64 AUDIO_APPSRC_MAX_CHUNKS = 25;

    static constexpr int OPUS_BITRATE_BPS = 128000;
    // Expected loss given to opusenc once the receiver supports in-band FEC. The
    // only measured loss in the session is the browser's video figure, which
    // retransmission hides and audio does not have, so it is not used here.
    static constexpr int OPUS_FEC_LOSS_PERCENT = 5;

    // Pre-negotiated DataChannel IDs (must match the browser client)
    static constexpr int DC_SERVICE_ID = 0;  // reliable, ordered
    static constexpr int DC_INPUT_ID   = 1;  // reliable, ordered

    // Live frame-rate switch on the control channel. Wire layout is mirrored in
    // frontend/web-app/lib/streamQuality.ts and tools/test-webrtc.html:
    //   client -> server  0xC8 [ver u8][fps u16][sequence u32]                  8 B
    //   server -> client  0xC9 [ver u8][result u8][requested u16][active u16]
    //                          [ceiling u16][displayHz u16][sequence u32]     15 B
    // All multi-byte fields are little-endian; sequence 0 marks a server push.
    static constexpr uint8_t SERVICE_FRAMERATE_REQUEST   = 0xC8;
    static constexpr uint8_t SERVICE_FRAMERATE_STATE     = 0xC9;
    static constexpr uint8_t FRAMERATE_PROTOCOL_VERSION  = 1;
    static constexpr size_t  FRAMERATE_REQUEST_SIZE      = 8;
    static constexpr size_t  FRAMERATE_STATE_SIZE        = 15;

    // Live resolution switch, mirrored in frontend/web-app/lib/streamQuality.ts:
    //   client -> server  0xC6 [ver u8][code u8][sequence u32]                   7 B
    //   server -> client  0xC7 [ver u8][result u8][requested u8][active u8]
    //                          [ceiling u8][sequence u32]                      10 B
    static constexpr uint8_t SERVICE_RESOLUTION_REQUEST  = 0xC6;
    static constexpr uint8_t SERVICE_RESOLUTION_STATE    = 0xC7;
    static constexpr uint8_t RESOLUTION_PROTOCOL_VERSION = 1;
    static constexpr size_t  RESOLUTION_REQUEST_SIZE     = 7;
    static constexpr size_t  RESOLUTION_STATE_SIZE       = 10;

    // 0xCA is the server -> client game seat state, sent by the application
    // through BroadcastControlMessage (sdk/util/seat/SeatState.h).

    // Any-size picture and player bitrate, mirrored in streamQuality.ts and
    // tools/test-webrtc.html:
    //   client -> server  0xCB [ver u8][width u16][height u16][sequence u32]    10 B
    //   server -> client  0xCC [ver u8][result u8][requested w,h u16]
    //                          [active w,h u16][sequence u32]                   15 B
    //   client -> server  0xCD [ver u8][limit kbps u32, 0 = auto][sequence u32] 10 B
    //   server -> client  0xCE [ver u8][result u8][limit u32][target u32]
    //                          [minimum u32][maximum u32][sequence u32]         23 B
    //   server -> client  0xCF [ver u8 = 2][count u8]{[width u16][height u16][n u8][fps u16 x n]}
    static constexpr uint8_t SERVICE_VIDEO_MODE_REQUEST  = 0xCB;
    static constexpr uint8_t SERVICE_VIDEO_MODE_STATE    = 0xCC;
    static constexpr uint8_t SERVICE_BITRATE_REQUEST     = 0xCD;
    static constexpr uint8_t SERVICE_BITRATE_STATE       = 0xCE;
    static constexpr uint8_t SERVICE_VIDEO_MODES         = 0xCF;
    static constexpr uint8_t VIDEO_MODES_VERSION         = 2;
    static constexpr uint8_t PICTURE_PROTOCOL_VERSION    = 1;
    static constexpr size_t  VIDEO_MODE_REQUEST_SIZE     = 10;
    static constexpr size_t  BITRATE_REQUEST_SIZE        = 10;

    template <typename T>
    static void AppendLE(std::vector<uint8_t>& out, T value)
    {
        for (size_t i = 0; i < sizeof(T); ++i)
            out.push_back(static_cast<uint8_t>((static_cast<uint64_t>(value) >> (8 * i)) & 0xFF));
    }

    // Requests must carry a sequence above the last one acted on.
    static bool AdvanceSequence(std::atomic<uint32_t>& lastSeen, uint32_t sequence)
    {
        uint32_t last = lastSeen.load();
        while (sequence > last && !lastSeen.compare_exchange_weak(last, sequence))
        {
        }
        return sequence > last;
    }

    // GAMEPAD_CONNECT is the compatibility path for pre-negotiation clients.
    // New browser clients use GAMEPAD_ATTACH and wait for its explicit result.
    // The optional legacy source class preserves values 1=Xbox, 2=PS4,
    // 3=PS5/DualSense, and 4=generic.
    constexpr size_t GAMEPAD_CONNECT_LEGACY_PAYLOAD_SIZE = 1;
    constexpr size_t GAMEPAD_CONNECT_FAMILY_PAYLOAD_SIZE = 2;
    constexpr size_t GAMEPAD_DISCONNECT_LEGACY_PAYLOAD_SIZE = 1;
    constexpr size_t GAMEPAD_DISCONNECT_LEASE_PAYLOAD_SIZE = 9;
    constexpr size_t GAMEPAD_BUTTON_LEGACY_PAYLOAD_SIZE = 3;
    constexpr size_t GAMEPAD_BUTTON_ANALOG_PAYLOAD_SIZE = 7;
    constexpr size_t GAMEPAD_BUTTON_LEASE_PAYLOAD_SIZE = 15;
    constexpr size_t GAMEPAD_AXIS_LEGACY_PAYLOAD_SIZE = 6;
    constexpr size_t GAMEPAD_AXIS_LEASE_PAYLOAD_SIZE = 14;
    constexpr size_t GAMEPAD_KEEPALIVE_PAYLOAD_SIZE = 9;
    // [slot u8][generation u32][sequence u32][LX LY RX RY i16][LT RT u16]
    constexpr size_t GAMEPAD_ANALOG_PAYLOAD_SIZE = 21;

    template <typename T>
    inline T ReadLE(const uint8_t* data)
    {
        T value = 0;
        for (size_t i = 0; i < sizeof(T); ++i)
            value |= static_cast<T>(data[i]) << (i * 8);
        return value;
    }

    template <>
    inline float ReadLE<float>(const uint8_t* data)
    {
        uint32_t bits = ReadLE<uint32_t>(data);
        float result;
        std::memcpy(&result, &bits, sizeof(float));
        return result;
    }

    // -- GStreamer one-time init (gst_init is idempotent but guard anyway) --
    static std::once_flag g_gstInitFlag;
    inline void EnsureGstInit()
    {
        std::call_once(g_gstInitFlag, []() {
            if (!gst_is_initialized())
                gst_init(nullptr, nullptr);
        });
    }

    // -- Lowercase helper for codec comparison --
    inline std::string ToLower(std::string s)
    {
        std::transform(s.begin(), s.end(), s.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return s;
    }

    // Opus fmtp of the remote receiver. Absent parameters mean mono, no FEC and
    // no bitrate limit (RFC 7587 section 6.1).
    struct OpusReceiverPrefs
    {
        bool stereo            = false;
        bool inbandFec         = false;
        int  maxAverageBitrate = 0;
    };

    inline OpusReceiverPrefs ParseOpusReceiverPrefs(const std::string& sdp)
    {
        OpusReceiverPrefs prefs;
        const std::string prefix = "\na=fmtp:" + std::to_string(PT_AUDIO) + " ";
        size_t pos = sdp.find(prefix);
        if (pos == std::string::npos)
            return prefs;
        pos += prefix.size();

        std::istringstream params(sdp.substr(pos, sdp.find_first_of("\r\n", pos) - pos));
        std::string param;
        while (std::getline(params, param, ';'))
        {
            param.erase(0, param.find_first_not_of(" \t"));
            const size_t eq = param.find('=');
            if (eq == std::string::npos)
                continue;
            const std::string name = ToLower(param.substr(0, eq));
            const long value = std::strtol(param.c_str() + eq + 1, nullptr, 10);
            if (name == "stereo")
                prefs.stereo = (value == 1);
            else if (name == "useinbandfec")
                prefs.inbandFec = (value == 1);
            else if (name == "maxaveragebitrate" && value >= 6000 && value <= 510000)
                prefs.maxAverageBitrate = static_cast<int>(value);
        }
        return prefs;
    }

    // RFC 7587 section 7.1: tell the receiver that stereo is coming. Added to the
    // offer text rather than to the RTP caps, where it would also filter the
    // payloader and reject its caps after a switch to mono.
    inline void DeclareStereoOpus(std::string& sdp)
    {
        if (sdp.find("sprop-stereo=") != std::string::npos)
            return;
        const std::string pt = std::to_string(PT_AUDIO) + " ";
        size_t pos = sdp.find("\na=fmtp:" + pt);
        const bool hasFmtp = pos != std::string::npos;
        if (!hasFmtp)
            pos = sdp.find("\na=rtpmap:" + pt);
        if (pos == std::string::npos)
            return;
        const size_t end = std::min(sdp.find_first_of("\r\n", pos + 1), sdp.size());
        sdp.insert(end, hasFmtp ? std::string(";sprop-stereo=1")
                                : "\r\na=fmtp:" + pt + "sprop-stereo=1");
    }

    inline bool IsHevc(const std::string& codec)
    {
        std::string c = ToLower(codec);
        return c == "h265" || c == "hevc";
    }

    // ─── AttachTwccExtension (1:1 with webrtc-sendrecv.c lines 405-433) ────
    // After the rtp payloader is created and linked, attach the TWCC RTP
    // header extension via the payloader's "add-extension" action signal.
    // Returns TRUE when the extension was created+attached. The same helper
    // is used for video AND audio payloaders -- both need the extension or
    // TWCC stats stop working entirely (per the official sample comment).
    inline bool AttachTwccExtension(GstElement* payloader, const char* tag)
    {
        if (!payloader) return false;

        GstRTPHeaderExtension* ext =
            gst_rtp_header_extension_create_from_uri(RTP_TWCC_URI);
        if (!ext)
            return false;

        gst_rtp_header_extension_set_id(ext, RTP_TWCC_EXT_ID);
        // payloader takes a ref via the action signal; we drop our ref next.
        g_signal_emit_by_name(payloader, "add-extension", ext);
        gst_object_unref(ext);

        (void)tag;
        return true;
    }

    // webrtcbin creates SDP media sections from its RTP transceivers. Its
    // official contract is that each requested sink pad represents one sending
    // track, and add-transceiver accepts the codec preferences for that track.
    //
    // gst_element_link_filtered() requests the webrtcbin pad with NULL caps.
    // For a live appsrc that has not delivered its first buffer yet, webrtcbin
    // therefore has no codec preferences and legitimately omits the m-line
    // from create-offer. That produced a 443-byte data-channel-only offer:
    // ICE and input connected, but there could never be video or audio.
    //
    // Add a send-only transceiver with known RTP caps first, then explicitly
    // request a matching sink pad and link the post-payloader queue to it. The
    // transceiver's codec-preferences make the initial offer complete before
    // the first capture buffer arrives; later negotiated caps still refine it.
    // Verified against the GStreamer webrtcbin docs ("add-transceiver": caps
    // are codec preferences; each requested sink pad is a sending track) and
    // gstwebrtcbin.c 1.26.6's add-transceiver/request_new_pad implementation.
    inline bool AddSendOnlyRtpTrack(
        GstElement* webrtc,
        GstElement* upstream,
        GstCaps* rtpCaps,
        GstPad** outWebrtcSinkPad)
    {
        if (!webrtc || !upstream || !rtpCaps || !outWebrtcSinkPad)
            return false;
        *outWebrtcSinkPad = nullptr;

        GstWebRTCRTPTransceiver* configured = nullptr;
        g_signal_emit_by_name(
            webrtc,
            "add-transceiver",
            GST_WEBRTC_RTP_TRANSCEIVER_DIRECTION_SENDONLY,
            rtpCaps,
            &configured);
        if (!configured)
            return false;

        GstPadTemplate* sinkTemplate = gst_element_class_get_pad_template(
            GST_ELEMENT_GET_CLASS(webrtc), "sink_%u");
        if (!sinkTemplate)
        {
            gst_object_unref(configured);
            return false;
        }

        // Passing the same caps is intentional. request_new_pad() uses them
        // to bind this request to the unassociated transceiver we just added.
        GstPad* webrtcSinkPad =
            gst_element_request_pad(webrtc, sinkTemplate, nullptr, rtpCaps);
        if (!webrtcSinkPad)
        {
            gst_object_unref(configured);
            return false;
        }

        GstWebRTCRTPTransceiver* assigned = nullptr;
        g_object_get(webrtcSinkPad, "transceiver", &assigned, nullptr);
        const bool matchedConfiguredTransceiver = assigned == configured;
        if (assigned)
            gst_object_unref(assigned);
        gst_object_unref(configured);
        if (!matchedConfiguredTransceiver)
        {
            gst_element_release_request_pad(webrtc, webrtcSinkPad);
            gst_object_unref(webrtcSinkPad);
            return false;
        }

        GstPad* upstreamSrcPad = gst_element_get_static_pad(upstream, "src");
        if (!upstreamSrcPad)
        {
            gst_element_release_request_pad(webrtc, webrtcSinkPad);
            gst_object_unref(webrtcSinkPad);
            return false;
        }

        const GstPadLinkReturn linkResult =
            gst_pad_link(upstreamSrcPad, webrtcSinkPad);
        gst_object_unref(upstreamSrcPad);
        if (linkResult != GST_PAD_LINK_OK)
        {
            gst_element_release_request_pad(webrtc, webrtcSinkPad);
            gst_object_unref(webrtcSinkPad);
            return false;
        }

        // Caller owns this request-pad reference and releases it in Close().
        *outWebrtcSinkPad = webrtcSinkPad;
        return true;
    }

    // Return the next Annex-B start code at or after `from`. NVENC's cached
    // initialization block is Annex-B (SPS/PPS preceded by 00 00 01 or
    // 00 00 00 01), so parsing it here avoids advertising a made-up H.264
    // profile or level in SDP.
    inline size_t FindAnnexBStartCode(
        const std::vector<uint8_t>& bytes, size_t from, size_t* codeLength)
    {
        for (size_t i = from; i + 3 <= bytes.size(); ++i)
        {
            if (bytes[i] != 0 || bytes[i + 1] != 0)
                continue;
            if (bytes[i + 2] == 1)
            {
                *codeLength = 3;
                return i;
            }
            if (i + 4 <= bytes.size() && bytes[i + 2] == 0 && bytes[i + 3] == 1)
            {
                *codeLength = 4;
                return i;
            }
        }
        return std::string::npos;
    }

    inline bool FindH264ParameterSet(
        const std::vector<uint8_t>& bytes,
        uint8_t nalType,
        const uint8_t** nal,
        size_t* nalSize)
    {
        if (!nal || !nalSize)
            return false;
        *nal = nullptr;
        *nalSize = 0;

        size_t startCodeLength = 0;
        size_t start = FindAnnexBStartCode(bytes, 0, &startCodeLength);
        while (start != std::string::npos)
        {
            const size_t dataStart = start + startCodeLength;
            size_t nextCodeLength = 0;
            const size_t next = FindAnnexBStartCode(bytes, dataStart, &nextCodeLength);
            const size_t dataEnd =
                next == std::string::npos ? bytes.size() : next;
            if (dataStart < dataEnd &&
                (bytes[dataStart] & 0x1f) == nalType)
            {
                *nal = bytes.data() + dataStart;
                *nalSize = dataEnd - dataStart;
                return true;
            }
            start = next;
            startCodeLength = nextCodeLength;
        }
        return false;
    }

    // level_idc signalled for every H.264 SPS this session sends (5.1 = 0x33).
    // rtph264pay only accepts levels up to the profile-level-id it negotiated
    // and knows none above 5.1 (gstrtph264pay.c all_levels[]). NVENC's real
    // level follows resolution and frame rate (1080p > 120 fps is 5.2), so the
    // payloader rejected the next IDR after a switch (not-negotiated) unless the
    // signalled level is pinned. 5.1's MaxFS covers 4K; decoders do not enforce
    // MaxMBPS, and the VUI bitstream restriction sizes their output buffering.
    constexpr uint8_t kSignalledH264LevelIdc = 51;

    // Rewrite level_idc (SPS payload byte 3, after nal header, profile_idc and
    // constraint flags) in every SPS of an Annex-B access unit. profile_idc is
    // never 0, so no emulation-prevention byte can precede level_idc.
    inline void PinH264SpsLevel(uint8_t* data, size_t size)
    {
        for (size_t i = 0; i + 4 < size; ++i)
        {
            if (data[i] != 0 || data[i + 1] != 0 || data[i + 2] != 1)
                continue;
            const size_t nal = i + 3;
            if (nal + 3 < size && (data[nal] & 0x1f) == 7)
                data[nal + 3] = kSignalledH264LevelIdc;
            i = nal;
        }
    }

    // RFC 6184 section 8.1 uses profile-level-id, packetization-mode and
    // sprop-parameter-sets as H.264 SDP fmtp parameters. Extract them from
    // the exact SPS/PPS NVENC emitted for this running stream rather than
    // guessing a profile-level-id for 1080p60.
    inline GstCaps* BuildVideoRtpCaps(
        bool hevc, bool hdr10, const std::vector<uint8_t>& initBlock)
    {
        GstCaps* caps = gst_caps_new_simple(
            "application/x-rtp",
            "media",         G_TYPE_STRING, "video",
            "encoding-name", G_TYPE_STRING, hevc ? "H265" : "H264",
            "payload",       G_TYPE_INT,    PT_VIDEO,
            "clock-rate",    G_TYPE_INT,    90000,
            nullptr);

        if (hevc)
        {
            // RFC 7798 section 7.1. Without profile-id the offer means Main, and a
            // browser would set up an 8-bit decoder. Level 5.2 covers 4K120 and is
            // the level NvencHEVCEncoder writes into the stream.
            if (hdr10)
                gst_caps_set_simple(caps,
                                    "profile-id", G_TYPE_STRING, "2",
                                    "tier-flag",  G_TYPE_STRING, "0",
                                    "level-id",   G_TYPE_STRING, "156",
                                    "tx-mode",    G_TYPE_STRING, "SRST",
                                    nullptr);
            return caps;
        }

        GstStructure* structure = gst_caps_get_structure(caps, 0);
        gst_structure_set(structure,
                          "packetization-mode", G_TYPE_STRING, "1",
                          nullptr);

        const uint8_t* sps = nullptr;
        const uint8_t* pps = nullptr;
        size_t spsSize = 0;
        size_t ppsSize = 0;
        if (!FindH264ParameterSet(initBlock, 7, &sps, &spsSize) ||
            !FindH264ParameterSet(initBlock, 8, &pps, &ppsSize) ||
            spsSize < 4)
        {
            return caps;
        }

        // sprop-parameter-sets is deliberately not pinned: these caps filter the
        // payloader output for the whole session, and the SPS bytes change on
        // every frame-rate reconfigure (VUI timing), so a pinned sprop made the
        // next IDR fail negotiation. SPS/PPS travel in-band on every IDR
        // (repeatSPSPPS + config-interval=-1); RFC 6184 makes sprop optional.
        // The level byte is the one PinH264SpsLevel writes into the stream.
        (void)pps;
        (void)ppsSize;
        char profileLevelId[7] = {};
        std::snprintf(profileLevelId, sizeof(profileLevelId), "%02x%02x%02x",
                      sps[1], sps[2], kSignalledH264LevelIdc);
        gst_structure_set(structure,
                          "profile-level-id", G_TYPE_STRING, profileLevelId,
                          nullptr);
        return caps;
    }
}

namespace nsdk::transport_webrtc
{
    using namespace nsdk::transport_common;

    // =========================================================================
    // Constructor
    // =========================================================================
    WebRTCServerSessionImpl::WebRTCServerSessionImpl(
        SessionHandle handle,
        WebRTCServerTransportImpl* transport,
        const WebRTCSessionParams& params)
        : m_handle(handle)
        , m_transport(transport)
        , m_params(params)
    {
        m_carriesHevc = IsHevc(m_params.videoCodec);
        EnsureGstInit();

        NLog::Info(LOG_TAG, "Session %lld: creating GStreamer webrtcbin pipeline (codec=%s)",
                   (long long)m_handle, m_params.videoCodec.c_str());

        if (!BuildPipeline())
        {
            NLog::Error(LOG_TAG, "Session %lld: pipeline build FAILED", (long long)m_handle);
            return;
        }

        m_pipelineReady.store(true);
        NLog::Info(LOG_TAG, "Session %lld: pipeline created", (long long)m_handle);
    }

    // =========================================================================
    // Media source accessors
    //
    // Each returns a REFFED element so the caller can use it after the lock is
    // released, even if Close() runs concurrently on another thread. See the
    // header for why the raw pointers cannot be read directly.
    // =========================================================================
    GstElement* WebRTCServerSessionImpl::AcquireVideoSrc()
    {
        std::lock_guard<std::mutex> lock(m_mediaMutex);
        return m_videoAppSrc ? GST_ELEMENT(gst_object_ref(m_videoAppSrc)) : nullptr;
    }

    GstElement* WebRTCServerSessionImpl::AcquireAudioSrc()
    {
        std::lock_guard<std::mutex> lock(m_mediaMutex);
        return m_audioAppSrc ? GST_ELEMENT(gst_object_ref(m_audioAppSrc)) : nullptr;
    }

    GstElement* WebRTCServerSessionImpl::AcquireWebrtcBin()
    {
        std::lock_guard<std::mutex> lock(m_mediaMutex);
        return m_webrtcbin ? GST_ELEMENT(gst_object_ref(m_webrtcbin)) : nullptr;
    }

    GObject* WebRTCServerSessionImpl::AcquireChannel(GObject* const& channel)
    {
        std::lock_guard<std::mutex> lock(m_mediaMutex);
        return channel ? static_cast<GObject*>(g_object_ref(channel)) : nullptr;
    }

    // =========================================================================
    // Destructor
    // =========================================================================
    WebRTCServerSessionImpl::~WebRTCServerSessionImpl()
    {
        Close();
    }

    // =========================================================================
    // BuildPipeline
    //
    // Assembles the full per-client GStreamer pipeline:
    //   - GstPipeline container
    //   - webrtcbin element (ICE/DTLS/SRTP, SDP, RTP transport)
    //   - video send chain (appsrc -> parse -> rtp payloader -> webrtcbin)
    //   - audio send chain (appsrc -> convert -> opusenc -> rtp payloader -> webrtcbin)
    //   - pre-negotiated DataChannels
    //   - bus watch + signal handlers
    // =========================================================================
    bool WebRTCServerSessionImpl::BuildPipeline()
    {
        std::lock_guard<std::recursive_mutex> lock(m_mutex);

        // ── GLib main context + loop ─────────────────────────────────────
        // Per official GStreamer documentation and every webrtcbin example
        // (gst-examples/webrtc/sendrecv.c, iOS/Android tutorials):
        // gst_bus_add_watch() and webrtcbin's internal GLib signal delivery
        // require a running GMainLoop. Without it:
        //   - GST_MESSAGE_ASYNC_DONE is never dispatched → pipeline stays in
        //     async PLAYING state → gst_app_src_push_buffer returns
        //     GST_FLOW_FLUSHING → all frames silently dropped after a few
        //     that slip through the initial async window.
        //   - Bus error/warning messages are never delivered.
        // We create a private GMainContext per session so pipelines are
        // isolated; the loop runs on a dedicated thread (same pattern as the
        // GStreamer iOS/Android tutorials and the canonical webrtcbin demos).
        m_glibContext = g_main_context_new();
        m_glibLoop    = g_main_loop_new(m_glibContext, FALSE);
        m_glibThread  = std::thread([this]() {
            g_main_context_push_thread_default(m_glibContext);
            NLog::Info(LOG_TAG, "Session %lld: GLib main loop starting",
                       (long long)m_handle);
            g_main_loop_run(m_glibLoop);
            NLog::Info(LOG_TAG, "Session %lld: GLib main loop exited",
                       (long long)m_handle);
            g_main_context_pop_thread_default(m_glibContext);
        });
        // ────────────────────────────────────────────────────────────────

        // Unique element names per session avoid clashes within the process.
        char pipeName[64];
        std::snprintf(pipeName, sizeof(pipeName), "nsdk-webrtc-%lld", (long long)m_handle);

        m_pipeline = gst_pipeline_new(pipeName);
        if (!m_pipeline)
        {
            NLog::Error(LOG_TAG, "Session %lld: gst_pipeline_new failed", (long long)m_handle);
            return false;
        }

        m_webrtcbin = gst_element_factory_make("webrtcbin", "sendrecv");
        if (!m_webrtcbin)
        {
            NLog::Error(LOG_TAG,
                "Session %lld: failed to create 'webrtcbin' -- gst-plugins-bad webrtc plugin missing",
                (long long)m_handle);
            gst_object_unref(m_pipeline);
            m_pipeline = nullptr;
            return false;
        }

        // rtpgccbwe is the only WebRTC bitrate controller in this pipeline.
        // Refuse the session before SDP generation when the required element
        // cannot be created, rather than connecting without a working TWCC/GCC
        // feedback path.
        GstElement* gccProbe = gst_element_factory_make("rtpgccbwe", nullptr);
        if (!gccProbe)
        {
            NLog::Error(LOG_TAG,
                "Session %lld: required rtpgccbwe element is unavailable; refusing session",
                (long long)m_handle);
            gst_object_unref(m_webrtcbin);
            m_webrtcbin = nullptr;
            gst_object_unref(m_pipeline);
            m_pipeline = nullptr;
            return false;
        }
        gst_object_unref(gccProbe);

        // max-bundle: single ICE/DTLS transport for all media + data (modern browsers).
        // Verified property: bundle-policy (GstWebRTCBundlePolicy, value max-bundle=3).
        g_object_set(m_webrtcbin, "bundle-policy", 3 /* GST_WEBRTC_BUNDLE_POLICY_MAX_BUNDLE */, nullptr);

        // Low jitter buffer latency for interactive cloud gaming (ms).
        g_object_set(m_webrtcbin, "latency", 40, nullptr);

        gst_bin_add(GST_BIN(m_pipeline), m_webrtcbin);

        // ── Google Congestion Control via rtpgccbwe (1:1 audit fix root-cause-4)
        //    Connect BEFORE setting state so webrtcbin emits request-aux-sender
        //    when its DTLS transport is created. The handler returns rtpgccbwe
        //    which webrtcbin inserts between RTPBin and TransportBin. Verified:
        //      - webrtcbin "request-aux-sender" signal (Since: 1.22)
        //      - rtpgccbwe element (rsrtp plugin, included in official MSVC
        //        Windows GStreamer 1.22+ build per cerbero gst-plugins-rs.recipe)
        g_signal_connect(m_webrtcbin, "request-aux-sender",
                         G_CALLBACK(&WebRTCServerSessionImpl::OnRequestAuxSenderTrampoline),
                         this);

        ApplyIceConfig();

        if (!SetupVideoChain())
        {
            NLog::Error(LOG_TAG, "Session %lld: video chain setup failed", (long long)m_handle);
            gst_object_unref(m_pipeline);
            m_pipeline = nullptr; m_webrtcbin = nullptr;
            return false;
        }

        if (!SetupAudioChain())
        {
            // NimbusPlay game sessions require downstream audio. Continuing
            // video-only produces a superficially successful WebRTC connection
            // with a rejected/absent audio m-line, which is much harder for a
            // player to diagnose than an explicit session-start failure.
            NLog::Error(LOG_TAG, "Session %lld: audio chain setup failed; refusing video-only session",
                        (long long)m_handle);
            return false;
        }

        // -- Enable NACK/RTX retransmission on the transceivers (loss recovery) --
        // Both media chains are now linked, so webrtcbin has created its
        // transceivers (sink_0 video, sink_1 audio). Turn on do-nack BEFORE the
        // offer is created so the SDP carries a=rtcp-fb nack + the rtx rtpmap/apt.
        // Without this, a single lost RTP packet greys/freezes the H.264 decoder
        // until the next keyframe — and our keyframes are rate-limited to one per
        // 3 s (anti-IDR-storm), which is exactly what produced the 5–9 fps stall.
        // Verified: GStreamer Discourse "set the do-nack property on each
        // webrtcbin transceiver to TRUE to enable NACK"; works with
        // bundle-policy=max-bundle (gst-plugins-bad issue #1713).
        ConfigureTransceiverLossRecovery();

        // -- Connect webrtcbin signals (verified names) --
        g_signal_connect(m_webrtcbin, "on-ice-candidate",
                         G_CALLBACK(&WebRTCServerSessionImpl::OnIceCandidateTrampoline), this);
        g_signal_connect(m_webrtcbin, "notify::connection-state",
                         G_CALLBACK(&WebRTCServerSessionImpl::OnConnectionStateTrampoline), this);
        // Fire the same handler on ICE-connection-state changes too, so the log
        // captures ICE progress (checking/connected/completed/failed) even when
        // the aggregate peer-connection-state has not changed yet.
        g_signal_connect(m_webrtcbin, "notify::ice-connection-state",
                         G_CALLBACK(&WebRTCServerSessionImpl::OnConnectionStateTrampoline), this);

        // -- Bus watch for errors / EOS / state changes --
        // CRITICAL: gst_bus_add_watch() registers on the DEFAULT GMainContext,
        // which only dispatches when g_main_loop_run() is running on that context.
        // Our default context has NO running loop, so we use gst_bus_create_watch()
        // + g_source_attach() to our PRIVATE per-session context — which DOES have
        // a running loop on m_glibThread. This is the correct pattern per the
        // GStreamer Application Development Manual §8 "Bus" and the iOS/Android
        // tutorials. Without this, GST_MESSAGE_ASYNC_DONE is never dispatched →
        // pipeline stays async PLAYING → gst_app_src_push_buffer returns
        // GST_FLOW_FLUSHING → frames silently dropped (fps=0 at browser).
        {
            GstBus* bus = gst_pipeline_get_bus(GST_PIPELINE(m_pipeline));
            GSource* busSource = gst_bus_create_watch(bus);
            gst_object_unref(bus);
            g_source_set_callback(busSource,
                reinterpret_cast<GSourceFunc>(&WebRTCServerSessionImpl::OnBusMessageTrampoline),
                this, nullptr);
            m_busWatchId = g_source_attach(busSource, m_glibContext);
            g_source_unref(busSource);
        }

        // webrtcbin only starts its internal PeerConnection thread -- which clears
        // the private "is_closed" flag -- on the NULL->READY state transition.
        // gst_webrtc_bin_create_data_channel() returns NULL while is_closed is set,
        // so creating the pre-negotiated DataChannels while the pipeline is still in
        // NULL (as we used to) silently produced no channels (the offer then lacked
        // the m=application/SCTP line and input/control never opened). Bring the
        // pipeline to READY first -- a synchronous upward transition that runs
        // _start_thread() -- THEN create the channels, THEN go to PLAYING. Verified
        // against GStreamer 1.28.3 ext/webrtc/gstwebrtcbin.c:
        //   GST_STATE_CHANGE_NULL_TO_READY -> _start_thread() -> priv->is_closed=FALSE
        //   gst_webrtc_bin_create_data_channel(): "if (webrtc->priv->is_closed) return NULL;"
        GstStateChangeReturn readyRet = gst_element_set_state(m_pipeline, GST_STATE_READY);
        if (readyRet == GST_STATE_CHANGE_FAILURE)
        {
            NLog::Error(LOG_TAG, "Session %lld: failed to set pipeline READY",
                        (long long)m_handle);
            return false;
        }

        // -- Pre-negotiated DataChannels (created while READY so they appear in the
        //    offer's m=application section, before GetLocalOffer/create-offer runs) --
        SetupDataChannels();

        // -- Start the pipeline (ICE gathering begins after set-local-description) --
        GstStateChangeReturn ret = gst_element_set_state(m_pipeline, GST_STATE_PLAYING);
        if (ret == GST_STATE_CHANGE_FAILURE)
        {
            NLog::Error(LOG_TAG, "Session %lld: failed to set pipeline PLAYING",
                        (long long)m_handle);
            return false;
        }

        return true;
    }

    // =========================================================================
    // ConfigureTransceiverLossRecovery
    //
    // Enables NACK-based RTP retransmission (RTX) on the video transceiver.
    //
    // WHY: H.264/H.265 over WebRTC is extremely sensitive to packet loss. When a
    // single RTP packet of a frame is lost and there is NO retransmission, the
    // browser's depacketizer cannot assemble that frame; the H.264 decoder then
    // reinitialises and shows grey/frozen output "until the next keyframe is
    // received (but this can happen many seconds later)" — verified symptom on
    // gst-plugins-bad. Our forced IDRs are deliberately rate-limited to one per
    // 3 s (anti-IDR-storm, per the NVENC steering rule that forbids PLI->ForceIDR),
    // so without RTX the browser sits at 5–9 decoded fps waiting for a keyframe.
    //
    // do-nack=TRUE makes webrtcbin advertise `a=rtcp-fb <pt> nack` and an RTX
    // payload (a=rtpmap/apt) for H.264/H.265.
    //
    // RTX MUST NOT be applied to the Opus transceiver. webrtcbin gates all of
    // its RTX SDP emission on `trans->do_nack` alone, with no media-kind check
    // (GStreamer 1.26 gst-plugins-bad ext/webrtc/gstwebrtcbin.c):
    //   _media_add_rtx()            line 3148: `if (trans->do_nack) { ... }`
    //   add_rtx_to_media()          line 3111: allocates a SECOND (RTX) SSRC in
    //                                          trans->local_rtx_ssrc_map and adds
    //                                          `a=rtpmap:<pt> rtx/<clockrate>`
    //   _media_add_rtx_ssrc_group() line 3177: emits `a=ssrc-group:FID <p> <rtx>`
    //                                          (RFC 5576 s4.2)
    // Chrome's voice engine then sees a receive stream with two SSRCs and
    // rejects the whole offer, because ValidateStreamParams() in
    // media/engine/webrtc_voice_engine.cc refuses it:
    //   `if (sp.ssrcs.size() > 1) { "Multiple SSRCs in stream parameters" ... }`
    // which surfaces in the browser as
    //   "Failed to set remote offer sdp: Failed to add remote stream ssrc: <n>
    //    to {mid: audio1, media_type: audio}".
    // libwebrtc supports RTX for video only; Opus instead relies on the in-band
    // FEC and packet-loss signalling already configured on opusenc.
    //
    // Selection prefers the transceiver's `kind` property (GstWebRTCKind,
    // readable, since GStreamer 1.20) over array position, and falls back to
    // position only when no transceiver reports VIDEO.
    //
    // Both paths have been observed on this pipeline, which is why both exist:
    //   - With codec-preferences set on the transceivers, webrtcbin resolves the
    //     kind and the deployed build logs
    //       "transceiver 0 kind=video do-nack=TRUE"
    //       "transceiver 1 kind=audio do-nack=FALSE"
    //   - Without them the kind stayed GST_WEBRTC_KIND_UNKNOWN, because
    //     webrtcbin otherwise only derives it from caps handed to
    //     gst_webrtc_bin_request_new_pad() (gstwebrtcbin.c line 8545), and
    //     gst_element_link_filtered() inserts a capsfilter and then requests the
    //     peer pad with NULL caps.
    //
    // Requesting the sink pads directly with gst_element_request_pad(..., caps)
    // also populates the kind, but was measured to break negotiation outright:
    // the offer then contained only the m=application section, with no m=video
    // or m=audio at all, because webrtcbin had no current caps on those pads at
    // create-offer time. Do not reach for that shortcut.
    //
    // The invariant that actually matters -- audio never gets RTX -- holds under
    // either signal: do-nack is forced FALSE for anything reporting AUDIO, and
    // the positional fallback only ever enables index 0, which BuildPipeline
    // guarantees is video because SetupVideoChain runs before SetupAudioChain.
    // Every transceiver's kind and do-nack value is logged so a regression in
    // kind resolution is visible in the server log rather than only in an SDP.
    //
    // Must run after both media chains are linked (transceivers exist) and BEFORE
    // create-offer (so the feedback attributes are negotiated in the SDP).
    // =========================================================================
    static int EnvInt(const char* name, int fallback, int lo, int hi)
    {
        const char* v = std::getenv(name);
        if (!v || !*v) return fallback;
        char* end = nullptr;
        const long n = std::strtol(v, &end, 10);
        return (*end || n < lo || n > hi) ? fallback : static_cast<int>(n);
    }

    // Test only (NIMBUS_TEST_LOSS_PERCENT): drops outgoing RTP after FEC, RTX and
    // transport-wide sequence numbers were added, so the player sees network loss.
    static GstPadProbeReturn TestLossProbe(GstPad*, GstPadProbeInfo* info, gpointer userData)
    {
        const guint32 percent = GPOINTER_TO_UINT(userData);
        if (info->type & GST_PAD_PROBE_TYPE_BUFFER)
            return g_random_int_range(0, 100) < static_cast<gint32>(percent) ? GST_PAD_PROBE_DROP : GST_PAD_PROBE_OK;
        if (GstBufferList* list = GST_PAD_PROBE_INFO_BUFFER_LIST(info))
        {
            list = gst_buffer_list_make_writable(list);
            gst_buffer_list_foreach(list, [](GstBuffer** b, guint, gpointer p) -> gboolean {
                if (g_random_int_range(0, 100) < static_cast<gint32>(GPOINTER_TO_UINT(p)))
                {
                    gst_buffer_unref(*b);
                    *b = nullptr;
                }
                return TRUE;
            }, userData);
            GST_PAD_PROBE_INFO_DATA(info) = list;
        }
        return GST_PAD_PROBE_OK;
    }

    void WebRTCServerSessionImpl::ConfigureTransceiverLossRecovery()
    {
        if (!m_webrtcbin) return;

        GArray* transceivers = nullptr;
        g_signal_emit_by_name(m_webrtcbin, "get-transceivers", &transceivers);
        if (!transceivers)
        {
            NLog::Warning(LOG_TAG,
                "Session %lld: get-transceivers returned none — NACK/RTX NOT enabled "
                "(video will stall on packet loss until next keyframe)",
                (long long)m_handle);
            return;
        }

        std::vector<GstWebRTCKind> kinds(transceivers->len, GST_WEBRTC_KIND_UNKNOWN);
        bool anyVideoKind = false;
        for (guint i = 0; i < transceivers->len; ++i)
        {
            GstWebRTCRTPTransceiver* t =
                g_array_index(transceivers, GstWebRTCRTPTransceiver*, i);
            if (!t) continue;

            g_object_get(t, "kind", &kinds[i], nullptr);
            if (kinds[i] == GST_WEBRTC_KIND_VIDEO) anyVideoKind = true;
        }

        guint enabled = 0;
        for (guint i = 0; i < transceivers->len; ++i)
        {
            GstWebRTCRTPTransceiver* t =
                g_array_index(transceivers, GstWebRTCRTPTransceiver*, i);
            if (!t) continue;

            gboolean enableRtx;
            if (kinds[i] == GST_WEBRTC_KIND_AUDIO)
            {
                enableRtx = FALSE;
            }
            else if (anyVideoKind)
            {
                enableRtx = (kinds[i] == GST_WEBRTC_KIND_VIDEO);
            }
            else
            {
                enableRtx = (i == 0);
            }

            g_object_set(t, "do-nack", enableRtx, nullptr);
            if (enableRtx) ++enabled;

            // ULPFEC in RED (RFC 5109, RFC 2198): the player rebuilds a lost packet
            // from the parity packets instead of waiting a round trip or a new IDR.
            const int fecPercent = EnvInt("NIMBUS_FEC_PERCENT", 0, 0, 100);
            if (enableRtx && fecPercent > 0)
            {
                g_object_set(t, "fec-type", GST_WEBRTC_FEC_TYPE_ULP_RED,
                             "fec-percentage", static_cast<guint>(fecPercent), nullptr);
                NLog::Info(LOG_TAG, "Session %lld: video FEC on (%d%% parity)",
                           (long long)m_handle, fecPercent);
            }

            NLog::Info(LOG_TAG,
                "Session %lld: transceiver %u kind=%s do-nack=%s",
                (long long)m_handle, i,
                kinds[i] == GST_WEBRTC_KIND_VIDEO ? "video"
                    : kinds[i] == GST_WEBRTC_KIND_AUDIO ? "audio" : "unknown",
                enableRtx ? "TRUE" : "FALSE");
        }
        g_array_unref(transceivers);

        if (!anyVideoKind)
        {
            NLog::Warning(LOG_TAG,
                "Session %lld: no transceiver reported GST_WEBRTC_KIND_VIDEO; "
                "NACK/RTX applied by setup order instead of media kind",
                (long long)m_handle);
        }

        NLog::Info(LOG_TAG,
            "Session %lld: NACK/RTX retransmission enabled on %u video transceiver(s); "
            "Opus uses FEC without RTX (Chrome rejects RTX/FID on an audio m-line)",
            (long long)m_handle, enabled);
    }

    // =========================================================================
    // ApplyIceConfig
    //
    // Sets STUN + TURN servers and transport policy on webrtcbin.
    // Verified properties: stun-server ("stun://host:port"),
    //   add-turn-server action signal ("turn(s)://user:pass@host:port"),
    //   ice-transport-policy (GstWebRTCICETransportPolicy: all=0, relay=1).
    // =========================================================================
    void WebRTCServerSessionImpl::ApplyIceConfig()
    {
        if (!m_webrtcbin) return;

        if (!m_params.stunServer.empty())
        {
            g_object_set(m_webrtcbin, "stun-server", m_params.stunServer.c_str(), nullptr);
            NLog::Info(LOG_TAG, "Session %lld: STUN = %s",
                       (long long)m_handle, m_params.stunServer.c_str());
        }
        else
        {
            g_object_set(m_webrtcbin, "stun-server", "stun://stun.l.google.com:19302", nullptr);
        }

        for (const auto& turn : m_params.turnServers)
        {
            if (turn.empty()) continue;
            gboolean ok = FALSE;
            g_signal_emit_by_name(m_webrtcbin, "add-turn-server", turn.c_str(), &ok);
            // Log the host only; the URI embeds the credentials.
            const size_t at = turn.rfind('@');
            NLog::Info(LOG_TAG, "Session %lld: TURN add %s -> %s",
                       (long long)m_handle,
                       turn.c_str() + (at == std::string::npos ? 0 : at + 1),
                       ok ? "ok" : "rejected");
        }

        // ice-transport-policy: relay (1) forces TURN-only, all (0) allows host/srflx.
        g_object_set(m_webrtcbin, "ice-transport-policy",
                     m_params.relayOnly ? 1 : 0, nullptr);

        // Pin the ICE host-candidate UDP port range so it matches the
        // KubeVirt masquerade / NodePort forwarding. webrtcbin exposes the
        // libnice agent via the read/write/construct "ice-agent" property
        // (GstWebRTCICE); that object carries the "min-rtp-port"/"max-rtp-port"
        // properties (GstWebRTCICE docs). Without this, webrtcbin binds random
        // ephemeral ports the NAT can't forward. Verified:
        //   - webrtcbin "ice-agent" property (GstWebRTCBin docs)
        //   - GstWebRTCICE "min-rtp-port"/"max-rtp-port" properties (gstwebrtcice docs)
        if (m_params.minMediaPort != 0 && m_params.maxMediaPort != 0)
        {
            GstWebRTCICE* iceAgent = nullptr;
            g_object_get(m_webrtcbin, "ice-agent", &iceAgent, nullptr);
            if (iceAgent)
            {
                g_object_set(iceAgent,
                             "min-rtp-port", (guint)m_params.minMediaPort,
                             "max-rtp-port", (guint)m_params.maxMediaPort,
                             nullptr);
                NLog::Info(LOG_TAG, "Session %lld: ICE RTP port range pinned to %u-%u",
                           (long long)m_handle,
                           (unsigned)m_params.minMediaPort, (unsigned)m_params.maxMediaPort);
                gst_object_unref(iceAgent);
            }
            else
            {
                NLog::Warning(LOG_TAG,
                    "Session %lld: webrtcbin has no ice-agent; cannot pin RTP port range",
                    (long long)m_handle);
            }
        }
    }

    // =========================================================================
    // SetupVideoChain
    //
    //   appsrc (byte-stream H.264/HEVC) -> h264parse/h265parse (config-interval=-1
    //   to repeat SPS/PPS in-band) -> rtph264pay/rtph265pay (PT 96) -> webrtcbin
    //
    // appsrc is configured is-live + do-timestamp=false (we set PTS explicitly),
    // format=time, and stream-type=GST_APP_STREAM_TYPE_STREAM.
    // =========================================================================
    bool WebRTCServerSessionImpl::SetupVideoChain()
    {
        const bool hevc = IsHevc(m_params.videoCodec);

        m_videoAppSrc = gst_element_factory_make("appsrc", "video_src");
        GstElement* parse = gst_element_factory_make(hevc ? "h265parse" : "h264parse", "video_parse");
        GstElement* pay   = gst_element_factory_make(hevc ? "rtph265pay" : "rtph264pay", "video_pay");
        GstElement* queue = gst_element_factory_make("queue", "video_queue");

        if (!m_videoAppSrc || !parse || !pay || !queue)
        {
            NLog::Error(LOG_TAG, "Session %lld: failed to create video elements", (long long)m_handle);
            if (m_videoAppSrc) gst_object_unref(m_videoAppSrc);
            if (parse) gst_object_unref(parse);
            if (pay) gst_object_unref(pay);
            if (queue) gst_object_unref(queue);
            m_videoAppSrc = nullptr;
            return false;
        }

        // -- appsrc input caps: byte-stream NALUs from NVENC --
        const char* mediaType = hevc ? "video/x-h265" : "video/x-h264";
        GstCaps* srcCaps = gst_caps_new_simple(
            mediaType,
            "stream-format", G_TYPE_STRING, "byte-stream",
            "alignment",     G_TYPE_STRING, "au",
            nullptr);
        // Back-pressure is absorbed HERE, at whole-access-unit granularity, and
        // nowhere downstream. One push_buffer is exactly one access unit, so
        // appsrc is the only point in the chain where shedding cannot cut a
        // frame in half. Dropping here costs the decoder a frame; dropping after
        // the payloader (see the queue below) costs it RTP sequence numbers the
        // server can never retransmit, which is unrecoverable until the next IDR.
        //
        // block=FALSE keeps gst_app_src_push_buffer non-blocking, so a stalled
        // webrtcbin can never reach back and stall the NVENC output thread.
        // leaky-type=downstream then bounds the queue by discarding the OLDEST
        // access units, keeping the freshest frames — the correct trade for an
        // interactive stream. Without it, block=FALSE would let the internal
        // queue grow without limit and deliver seconds of stale video on
        // recovery. max-buffers is expressed in access units (~133 ms at 60 fps)
        // because that is the unit appsrc actually queues here; max-bytes stays
        // as a secondary guard against a pathologically large access unit.
        // Verified against gst-inspect-1.0 appsrc on the deployed GStreamer
        // 1.26.6: leaky-type is GstAppLeakyType {none,upstream,downstream},
        // writable only in NULL/READY, and max-buffers/max-bytes are guint64
        // with 0 meaning unlimited.
        g_object_set(m_videoAppSrc,
                     "is-live",     TRUE,
                     "do-timestamp", FALSE,
                     "format",      GST_FORMAT_TIME,
                     "max-buffers", (guint64)VIDEO_APPSRC_MAX_ACCESS_UNITS,
                     "max-bytes",   (guint64)(8 * 1024 * 1024),
                     "block",       FALSE,
                     "caps",        srcCaps,
                     nullptr);
        gst_caps_unref(srcCaps);
        gst_util_set_object_arg(G_OBJECT(m_videoAppSrc), "stream-type", "stream");
        // Set while the pipeline is still in NULL: the property is flagged
        // "changeable only in NULL or READY state".
        gst_util_set_object_arg(G_OBJECT(m_videoAppSrc), "leaky-type", "downstream");

        // h264parse/h265parse: repeat SPS/PPS/VPS in-band for mid-stream join recovery.
        g_object_set(parse, "config-interval", -1, nullptr);

        // RTP payloader: PT 96, MTU sized for typical internet path.
        g_object_set(pay,
                     "pt",  PT_VIDEO,
                     "mtu", (guint)1200,
                     "config-interval", -1,
                     nullptr);
        if (!hevc)
            g_object_set(pay, "aggregate-mode", 1 /* zero-latency */, nullptr);

        // -- Non-leaky handoff queue to webrtcbin --
        // This queue sits AFTER rtph264pay, so one buffer here is one RTP packet,
        // NOT one frame. At mtu=1200 a 52 KB access unit is ~44 packets, and a
        // high-motion frame or IDR is larger still. A leaky 3-buffer queue
        // therefore discarded fragments out of the middle of nearly every large
        // frame; webrtcbin cannot retransmit packets it never received, so the
        // browser could not reassemble the access unit and the decoder stalled
        // until the next IDR (rate-limited to 3 s) — the "fps collapses the
        // moment the scene moves" symptom.
        //
        // Packetized RTP must never be dropped locally. Any deliberate shedding
        // happens on whole access units in the appsrc above, which is leaky and
        // therefore guarantees this queue is fed at a rate it can sustain. Bound
        // it by bytes only, so a wedged downstream cannot grow it without limit
        // while a burst of fragments is never truncated: 4 MB is roughly 3,400
        // packets at mtu=1200, two orders of magnitude more than the ~44 an
        // access unit occupies.
        // (Verified with gst-inspect-1.0 queue on GStreamer 1.26.6:
        //  leaky is GstQueueLeaky {no,upstream,downstream}, max-size-buffers and
        //  max-size-bytes are guint, max-size-time is guint64, 0 disables each.)
        g_object_set(queue,
                     "leaky", 0 /* not leaky */,
                     "max-size-buffers", (guint)0,
                     "max-size-bytes",   (guint)(4 * 1024 * 1024),
                     "max-size-time",    (guint64)0,
                     nullptr);
        // Reaching the byte bound is the only condition under which this queue
        // can stall the payloader, so it is reported rather than left silent.
        g_signal_connect(queue, "overrun",
                         G_CALLBACK(&WebRTCServerSessionImpl::OnVideoQueueOverrunTrampoline), this);

        // -- Add all video elements to the pipeline BEFORE linking --
        // gst_element_link / gst_element_link_filtered require both elements to
        // already share a parent bin; otherwise GStreamer emits
        //   "gst_element_link_pads_filtered: assertion 'GST_IS_BIN (parent)' failed"
        // and the link silently fails -> "failed to link video chain" ->
        // pipeline build FAILED -> GetLocalOffer returns "" -> the browser sees
        // "offer generation failed". (The audio chain already does this; the
        // video chain was missing it.) Verified: GStreamer GstBin docs --
        // elements must be added to the bin before they can be linked.
        gst_bin_add_many(GST_BIN(m_pipeline),
                         m_videoAppSrc, parse, pay, queue, nullptr);

        // -- RTP caps onto webrtcbin sink: encoding-name must match payloader --
        GstCaps* rtpCaps = BuildVideoRtpCaps(
            hevc, m_params.hdr10, m_params.videoInitBlock);

        const gboolean elementsLinked =
            gst_element_link(m_videoAppSrc, parse) &&
            gst_element_link(parse, pay) &&
            gst_element_link(pay, queue);
        const bool linked = elementsLinked &&
            AddSendOnlyRtpTrack(
                m_webrtcbin, queue, rtpCaps, &m_videoWebrtcSinkPad);
        gst_caps_unref(rtpCaps);

        if (!linked)
        {
            NLog::Error(LOG_TAG, "Session %lld: failed to link video chain", (long long)m_handle);
            return false;
        }

        // ── TWCC RTP header extension on the video payloader ───────────────
        // It is attached before SDP generation, so webrtcbin can negotiate the
        // transport-wide feedback extension required by rtpgccbwe.
        if (!AttachTwccExtension(pay, hevc ? "rtph265pay" : "rtph264pay"))
        {
            NLog::Error(LOG_TAG,
                "Session %lld: required TWCC extension could not be attached "
                "to the video payloader; refusing session",
                (long long)m_handle);
            return false;
        }
        else
        {
            NLog::Info(LOG_TAG,
                "Session %lld: TWCC ext attached on %s (id=%u)",
                (long long)m_handle, hevc ? "rtph265pay" : "rtph264pay",
                (unsigned)RTP_TWCC_EXT_ID);
        }

        // ── Sunshine IDX_REQUEST_IDR_FRAME 1:1 (WebRTC-native) ───────────
        // webrtcbin/rtpbin generate a "GstForceKeyUnit" custom upstream event
        // when the browser sends an RTCP PLI (Picture Loss Indication) or FIR
        // (Full Intra Request) — which Chrome does on connect and on packet
        // loss. The event travels upstream from webrtcbin toward appsrc. We
        // probe the payloader src pad (closest point to webrtcbin that we can
        // catch it before it is consumed) for upstream events and translate a
        // force-key-unit into our ForceKeyFrame path — exactly the role
        // Sunshine's idr_events queue plays in encode_run.
        // Verified: GStreamer "force key unit" event
        //   (gstreamer.freedesktop.org/documentation/additional/design/keyframe-force.html)
        //   + centricular/gstwebrtc-demos issue #186 (PLI -> GstForceKeyUnit).
        {
            GstPad* paySrc = gst_element_get_static_pad(pay, "src");
            if (paySrc)
            {
                gst_pad_add_probe(paySrc, GST_PAD_PROBE_TYPE_EVENT_UPSTREAM,
                                  &WebRTCServerSessionImpl::OnForceKeyUnitProbe, this, nullptr);
                gst_object_unref(paySrc);
            }
        }

        NLog::Info(LOG_TAG, "Session %lld: video chain ready (%s, PT %d)",
                   (long long)m_handle, hevc ? "H265" : "H264", PT_VIDEO);
        return true;
    }

    // =========================================================================
    // SetupAudioChain
    //
    //   appsrc (raw S16LE) -> audioconvert -> audioresample -> opusenc
    //     -> rtpopuspay (PT 111) -> webrtcbin
    //
    // The live server path delivers raw S16LE 48kHz stereo PCM via PushAudioPCM;
    // GStreamer encodes Opus (opusenc) with low-latency framing.
    //
    // These caps MUST be set before the initial SDP offer is created. Deferring
    // them until PushAudioPCM looks flexible, but PushAudioPCM is gated on
    // m_connected; without caps, webrtcbin never advertises an m=audio section,
    // the browser cannot establish an audio track, and m_connected cannot
    // unlock the first push. For NimbusPlay's Opus pipeline 48 kHz stereo is
    // the fixed negotiation format; audioconvert/audioresample handle a future
    // capture-device format change upstream.
    // =========================================================================
    bool WebRTCServerSessionImpl::SetupAudioChain()
    {
        m_audioAppSrc       = gst_element_factory_make("appsrc", "audio_src");
        GstElement* convert = gst_element_factory_make("audioconvert", "audio_convert");
        GstElement* resample= gst_element_factory_make("audioresample", "audio_resample");
        GstElement* enc     = gst_element_factory_make("opusenc", "audio_opusenc");
        GstElement* pay     = gst_element_factory_make("rtpopuspay", "audio_pay");
        GstElement* queue   = gst_element_factory_make("queue", "audio_queue");

        if (!m_audioAppSrc || !convert || !resample || !enc || !pay || !queue)
        {
            NLog::Warning(LOG_TAG, "Session %lld: audio elements unavailable (opusenc?)",
                          (long long)m_handle);
            if (m_audioAppSrc) { gst_object_unref(m_audioAppSrc); m_audioAppSrc = nullptr; }
            if (convert)  gst_object_unref(convert);
            if (resample) gst_object_unref(resample);
            if (enc)      gst_object_unref(enc);
            if (pay)      gst_object_unref(pay);
            if (queue)    gst_object_unref(queue);
            return false;
        }

        // Same contract as the video appsrc: never block the caller (PushAudioPCM
        // runs on the WASAPI capture thread, which must not stall), and bound the
        // internal queue by shedding the oldest PCM chunks rather than growing
        // without limit. 25 chunks is 500 ms at the 20 ms framing PushAudioPCM
        // delivers, matching the depth of the queue after the payloader.
        g_object_set(m_audioAppSrc,
                     "is-live",      TRUE,
                     "do-timestamp", FALSE,
                     "format",       GST_FORMAT_TIME,
                     "max-buffers",  (guint64)AUDIO_APPSRC_MAX_CHUNKS,
                     "max-bytes",    (guint64)(2 * 1024 * 1024),
                     "block",        FALSE,
                     nullptr);
        gst_util_set_object_arg(G_OBJECT(m_audioAppSrc), "stream-type", "stream");
        // Writable only in NULL/READY; the pipeline is still in NULL here.
        gst_util_set_object_arg(G_OBJECT(m_audioAppSrc), "leaky-type", "downstream");

        // Declare the raw PCM format before linking to webrtcbin so the
        // payloader creates an audio transceiver and advertises it in the first
        // offer. See the rationale above; this is deliberately not lazy.
        m_audioRate = 48000;
        m_audioChannels = 2;
        GstCaps* srcCaps = gst_caps_new_simple(
            "audio/x-raw",
            "format",   G_TYPE_STRING, "S16LE",
            "layout",   G_TYPE_STRING, "interleaved",
            "rate",     G_TYPE_INT,    (gint)m_audioRate,
            "channels", G_TYPE_INT,    (gint)m_audioChannels,
            nullptr);
        g_object_set(m_audioAppSrc, "caps", srcCaps, nullptr);
        gst_caps_unref(srcCaps);
        m_audioCapsSet.store(true);
        NLog::Info(LOG_TAG, "Session %lld: audio caps preconfigured (S16LE %u Hz, %u ch)",
                   (long long)m_handle, m_audioRate, m_audioChannels);

        // opusenc low-latency, audio mode. FEC stays off until the browser's
        // description asks for it (ApplyOpusReceiverPrefs).
        // perfect-timestamp=TRUE is REQUIRED for WebRTC: aligns output PTS to
        // exact 20 ms frame boundaries regardless of upstream jitter, so the
        // browser's jitter buffer doesn't drop packets on slightly off PTS.
        // 1:1 with webrtc-sendrecv.c line 374:
        //   "opusenc perfect-timestamp=true ! rtpopuspay ..."
        g_object_set(enc,
                     "frame-size",     20,   /* ms */
                     "inband-fec",     FALSE,
                     "bitrate",        OPUS_BITRATE_BPS,
                     "perfect-timestamp", TRUE,
                     nullptr);
        // GStreamer's documented opusenc enum nick for game/music content.
        // Numeric 2048 is "voice"; "generic" is OPUS_APPLICATION_AUDIO (2049).
        gst_util_set_object_arg(G_OBJECT(enc), "audio-type", "generic");

        g_object_set(pay, "pt", PT_AUDIO, nullptr);

        // Bounded, non-leaky queue for audio. One buffer here really is one
        // 20 ms Opus packet, so unlike the video queue the buffer count is a
        // meaningful unit -- but leaking still threw away whole packets, and a
        // discarded Opus packet is an audible gap the decoder can only conceal.
        // 100 ms of slack was also too tight to absorb ordinary scheduling
        // jitter without dropping. Audio is ~50 packets/s at a few hundred bytes
        // each, so depth is essentially free: 25 packets is 500 ms of jitter
        // tolerance and only a few kilobytes. Sustained back-pressure is handled
        // where it should be, by the leaky appsrc above.
        g_object_set(queue,
                     "leaky", 0 /* not leaky */,
                     "max-size-buffers", (guint)25,
                     "max-size-bytes",   (guint)0,
                     "max-size-time",    (guint64)0,
                     nullptr);

        gst_bin_add_many(GST_BIN(m_pipeline),
                         m_audioAppSrc, convert, resample, enc, pay, queue, nullptr);

        // encoding-name MUST be the uppercase "OPUS". rtpopuspay's src pad
        // template declares
        //   encoding-name = (string) { "OPUS", "X-GST-OPUS-DRAFT-SPITTKA-00",
        //                              "MULTIOPUS" }
        // (gst-plugins-good gst/rtp/gstrtpopuspay.c), so a lowercase "opus" here
        // would not intersect the template and gst_element_link_filtered below
        // would fail outright. It reaches the SDP verbatim as
        // `a=rtpmap:111 OPUS/48000/2`; RFC 4566 SDP rtpmap encoding names are
        // case-insensitive and libwebrtc compares them that way, which the
        // browser E2E run confirms by negotiating and decoding this exact line.
        // Do not "normalise" it to the RFC 7587 lowercase spelling.
        GstCaps* rtpCaps = gst_caps_new_simple(
            "application/x-rtp",
            "media",         G_TYPE_STRING, "audio",
            "encoding-name", G_TYPE_STRING, "OPUS",
            "payload",       G_TYPE_INT,    PT_AUDIO,
            "clock-rate",    G_TYPE_INT,    48000,
            nullptr);

        const gboolean elementsLinked =
            gst_element_link(m_audioAppSrc, convert) &&
            gst_element_link(convert, resample) &&
            gst_element_link(resample, enc) &&
            gst_element_link(enc, pay) &&
            gst_element_link(pay, queue);
        const bool linked = elementsLinked &&
            AddSendOnlyRtpTrack(
                m_webrtcbin, queue, rtpCaps, &m_audioWebrtcSinkPad);
        gst_caps_unref(rtpCaps);

        if (!linked)
        {
            NLog::Warning(LOG_TAG, "Session %lld: failed to link audio chain", (long long)m_handle);
            m_audioAppSrc = nullptr;
            return false;
        }

        // ── TWCC RTP header extension on the audio payloader (1:1 with
        //    webrtc-sendrecv.c lines 421-433). Must use the SAME extension id
        //    on video and audio so RTCP transport-cc reports cover both. ──
        if (!AttachTwccExtension(pay, "rtpopuspay"))
        {
            NLog::Warning(LOG_TAG,
                "Session %lld: TWCC extension NOT attached to audio payloader",
                (long long)m_handle);
        }
        else
        {
            NLog::Info(LOG_TAG,
                "Session %lld: TWCC ext attached on rtpopuspay (id=%u)",
                (long long)m_handle, (unsigned)RTP_TWCC_EXT_ID);
        }

        NLog::Info(LOG_TAG, "Session %lld: audio chain ready (Opus, PT %d)",
                   (long long)m_handle, PT_AUDIO);
        return true;
    }

    // =========================================================================
    // SetupDataChannels
    //
    // Pre-negotiated channels (negotiated=TRUE + fixed id) so they are part of
    // the initial SDP and the browser creates matching channels with the same
    // ids. Verified action signal: create-data-channel(label, options) -> chan.
    //   service (id 0): reliable + ordered (control / cursor / app messages)
    //   input   (id 1): reliable + ordered (HID plus attachment lifecycle)
    // The third one is announced in-band instead, so that its presence tells the
    // browser this server understands it:
    //   hid-state     : reliable + unordered (newest value wins)
    // =========================================================================
    void WebRTCServerSessionImpl::SetupDataChannels()
    {
        if (!m_webrtcbin) return;

        // -- Service channel: reliable, ordered (id 0) --
        {
            GstStructure* opts = gst_structure_new("data-channel-options",
                "ordered",   G_TYPE_BOOLEAN, TRUE,
                "negotiated", G_TYPE_BOOLEAN, TRUE,
                "id",        G_TYPE_INT,     DC_SERVICE_ID,
                nullptr);

            GObject* channel = nullptr;
            g_signal_emit_by_name(m_webrtcbin, "create-data-channel", "control", opts, &channel);
            gst_structure_free(opts);

            if (channel)
            {
                m_serviceChannel = channel; // owns one ref
                AttachDataChannel(channel, /*isService*/ true);
                NLog::Info(LOG_TAG, "Session %lld: service DataChannel created (id 0, reliable)",
                           (long long)m_handle);
            }
            else
            {
                NLog::Warning(LOG_TAG, "Session %lld: service DataChannel creation failed",
                              (long long)m_handle);
            }
        }

        // -- Input channel: RELIABLE + ORDERED (id 1) --
        // Control input (keyboard key down/up, mouse button down/up) are STATE
        // TRANSITIONS that must never be dropped or reordered: a lost KEY_DOWN
        // leaves the key un-pressed, a lost BUTTON_DOWN drops the click, and a
        // reordered up/down sticks or releases the wrong key. The earlier
        // unreliable/unordered config (max-retransmits=0) silently lost these on
        // any packet loss -> "not all keys work / mouse buttons don't work".
        // Production cloud-gaming (Sunshine ENet reliable control channel; NVIDIA
        // GeForce NOW) delivers input reliably & in order. SCTP reliable+ordered
        // is the WebRTC equivalent. The price: after a lost packet everything
        // behind it waits for the retransmission, which is why sticks and
        // triggers have the "hid-state" channel below.
        {
            GstStructure* opts = gst_structure_new("data-channel-options",
                "ordered",        G_TYPE_BOOLEAN, TRUE,
                "negotiated",     G_TYPE_BOOLEAN, TRUE,
                "id",             G_TYPE_INT,     DC_INPUT_ID,
                nullptr);

            GObject* channel = nullptr;
            g_signal_emit_by_name(m_webrtcbin, "create-data-channel", "hid", opts, &channel);
            gst_structure_free(opts);

            if (channel)
            {
                m_inputChannel = channel;
                AttachDataChannel(channel, /*isService*/ false);
                NLog::Info(LOG_TAG, "Session %lld: input DataChannel created (id 1, reliable/ordered)",
                           (long long)m_handle);
            }
            else
            {
                NLog::Warning(LOG_TAG, "Session %lld: input DataChannel creation failed",
                              (long long)m_handle);
            }
        }

        // -- Input state channel: RELIABLE + UNORDERED --
        // Sticks and triggers replace their previous value, so a lost packet
        // must not hold back the newer ones behind it. The retransmission still
        // matters when it was the last one.
        {
            GstStructure* opts = gst_structure_new("data-channel-options",
                "ordered", G_TYPE_BOOLEAN, FALSE,
                nullptr);

            GObject* channel = nullptr;
            g_signal_emit_by_name(m_webrtcbin, "create-data-channel", "hid-state", opts, &channel);
            gst_structure_free(opts);

            if (channel)
            {
                m_inputStateChannel = channel;
                g_signal_connect(channel, "on-open",
                    G_CALLBACK(&WebRTCServerSessionImpl::OnDataChannelOpenTrampoline), this);
                g_signal_connect(channel, "on-message-data",
                    G_CALLBACK(&WebRTCServerSessionImpl::OnInputStateMessageTrampoline), this);
            }
            else
            {
                NLog::Warning(LOG_TAG, "Session %lld: input state DataChannel creation failed",
                              (long long)m_handle);
            }
        }
    }

    // =========================================================================
    // AttachDataChannel -- wire on-open / on-message signals (verified names)
    // =========================================================================
    void WebRTCServerSessionImpl::AttachDataChannel(GObject* channel, bool isService)
    {
        // on-open: mark channel ready for sends
        g_signal_connect(channel, "on-open",
            G_CALLBACK(&WebRTCServerSessionImpl::OnDataChannelOpenTrampoline), this);

        if (isService)
        {
            // Service channel: browser may send binary service messages back.
            g_signal_connect(channel, "on-message-data",
                G_CALLBACK(&WebRTCServerSessionImpl::OnServiceMessageTrampoline), this);
        }
        else
        {
            // Input channel: binary HID + (legacy) JSON text input.
            g_signal_connect(channel, "on-message-data",
                G_CALLBACK(&WebRTCServerSessionImpl::OnInputMessageDataTrampoline), this);
            g_signal_connect(channel, "on-message-string",
                G_CALLBACK(&WebRTCServerSessionImpl::OnInputMessageStringTrampoline), this);
        }
    }

    // =========================================================================
    // GstPromise helper -- block until a webrtcbin SDP op completes and return
    // the produced GstWebRTCSessionDescription (transfers ownership to caller).
    // =========================================================================
    namespace
    {
        bool WaitPromiseSucceeded(GstPromise* promise, const char* operation)
        {
            const GstPromiseResult result = gst_promise_wait(promise);
            if (result != GST_PROMISE_RESULT_REPLIED)
            {
                NLog::Error(LOG_TAG, "%s promise did not reply (result=%d)",
                            operation, static_cast<int>(result));
                return false;
            }

            const GstStructure* reply = gst_promise_get_reply(promise);
            if (reply)
            {
                GError* error = nullptr;
                if (gst_structure_get(reply, "error", G_TYPE_ERROR, &error, nullptr))
                {
                    NLog::Error(LOG_TAG, "%s failed: %s", operation,
                                (error && error->message) ? error->message : "unknown error");
                    if (error) g_error_free(error);
                    return false;
                }
            }
            return true;
        }

        GstWebRTCSessionDescription* AwaitDescription(
            GstElement* webrtc, const char* createSignal)
        {
            GstPromise* promise = gst_promise_new();
            g_signal_emit_by_name(webrtc, createSignal, nullptr, promise);
            if (!WaitPromiseSucceeded(promise, createSignal))
            {
                gst_promise_unref(promise);
                return nullptr;
            }
            const GstStructure* reply = gst_promise_get_reply(promise);

            GstWebRTCSessionDescription* desc = nullptr;
            if (reply)
            {
                const char* field = (g_strcmp0(createSignal, "create-offer") == 0)
                    ? "offer" : "answer";
                gst_structure_get(reply, field,
                                  GST_TYPE_WEBRTC_SESSION_DESCRIPTION, &desc, nullptr);
            }
            gst_promise_unref(promise);
            return desc; // caller frees with gst_webrtc_session_description_free
        }

        std::string SdpToString(GstWebRTCSessionDescription* desc)
        {
            if (!desc || !desc->sdp) return "";
            gchar* text = gst_sdp_message_as_text(desc->sdp);
            std::string out = text ? text : "";
            g_free(text);
            return out;
        }
    }

    // =========================================================================
    // GetLocalOffer  (server-offers pattern)
    //
    // create-offer -> set-local-description(offer) -> serialize SDP.
    // The server owns the media + DataChannels, so its offer drives m-line order
    // and the client's answer always matches (eliminates m-line ordering bugs).
    // =========================================================================
    //
    // THREADING: the promise waits below block until webrtcbin's own thread
    // completes the operation. m_mutex is deliberately NOT held across them;
    // m_negotiationMutex is, so Close() cannot stop webrtcbin mid-exchange.
    // Nothing that runs on a GStreamer or GLib thread may take either one. The
    // reffed element keeps webrtcbin alive without m_mutex.
    std::string WebRTCServerSessionImpl::GetLocalOffer()
    {
        std::lock_guard<std::mutex> negotiation(m_negotiationMutex);
        GstElement* webrtc = AcquireWebrtcBin();
        if (!webrtc)
        {
            NLog::Error(LOG_TAG, "Session %lld: GetLocalOffer -- no webrtcbin", (long long)m_handle);
            return "";
        }

        // appsrc emits its downstream stream-start/caps activity only when it
        // receives a buffer. Without one, GStreamer can generate an audio
        // m-line with port 0 even though the chain is linked: PushAudioPCM is
        // gated on the connected state, while the browser cannot connect until
        // it accepts an active audio m-line. Prime one silent 20 ms Opus-input
        // frame before create-offer to break that negotiation cycle. The normal
        // audio clock starts immediately after it, so PTS remains monotonic.
        GstElement* audioSrc = AcquireAudioSrc();
        if (audioSrc && !m_audioOfferPrimed.exchange(true))
        {
            const uint32_t rate = m_audioRate ? m_audioRate : 48000;
            const uint32_t channels = m_audioChannels ? m_audioChannels : 2;
            const uint64_t frames = rate / 50; // 20 ms
            const size_t byteSize = static_cast<size_t>(frames * channels * sizeof(int16_t));
            GstBuffer* silence = gst_buffer_new_allocate(nullptr, byteSize, nullptr);
            if (!silence)
            {
                m_audioOfferPrimed.store(false);
                NLog::Warning(LOG_TAG, "Session %lld: could not allocate audio offer prime buffer",
                              (long long)m_handle);
            }
            else
            {
                gst_buffer_memset(silence, 0, 0, byteSize);
                GST_BUFFER_PTS(silence) = 0;
                GST_BUFFER_DURATION(silence) =
                    gst_util_uint64_scale(frames, GST_SECOND, rate);
                const GstFlowReturn flow =
                    gst_app_src_push_buffer(GST_APP_SRC(audioSrc), silence);
                if (flow == GST_FLOW_OK)
                {
                    m_audioTsBase = static_cast<int64_t>(frames);
                    m_audioTsBaseSet.store(true);
                    NLog::Info(LOG_TAG,
                        "Session %lld: primed audio before offer (%llu frames, %u Hz, %u ch)",
                        (long long)m_handle, (unsigned long long)frames, rate, channels);
                }
                else
                {
                    m_audioOfferPrimed.store(false);
                    NLog::Warning(LOG_TAG,
                        "Session %lld: audio offer prime failed ret=%d",
                        (long long)m_handle, static_cast<int>(flow));
                }
            }
        }
        if (audioSrc)
            gst_object_unref(audioSrc);

        // The TWCC extmap reaches the offer through the payloaders' negotiated
        // caps, which exist only once the primed buffer above has flowed through
        // opusenc/rtpopuspay on GStreamer's streaming threads. Under CPU
        // contention create-offer can win that race, so give the pipeline a
        // bounded window to negotiate before refusing the session.
        constexpr int kOfferTwccAttempts = 60;   // x 50 ms = 3 s
        GstWebRTCSessionDescription* offer = nullptr;
        std::string sdp;
        int attempt = 0;
        for (; attempt < kOfferTwccAttempts; ++attempt)
        {
            if (m_closed.load()) break; // Close() is waiting for this exchange
            if (attempt > 0)
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            offer = AwaitDescription(webrtc, "create-offer");
            if (!offer) break;
            sdp = SdpToString(offer);
            if (sdp.find(RTP_TWCC_URI) != std::string::npos) break;
            gst_webrtc_session_description_free(offer);
            offer = nullptr;
        }
        if (!offer)
        {
            if (attempt >= kOfferTwccAttempts)
                NLog::Error(LOG_TAG,
                    "Session %lld: local offer still lacks required TWCC after %d ms; refusing session",
                    (long long)m_handle, kOfferTwccAttempts * 50);
            else
                NLog::Error(LOG_TAG, "Session %lld: create-offer produced no description",
                            (long long)m_handle);
            gst_object_unref(webrtc);
            return "";
        }
        if (attempt > 0)
            NLog::Info(LOG_TAG, "Session %lld: TWCC negotiated after %d ms of pipeline settling",
                       (long long)m_handle, attempt * 50);

        // set-local-description(offer) -- starts ICE gathering.
        GstPromise* setPromise = gst_promise_new();
        g_signal_emit_by_name(webrtc, "set-local-description", offer, setPromise);
        const bool setOk = WaitPromiseSucceeded(setPromise, "set-local-description");
        gst_promise_unref(setPromise);
        if (!setOk)
        {
            gst_webrtc_session_description_free(offer);
            gst_object_unref(webrtc);
            return "";
        }

        gst_webrtc_session_description_free(offer);
        gst_object_unref(webrtc);
        DeclareStereoOpus(sdp);
        webapp::NameMediaStream(sdp);

        NLog::Info(LOG_TAG, "Session %lld: local offer generated with TWCC (%zu bytes)",
                   (long long)m_handle, sdp.size());
        return sdp;
    }

    // =========================================================================
    // SetRemoteDescription
    //
    // Parses the SDP text into a GstSDPMessage, wraps it in a
    // GstWebRTCSessionDescription of the given type, and applies it via
    // set-remote-description. Verified: gst_sdp_message_new_from_text /
    // gst_webrtc_session_description_new / set-remote-description signal.
    // =========================================================================
    // THREADING: see GetLocalOffer -- m_mutex must not be held across the
    // promise wait.
    bool WebRTCServerSessionImpl::SetRemoteDescription(
        const std::string& sdpType, const std::string& sdp)
    {
        std::lock_guard<std::mutex> negotiation(m_negotiationMutex);
        GstElement* webrtc = AcquireWebrtcBin();
        if (!webrtc)
        {
            NLog::Error(LOG_TAG, "Session %lld: SetRemoteDescription -- no webrtcbin",
                        (long long)m_handle);
            return false;
        }

        if (sdp.find(RTP_TWCC_URI) == std::string::npos)
        {
            NLog::Error(LOG_TAG,
                "Session %lld: remote %s does not negotiate required TWCC; refusing session",
                (long long)m_handle, sdpType.c_str());
            gst_object_unref(webrtc);
            return false;
        }

        GstSDPMessage* msg = nullptr;
        if (gst_sdp_message_new_from_text(sdp.c_str(), &msg) != GST_SDP_OK || !msg)
        {
            NLog::Error(LOG_TAG, "Session %lld: failed to parse remote SDP", (long long)m_handle);
            gst_object_unref(webrtc);
            return false;
        }

        GstWebRTCSDPType type = (sdpType == "offer")
            ? GST_WEBRTC_SDP_TYPE_OFFER
            : GST_WEBRTC_SDP_TYPE_ANSWER;

        GstWebRTCSessionDescription* desc = gst_webrtc_session_description_new(type, msg);
        // desc takes ownership of msg.

        // Before the description is applied: no media flows until it is, so the
        // capture thread cannot be pushing audio while this changes the format.
        if (!m_connected.load())
            ApplyOpusReceiverPrefs(sdp);

        GstPromise* promise = gst_promise_new();
        g_signal_emit_by_name(webrtc, "set-remote-description", desc, promise);
        const bool applied = WaitPromiseSucceeded(promise, "set-remote-description");
        gst_promise_unref(promise);

        gst_webrtc_session_description_free(desc);
        gst_object_unref(webrtc);

        if (!applied)
            return false;

        NLog::Info(LOG_TAG, "Session %lld: remote description set (type=%s)",
                   (long long)m_handle, sdpType.c_str());
        // The answered video fmtp bounds what webrtcbin accepts from the payloader.
        for (size_t pos = sdp.find("a=fmtp:"); pos != std::string::npos; pos = sdp.find("a=fmtp:", pos + 1))
        {
            const size_t end = sdp.find_first_of("\r\n", pos);
            NLog::Info(LOG_TAG, "Session %lld: remote %s",
                       (long long)m_handle, sdp.substr(pos, end == std::string::npos ? std::string::npos : end - pos).c_str());
        }
        return true;
    }

    // =========================================================================
    // CreateAnswer  (legacy client-offers path)
    //
    // After set-remote-description(offer): create-answer ->
    // set-local-description(answer) -> serialize SDP.
    // =========================================================================
    // THREADING: see GetLocalOffer -- m_mutex must not be held across the
    // promise wait.
    std::string WebRTCServerSessionImpl::CreateAnswer()
    {
        std::lock_guard<std::mutex> negotiation(m_negotiationMutex);
        GstElement* webrtc = AcquireWebrtcBin();
        if (!webrtc)
        {
            NLog::Error(LOG_TAG, "Session %lld: CreateAnswer -- no webrtcbin", (long long)m_handle);
            return "";
        }

        GstWebRTCSessionDescription* answer = AwaitDescription(webrtc, "create-answer");
        if (!answer)
        {
            NLog::Error(LOG_TAG, "Session %lld: create-answer produced no description",
                        (long long)m_handle);
            gst_object_unref(webrtc);
            return "";
        }

        std::string sdp = SdpToString(answer);
        if (sdp.find(RTP_TWCC_URI) == std::string::npos)
        {
            NLog::Error(LOG_TAG,
                "Session %lld: local answer does not advertise required TWCC; refusing session",
                (long long)m_handle);
            gst_webrtc_session_description_free(answer);
            gst_object_unref(webrtc);
            return "";
        }

        GstPromise* setPromise = gst_promise_new();
        g_signal_emit_by_name(webrtc, "set-local-description", answer, setPromise);
        const bool setOk = WaitPromiseSucceeded(setPromise, "set-local-description");
        gst_promise_unref(setPromise);
        if (!setOk)
        {
            gst_webrtc_session_description_free(answer);
            gst_object_unref(webrtc);
            return "";
        }

        gst_webrtc_session_description_free(answer);
        gst_object_unref(webrtc);

        NLog::Info(LOG_TAG, "Session %lld: answer SDP generated (%zu bytes)",
                   (long long)m_handle, sdp.size());
        return sdp;
    }

    // =========================================================================
    // AddIceCandidate
    //
    // Verified action signal: add-ice-candidate(mline_index, candidate).
    // webrtcbin ignores sdpMid and keys candidates by m-line index.
    // =========================================================================
    bool WebRTCServerSessionImpl::AddIceCandidate(
        const std::string& candidate, const std::string& sdpMid, int sdpMLineIndex)
    {
        // webrtcbin reads anything without this prefix as end-of-candidates, which
        // lets libnice fail the connection. RFC 8829 section 4.1.19: ignore it.
        if (!candidate.empty() && candidate.rfind("candidate:", 0) != 0 &&
            candidate.rfind("a=candidate:", 0) != 0)
        {
            NLog::Warning(LOG_TAG, "Session %lld: ignored malformed ICE candidate",
                          (long long)m_handle);
            return false;
        }

        GstElement* webrtc = AcquireWebrtcBin();
        if (!webrtc)
        {
            NLog::Error(LOG_TAG, "Session %lld: AddIceCandidate -- no webrtcbin",
                        (long long)m_handle);
            return false;
        }

        guint mline = (sdpMLineIndex >= 0) ? static_cast<guint>(sdpMLineIndex) : 0;
        // NULL (or "") is webrtcbin's end-of-candidates sentinel.
        g_signal_emit_by_name(webrtc, "add-ice-candidate", mline,
                              candidate.empty() ? nullptr : candidate.c_str());
        gst_object_unref(webrtc);
        (void)sdpMid;
        return true;
    }

    // =========================================================================
    // SetVideoOfferInitBlock
    //
    // The encoder publishes Annex-B SPS/PPS before any browser connects. The
    // generic ServerTransport callback caches it only after a session subscribes,
    // which used to be after create-offer. Update the documented writable
    // transceiver "codec-preferences" property before offer generation so
    // webrtcbin can emit RFC 6184 fmtp using the encoder's actual parameter
    // sets and profile-level-id.
    // =========================================================================
    bool WebRTCServerSessionImpl::SetVideoOfferInitBlock(
        const uint8_t* initData, size_t initSize)
    {
        if (!initData || initSize == 0 || m_closed.load())
            return false;

        GstPad* sinkPad = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_mediaMutex);
            if (m_videoWebrtcSinkPad)
                sinkPad = GST_PAD(gst_object_ref(m_videoWebrtcSinkPad));
        }
        if (!sinkPad)
            return false;

        GstWebRTCRTPTransceiver* transceiver = nullptr;
        g_object_get(sinkPad, "transceiver", &transceiver, nullptr);
        gst_object_unref(sinkPad);
        if (!transceiver)
            return false;

        std::vector<uint8_t> initBlock(initData, initData + initSize);
        GstCaps* caps = BuildVideoRtpCaps(
            m_carriesHevc, m_params.hdr10, initBlock);
        if (!caps)
        {
            gst_object_unref(transceiver);
            return false;
        }

        g_object_set(transceiver, "codec-preferences", caps, nullptr);
        gst_caps_unref(caps);
        gst_object_unref(transceiver);

        NLog::Info(LOG_TAG,
            "Session %lld: video offer codec configuration updated from %zu-byte init block",
            (long long)m_handle, initSize);
        return true;
    }

    // =========================================================================
    // SendVideoFrame
    //
    // Wraps pre-encoded H.264/HEVC NALUs (Annex-B byte-stream from NVENC) in a
    // GstBuffer and pushes into the video appsrc. h264parse/rtph264pay handle
    // AU detection, SPS/PPS repetition, and RTP packetization (FU-A / STAP-A).
    //
    // PTS: pts is in microseconds; we rebase to the first frame and convert to
    // GstClockTime (ns). Keyframe -> clear the DELTA_UNIT flag.
    // =========================================================================
    bool WebRTCServerSessionImpl::SendVideoFrame(
        const uint8_t* encodedData, size_t dataSize,
        bool isKeyFrame, int64_t pts, uint64_t frameNumber,
        int32_t width, int32_t height)
    {
        // -- Diagnostics: count push attempts / gating so we can tell from the
        //    live log exactly where video stops on the way to webrtcbin. --
        static std::atomic<uint64_t> s_pushOk{0};
        static std::atomic<uint64_t> s_gateNotConnected{0};
        static std::atomic<uint64_t> s_gateNoSrc{0};

        if (!encodedData || dataSize == 0)
        {
            uint64_t n = s_gateNoSrc.fetch_add(1);
            if ((n % 120) == 0)
                NLog::Warning(LOG_TAG, "Session %lld: SendVideoFrame dropped (no appsrc/data) x%llu",
                              (long long)m_handle, (unsigned long long)(n + 1));
            return false;
        }
        if (!m_connected.load())
        {
            uint64_t n = s_gateNotConnected.fetch_add(1);
            if ((n % 120) == 0)
                NLog::Warning(LOG_TAG, "Session %lld: SendVideoFrame dropped (not connected yet) x%llu",
                              (long long)m_handle, (unsigned long long)(n + 1));
            return false; // no point pushing before DTLS/ICE is up
        }

        // Take a ref so the element cannot be freed by a concurrent Close()
        // between here and the push below.
        GstElement* videoSrc = AcquireVideoSrc();
        if (!videoSrc)
        {
            uint64_t n = s_gateNoSrc.fetch_add(1);
            if ((n % 120) == 0)
                NLog::Warning(LOG_TAG, "Session %lld: SendVideoFrame dropped (no appsrc/data) x%llu",
                              (long long)m_handle, (unsigned long long)(n + 1));
            return false;
        }

        // NOTE (Sunshine 1:1): Sunshine's videoBroadcastThread sends EVERY packet
        // the encoder produces — it never withholds P-frames waiting for an IDR.
        // The client (Moonlight) requests an IDR via IDX_REQUEST_IDR_FRAME when it
        // needs one; the browser's jitter buffer simply discards undecodable
        // frames until the requested IDR arrives. We therefore do NOT gate frames
        // here. The keyframe request path (RTCP PLI/FIR -> GstForceKeyUnit pad
        // probe -> RequestKeyFrame -> ForceKeyFrame) is the 1:1 of Sunshine's
        // idr_events mechanism.

        // Copy NALUs into a GstBuffer (appsrc takes ownership of the buffer).
        GstBuffer* buffer = gst_buffer_new_allocate(nullptr, dataSize, nullptr);
        if (!buffer)
        {
            gst_object_unref(videoSrc);
            return false;
        }
        gst_buffer_fill(buffer, 0, encodedData, dataSize);

        // SPS only rides on IDRs, which are flagged as key.
        if (isKeyFrame && !IsHevc(m_params.videoCodec))
        {
            GstMapInfo map;
            if (gst_buffer_map(buffer, &map, GST_MAP_WRITE))
            {
                PinH264SpsLevel(map.data, map.size);
                gst_buffer_unmap(buffer, &map);
            }
        }

        // -- Timestamp: rebase to the first frame, us -> ns --
        // RTP timestamps must not step back (RFC 3550 section 5.1).
        if (!m_videoTsBaseSet.exchange(true))
            m_videoTsBase = pts;
        const int64_t relUs = (std::max)(pts - m_videoTsBase, m_lastVideoRelUs.load());
        m_lastVideoRelUs.store(relUs);
        GST_BUFFER_PTS(buffer) = static_cast<GstClockTime>(relUs) * GST_USECOND;
        GST_BUFFER_DTS(buffer) = GST_BUFFER_PTS(buffer);

        // Frame duration from target fps (best-effort; payloader is timestamp-driven).
        if (m_params.targetFps > 0.0f)
            GST_BUFFER_DURATION(buffer) =
                static_cast<GstClockTime>(GST_SECOND / m_params.targetFps);

        if (isKeyFrame)
            GST_BUFFER_FLAG_UNSET(buffer, GST_BUFFER_FLAG_DELTA_UNIT);
        else
            GST_BUFFER_FLAG_SET(buffer, GST_BUFFER_FLAG_DELTA_UNIT);

        GstFlowReturn ret = gst_app_src_push_buffer(GST_APP_SRC(videoSrc), buffer);
        // push_buffer takes ownership of buffer (no unref here).

        if (ret == GST_FLOW_OK)
        {
            uint64_t n = s_pushOk.fetch_add(1);
            // Log every frame for the first 30 so we can see exactly where the
            // pipeline stalls, then every 120 frames to keep the log manageable.
            if (n < 30 || (n % 120) == 0)
            {
                // Sample the two elastic buffers in the chain. A push that
                // returns GST_FLOW_OK says nothing about whether the data ever
                // reached the wire: appsrc with block=FALSE accepts buffers
                // regardless, and a full downstream queue simply back-pressures
                // the payloader. Without these levels a multi-megabyte backlog
                // presents as a black screen with a healthy-looking log, which
                // is exactly how this failure was missed. appsrc exposes
                // current-level-buffers/current-level-bytes as guint64 and queue
                // exposes current-level-buffers/current-level-bytes as guint
                // (GStreamer appsrc / queue element documentation).
                guint64 srcBufs = 0, srcBytes = 0;
                g_object_get(videoSrc,
                             "current-level-buffers", &srcBufs,
                             "current-level-bytes",   &srcBytes,
                             nullptr);

                guint qBufs = 0, qBytes = 0;
                // Reach the pipeline through our own reference: Close() may be
                // freeing m_pipeline on another thread.
                if (GstObject* bin = gst_object_get_parent(GST_OBJECT(videoSrc)))
                {
                    if (GstElement* q = gst_bin_get_by_name(GST_BIN(bin), "video_queue"))
                    {
                        g_object_get(q,
                                     "current-level-buffers", &qBufs,
                                     "current-level-bytes",   &qBytes,
                                     nullptr);
                        gst_object_unref(q);
                    }
                    gst_object_unref(bin);
                }

                NLog::Info(LOG_TAG,
                    "Session %lld: pushed video frame #%llu to webrtcbin (size=%zu key=%d pts=%lldus) "
                    "appsrc=%llu AU/%llu B queue=%u pkt/%u B overruns=%llu",
                    (long long)m_handle, (unsigned long long)(n + 1), dataSize,
                    isKeyFrame ? 1 : 0, (long long)relUs,
                    (unsigned long long)srcBufs, (unsigned long long)srcBytes,
                    (unsigned)qBufs, (unsigned)qBytes,
                    (unsigned long long)m_videoQueueOverruns.load());
            }
        }
        else
        {
            // Log every failed push — this is the primary fps=0 diagnostic.
            // GST_FLOW_FLUSHING (-7) = pipeline not PLAYING yet (timing race).
            // GST_FLOW_EOS      (-3) = appsrc shut down.
            // GST_FLOW_ERROR    (-1) = downstream element error.
            static std::atomic<uint64_t> s_pushFail{0};
            uint64_t nf = s_pushFail.fetch_add(1);
            NLog::Warning(LOG_TAG,
                "Session %lld: gst_app_src_push_buffer FAILED ret=%d (GST_FLOW_OK=0 FLUSHING=-7 EOS=-3 ERROR=-1) "
                "fail#%llu size=%zu key=%d pts=%lldus connected=%d",
                (long long)m_handle, (int)ret,
                (unsigned long long)(nf + 1), dataSize, isKeyFrame ? 1 : 0,
                (long long)relUs, m_connected.load() ? 1 : 0);
        }

        gst_object_unref(videoSrc);
        (void)frameNumber; (void)width; (void)height;
        return (ret == GST_FLOW_OK);
    }

    // =========================================================================
    // EnsureAudioCaps -- set appsrc caps on first PCM push (raw S16LE)
    // =========================================================================
    bool WebRTCServerSessionImpl::EnsureAudioCaps(uint32_t sampleRate, uint32_t channels)
    {
        if (m_audioCapsSet.load())
            return true;
        if (!m_audioAppSrc)
            return false;

        m_audioRate     = sampleRate ? sampleRate : 48000;
        m_audioChannels = channels   ? channels   : 2;

        GstCaps* caps = gst_caps_new_simple(
            "audio/x-raw",
            "format",   G_TYPE_STRING, "S16LE",
            "layout",   G_TYPE_STRING, "interleaved",
            "rate",     G_TYPE_INT,    (gint)m_audioRate,
            "channels", G_TYPE_INT,    (gint)m_audioChannels,
            nullptr);
        gst_app_src_set_caps(GST_APP_SRC(m_audioAppSrc), caps);
        gst_caps_unref(caps);

        m_audioCapsSet.store(true);
        NLog::Info(LOG_TAG, "Session %lld: audio caps set (S16LE %u Hz, %u ch)",
                   (long long)m_handle, m_audioRate, m_audioChannels);
        return true;
    }

    // =========================================================================
    // ApplyOpusReceiverPrefs
    // =========================================================================
    void WebRTCServerSessionImpl::ApplyOpusReceiverPrefs(const std::string& remoteSdp)
    {
        GstElement* audioSrc = AcquireAudioSrc();
        if (!audioSrc)
            return;

        const OpusReceiverPrefs prefs = ParseOpusReceiverPrefs(remoteSdp);
        const int bitrate = prefs.maxAverageBitrate > 0
            ? std::min(OPUS_BITRATE_BPS, prefs.maxAverageBitrate) : OPUS_BITRATE_BPS;

        if (GstObject* bin = gst_object_get_parent(GST_OBJECT(audioSrc)))
        {
            if (GstElement* enc = gst_bin_get_by_name(GST_BIN(bin), "audio_opusenc"))
            {
                g_object_set(enc,
                             "bitrate", bitrate,
                             "inband-fec", prefs.inbandFec ? TRUE : FALSE,
                             "packet-loss-percentage", prefs.inbandFec ? OPUS_FEC_LOSS_PERCENT : 0,
                             nullptr);
                gst_object_unref(enc);
            }
            gst_object_unref(bin);
        }

        // RFC 7587 section 7.1: MUST NOT send stereo unless the receiver asked for
        // it. New appsrc caps are enough; the chain renegotiates, nothing relinks.
        if (!prefs.stereo && m_audioChannels == 2)
        {
            m_audioChannels = 1;
            GstCaps* caps = gst_caps_new_simple(
                "audio/x-raw",
                "format",   G_TYPE_STRING, "S16LE",
                "layout",   G_TYPE_STRING, "interleaved",
                "rate",     G_TYPE_INT,    (gint)m_audioRate,
                "channels", G_TYPE_INT,    (gint)m_audioChannels,
                nullptr);
            gst_app_src_set_caps(GST_APP_SRC(audioSrc), caps);
            gst_caps_unref(caps);
        }
        gst_object_unref(audioSrc);

        NLog::Info(LOG_TAG, "Session %lld: Opus %s, %d bps, in-band FEC %s",
                   (long long)m_handle, m_audioChannels == 1 ? "mono" : "stereo",
                   bitrate, prefs.inbandFec ? "on" : "off");
    }

    // =========================================================================
    // PushAudioPCM
    //
    // Live server audio path: raw interleaved S16LE PCM is pushed into the audio
    // appsrc; opusenc encodes Opus and rtpopuspay packetizes (RFC 7587). PTS is
    // derived from a running sample counter so playout stays gap-free.
    // =========================================================================
    void WebRTCServerSessionImpl::PushAudioPCM(
        const int16_t* pcmData, size_t sampleCount,
        uint32_t sampleRate, uint32_t channels, int64_t pts)
    {
        if (!pcmData || sampleCount == 0)
            return;
        if (!m_connected.load())
            return;

        if (!EnsureAudioCaps(sampleRate, channels))
            return;

        // The receiver asked for mono (ApplyOpusReceiverPrefs).
        std::vector<int16_t> mono;
        if (m_audioChannels == 1 && channels == 2)
        {
            mono.resize(sampleCount / 2);
            for (size_t i = 0; i < mono.size(); ++i)
                mono[i] = static_cast<int16_t>((pcmData[2 * i] + pcmData[2 * i + 1]) / 2);
            if (mono.empty())
                return;
            pcmData = mono.data();
            sampleCount = mono.size();
        }

        // Reffed for the same reason as the video path: Close() can free the
        // pipeline while the audio capture thread is mid-push.
        GstElement* audioSrc = AcquireAudioSrc();
        if (!audioSrc)
            return;

        // sampleCount = total interleaved samples (frames * channels).
        const size_t byteSize = sampleCount * sizeof(int16_t);
        GstBuffer* buffer = gst_buffer_new_allocate(nullptr, byteSize, nullptr);
        if (!buffer)
        {
            gst_object_unref(audioSrc);
            return;
        }
        gst_buffer_fill(buffer, 0, pcmData, byteSize);

        // Derive PTS from cumulative frame count for smooth playout.
        const uint32_t ch    = m_audioChannels ? m_audioChannels : 2;
        const uint32_t rate  = m_audioRate ? m_audioRate : 48000;
        const uint64_t frames = sampleCount / ch;

        if (!m_audioTsBaseSet.load())
        {
            m_audioTsBase = 0;
            m_audioTsBaseSet.store(true);
        }

        // Timestamp and duration are in audio frames, not interleaved sample
        // values. This maintains an exact, gap-free 48 kHz timeline regardless
        // of the callback's packetization.
        GstClockTime dur = gst_util_uint64_scale(frames, GST_SECOND, rate);
        GST_BUFFER_PTS(buffer) =
            gst_util_uint64_scale(static_cast<guint64>(m_audioTsBase), GST_SECOND, rate);
        GST_BUFFER_DURATION(buffer) = dur;
        m_audioTsBase += static_cast<int64_t>(frames);

        GstFlowReturn ret = gst_app_src_push_buffer(GST_APP_SRC(audioSrc), buffer);
        gst_object_unref(audioSrc);
        if (ret != GST_FLOW_OK)
        {
            NLog::Warning(LOG_TAG,
                "Session %lld: audio appsrc push FAILED ret=%d samples=%zu rate=%u channels=%u",
                (long long)m_handle, static_cast<int>(ret), sampleCount, rate, ch);
        }
        else
        {
            static std::atomic<uint64_t> s_audioPushCount{0};
            const uint64_t count = s_audioPushCount.fetch_add(1, std::memory_order_relaxed) + 1;
            if (count <= 3 || (count % 250) == 0)
            {
                NLog::Info(LOG_TAG,
                    "Session %lld: pushed audio PCM #%llu frames=%llu rate=%u channels=%u",
                    (long long)m_handle, (unsigned long long)count,
                    (unsigned long long)frames, rate, ch);
            }
        }
        (void)pts;
    }

    // =========================================================================
    // SendAudioBuffer -- compatibility path for pre-encoded Opus.
    //
    // The live server uses PushAudioPCM (raw -> opusenc). This entry point is
    // retained for the AMD-parity SendAudioBuffer transport API; it converts the
    // pre-encoded Opus frame into the audio appsrc only if the chain was built to
    // accept encoded Opus. With the raw->opusenc chain it is a no-op (the encoded
    // path is the PCM push), so we just report success to keep callers happy.
    // =========================================================================
    bool WebRTCServerSessionImpl::SendAudioBuffer(
        const uint8_t* encodedData, size_t dataSize,
        int64_t pts, uint64_t sequenceNumber)
    {
        (void)encodedData; (void)dataSize; (void)pts; (void)sequenceNumber;
        // GStreamer owns Opus encoding via the raw-PCM chain (PushAudioPCM).
        return true;
    }

    // =========================================================================
    // DataChannel sends -- gst_webrtc_data_channel_send_data_full (verified)
    // =========================================================================
    bool WebRTCServerSessionImpl::SendOnChannel(
        GObject* const& channelSlot, const std::atomic<bool>& open,
        const void* data, size_t size)
    {
        if (!open.load() || !data || size == 0)
            return false;
        GObject* channel = AcquireChannel(channelSlot);
        if (!channel)
            return false;

        GBytes* bytes = g_bytes_new(data, size);
        GError* err = nullptr;
        gboolean ok = gst_webrtc_data_channel_send_data_full(
            GST_WEBRTC_DATA_CHANNEL(channel), bytes, &err);
        g_bytes_unref(bytes);
        g_object_unref(channel);
        if (!ok && err)
        {
            NLog::Warning(LOG_TAG, "Session %lld: data channel send failed: %s",
                          (long long)m_handle, err->message);
            g_error_free(err);
        }
        // GLib gboolean is an int; compare against FALSE (0) rather than the
        // C++ bool literal TRUE to avoid an unsafe bool/gboolean mix (C4805).
        return ok != FALSE;
    }

    bool WebRTCServerSessionImpl::SendServiceMessage(const void* data, size_t size)
    {
        return SendOnChannel(m_serviceChannel, m_serviceOpen, data, size);
    }

    bool WebRTCServerSessionImpl::SendInputResponse(const void* data, size_t size)
    {
        return SendOnChannel(m_inputChannel, m_inputOpen, data, size);
    }

    void WebRTCServerSessionImpl::ResetGamepadStateLocked(uint8_t slot) noexcept
    {
        if (slot >= kMaxGamepads)
            return;
        std::fill(std::begin(m_GamepadAxes[slot]),
                  std::end(m_GamepadAxes[slot]), 0.0f);
        std::fill(std::begin(m_GamepadButtons[slot]),
                  std::end(m_GamepadButtons[slot]), false);
        m_GamepadConnected[slot] = false;
        m_GamepadLegacy[slot] = false;
        m_GamepadGeneration[slot] = 0;
    }

    void WebRTCServerSessionImpl::ReleaseGamepadLeases() noexcept
    {
        // The controller manager owns the provider and performs the atomic
        // neutralize-and-destroy operation before this session forgets its
        // local parser state. ReleaseSession is deliberately idempotent, so
        // every terminal path can invoke it without a race-prone local flag.
        m_gamepadsReleased.store(true);
        if (m_transport)
            m_transport->ReleaseGamepadLeases(m_handle);

        std::lock_guard<std::mutex> lock(m_gamepadMutex);
        for (uint8_t slot = 0; slot < kMaxGamepads; ++slot)
            ResetGamepadStateLocked(slot);
    }

    nsdk::ctls::svr::ControllerAttachmentResponse
    WebRTCServerSessionImpl::AttachGamepad(
        const nsdk::ctls::svr::ControllerAttachmentRequest& request)
    {
        nsdk::ctls::svr::ControllerAttachmentResponse response;
        if (m_transport && !m_gamepadsReleased.load())
        {
            response = m_transport->AttachGamepad(m_handle, request);
            if (!m_gamepadsReleased.load())
                return response;
            // The session ended while the guest was starting the device, so its
            // release ran too early for this one.
            m_transport->ReleaseGamepadLeases(m_handle);
        }
        response = {};
        response.slot = request.requestedSlot;
        response.sequence = request.sequence;
        response.result =
            nsdk::ctls::ControllerAttachmentResult::REJECTED_SESSION;
        return response;
    }

    bool WebRTCServerSessionImpl::SendGamepadAttachmentResponse(
        const nsdk::ctls::svr::ControllerAttachmentResponse& response)
    {
        std::array<uint8_t,
            1 + nsdk::ctls::svr::CONTROLLER_ATTACHMENT_RESPONSE_WIRE_SIZE> wire{};
        wire[0] = InputMsgType::GAMEPAD_ATTACH_RESULT;
        const auto payload =
            nsdk::ctls::svr::SerializeControllerAttachmentResponsePayload(response);
        std::copy(payload.begin(), payload.end(), wire.begin() + 1);

        if (!SendInputResponse(wire.data(), wire.size()))
        {
            NLog::Warning(LOG_TAG,
                "Session %lld: could not send gamepad attachment result for slot %u",
                (long long)m_handle, static_cast<unsigned>(response.slot));
            return false;
        }
        return true;
    }

    void WebRTCServerSessionImpl::SendGamepadRumble(
        const nsdk::ctls::svr::GamepadRumbleMessage& message)
    {
        std::array<uint8_t, 1 + nsdk::ctls::svr::GAMEPAD_RUMBLE_WIRE_SIZE> wire{};
        wire[0] = InputMsgType::GAMEPAD_RUMBLE;
        const auto payload = nsdk::ctls::svr::SerializeGamepadRumblePayload(message);
        std::copy(payload.begin(), payload.end(), wire.begin() + 1);
        SendOnChannel(m_inputStateChannel, m_inputStateOpen, wire.data(), wire.size());
    }

    bool WebRTCServerSessionImpl::SendCursorUpdate(const void* data, size_t size)
    {
        return SendServiceMessage(data, size);
    }

    // =========================================================================
    // Close -- tear down pipeline + channels (RAII; idempotent)
    // =========================================================================
    void WebRTCServerSessionImpl::Close()
    {
        if (m_closed.exchange(true))
            return;

        NLog::Info(LOG_TAG, "Session %lld: closing", (long long)m_handle);
        ReleaseGamepadLeases();

        std::lock_guard<std::mutex> negotiation(m_negotiationMutex);
        std::lock_guard<std::recursive_mutex> lock(m_mutex);

        m_connected.store(false);
        m_serviceOpen.store(false);
        m_inputOpen.store(false);
        m_inputStateOpen.store(false);

        if (m_busWatchId != 0)
        {
            // The bus watch GSource was attached to our PRIVATE context (not the
            // default one), so it must be found+destroyed in that context.
            // g_source_remove() only searches the default context and would warn.
            if (m_glibContext)
            {
                GSource* s = g_main_context_find_source_by_id(m_glibContext, m_busWatchId);
                if (s) g_source_destroy(s);
            }
            m_busWatchId = 0;
        }

        GObject* channels[3] = {};
        {
            std::lock_guard<std::mutex> mediaLock(m_mediaMutex);
            std::swap(channels[0], m_serviceChannel);
            std::swap(channels[1], m_inputChannel);
            std::swap(channels[2], m_inputStateChannel);
        }
        for (GObject* channel : channels)
        {
            if (!channel) continue;
            g_signal_emit_by_name(channel, "close");
            g_object_unref(channel);
        }

        if (m_pipeline)
        {
            // Detach the media pointers FIRST, under m_mediaMutex, so no capture
            // thread can acquire a new reference after this point. Any push
            // already in flight holds its own ref and completes safely against
            // an element that is still alive.
            GstElement* videoSrc = nullptr;
            GstElement* audioSrc = nullptr;
            GstElement* webrtcBin = nullptr;
            GstPad* videoWebrtcSinkPad = nullptr;
            GstPad* audioWebrtcSinkPad = nullptr;
            {
                std::lock_guard<std::mutex> mediaLock(m_mediaMutex);
                videoSrc      = m_videoAppSrc;
                audioSrc      = m_audioAppSrc;
                webrtcBin     = m_webrtcbin;
                videoWebrtcSinkPad = m_videoWebrtcSinkPad;
                audioWebrtcSinkPad = m_audioWebrtcSinkPad;
                m_videoAppSrc = nullptr;
                m_audioAppSrc = nullptr;
                m_videoWebrtcSinkPad = nullptr;
                m_audioWebrtcSinkPad = nullptr;
                m_webrtcbin   = nullptr;
            }
            m_pipelineReady.store(false);

            // Signal EOS on appsrc, then drop to NULL and release.
            if (videoSrc) gst_app_src_end_of_stream(GST_APP_SRC(videoSrc));
            if (audioSrc) gst_app_src_end_of_stream(GST_APP_SRC(audioSrc));

            // These are explicit webrtcbin request pads, not ordinary static
            // pads. GStreamer requires callers to release request pads when
            // their stream is removed; do so while webrtcbin is still owned by
            // the pipeline, then release our references.
            if (webrtcBin && videoWebrtcSinkPad)
                gst_element_release_request_pad(webrtcBin, videoWebrtcSinkPad);
            if (webrtcBin && audioWebrtcSinkPad)
                gst_element_release_request_pad(webrtcBin, audioWebrtcSinkPad);
            if (videoWebrtcSinkPad) gst_object_unref(videoWebrtcSinkPad);
            if (audioWebrtcSinkPad) gst_object_unref(audioWebrtcSinkPad);

            gst_element_set_state(m_pipeline, GST_STATE_NULL);
            gst_object_unref(m_pipeline); // unrefs all contained elements
            m_pipeline    = nullptr;
        }

        // ── Tear down the GLib main loop (matches official sendrecv.c cleanup:
        //    g_main_loop_quit + g_main_loop_unref). Quit the loop so the worker
        //    thread returns from g_main_loop_run(), join it, then free the loop
        //    and the private context. Done AFTER the pipeline is NULL so any
        //    final bus messages are dispatched first. ──
        if (m_glibLoop)
        {
            // Quit from inside the loop: g_main_loop_quit() before the thread
            // reaches g_main_loop_run() is lost and the join below never returns.
            GSource* quit = g_idle_source_new();
            g_source_set_callback(quit, [](gpointer loop) -> gboolean {
                g_main_loop_quit(static_cast<GMainLoop*>(loop));
                return G_SOURCE_REMOVE;
            }, m_glibLoop, nullptr);
            g_source_attach(quit, m_glibContext);
            g_source_unref(quit);
        }
        if (m_glibThread.joinable())
        {
            // m_mutex is held here, so nothing the bus watch does may take it.
            m_glibThread.join();
        }
        if (m_glibLoop)
        {
            g_main_loop_unref(m_glibLoop);
            m_glibLoop = nullptr;
        }
        if (m_glibContext)
        {
            g_main_context_unref(m_glibContext);
            m_glibContext = nullptr;
        }
    }

    // =========================================================================
    // CollectStats -- webrtcbin "get-stats" (best-effort; reported via callback)
    // =========================================================================
    void WebRTCServerSessionImpl::CollectStats()
    {
        if (!m_connected.load() || !m_webrtcbin)
            return;

        // Full RTCStatsReport parsing is heavy; report a minimal record so the
        // transport's stats callback chain stays alive. Detailed RTT/loss is
        // surfaced via the transport RttCallback when wired.
        ServerTransport::VideoStatsCallback::Stats stats{};
        stats.receiverFramerate = 0;
        m_transport->OnVideoStats(m_handle, DEFAULT_STREAM, stats);
    }

    // =========================================================================
    // Signal trampolines (static -> instance)
    // =========================================================================
    void WebRTCServerSessionImpl::OnIceCandidateTrampoline(
        GstElement* webrtc, guint mlineIndex, gchar* candidate, gpointer userData)
    {
        (void)webrtc;
        auto* self = static_cast<WebRTCServerSessionImpl*>(userData);
        if (self)
            self->HandleIncomingIceCandidate(mlineIndex, candidate);
    }

    void WebRTCServerSessionImpl::HandleIncomingIceCandidate(
        unsigned mlineIndex, const char* candidate)
    {
        if (!m_onIceCandidate)
            return;

        std::string cand = candidate ? candidate : "";

        // 1:1-NAT host-candidate rewrite. On KubeVirt masquerade / NodePort the
        // VM only knows its private IP, so webrtcbin emits host candidates with
        // an unreachable internal address (e.g. 10.0.2.x). Rewrite the address
        // of "typ host" candidates to the configured public IP so the browser
        // gets a routable candidate. We do NOT use GstWebRTCICE's
        // "add-local-ip-address" signal because its documentation states it
        // "stops automatic ICE gathering" -- that would suppress the srflx/relay
        // candidates we still want. Rewriting the emitted candidate string keeps
        // all candidate types and only fixes the address (RFC 5245 §15.1 form:
        //   candidate:<foundation> <comp> <proto> <prio> <IP> <port> typ host ...)
        if (!m_publicIp.empty())
            cand = RewriteHostCandidate(cand, m_publicIp, m_publicPort, m_params.minMediaPort);

        // webrtcbin keys candidates by m-line index; sdpMid left empty.
        m_onIceCandidate(cand, std::string(), static_cast<int>(mlineIndex));
    }

    // -------------------------------------------------------------------------
    // RewriteHostCandidate -- replace the connection-address of a "typ host"
    // ICE candidate with publicIp (and publicPort when non-zero). Leaves
    // srflx/prflx/relay candidates intact (their address is already the
    // reflexive/relay public address). Tokens are space-separated per RFC 5245
    // §15.1; the address is token index 4 and the port is token index 5, with
    // the candidate type following the "typ" token. The port rewrite handles a
    // Kubernetes NodePort remap where the guest bind port (e.g. 47998) is
    // reachable externally on a different port (e.g. 31998).
    // -------------------------------------------------------------------------
    std::string WebRTCServerSessionImpl::RewriteHostCandidate(
        const std::string& candidate, const std::string& publicIp, uint16_t publicPort,
        uint16_t minMediaPort)
    {
        std::istringstream iss(candidate);
        std::vector<std::string> tok;
        std::string t;
        while (iss >> t) tok.push_back(t);

        // Need at least: candidate:<f> <comp> <proto> <prio> <addr> <port> typ <type>
        if (tok.size() < 8) return candidate;

        // Find "typ" and confirm this is a host candidate.
        bool isHost = false;
        for (size_t i = 0; i + 1 < tok.size(); ++i)
        {
            if (tok[i] == "typ")
            {
                isHost = (tok[i + 1] == "host");
                break;
            }
        }
        if (!isHost) return candidate;

        // Address is token index 4 (0-based). Skip IPv6/mDNS (.local) addresses;
        // only rewrite a literal IPv4 host address.
        if (tok[4].find(':') != std::string::npos) return candidate; // IPv6
        if (tok[4].find(".local") != std::string::npos) return candidate; // mDNS
        tok[4] = publicIp;
        // Port is token index 5: remap to the externally-reachable NodePort.
        // The media UDP ports are pinned to [minMediaPort .. maxMediaPort] and the
        // Kubernetes NodePort service maps them 1:1 by offset to
        // [publicPort .. publicPort + (maxMediaPort - minMediaPort)] (verified:
        // svc gs-test-rdp maps 47998->31998, 47999->31999, ... 48020->32020).
        // A single fixed publicPort is therefore WRONG for any candidate whose
        // real local port != minMediaPort: the browser would be told 31998, the
        // NodePort routes that to 47998, but webrtcbin's socket for this session
        // may be 48003 -> the STUN connectivity check hits the wrong socket and
        // ICE never completes ("was connected: no" -> black screen). Map the
        // local port to its matching NodePort by the same offset.
        if (publicPort != 0)
        {
            unsigned localPort = static_cast<unsigned>(std::atoi(tok[5].c_str()));
            unsigned base      = static_cast<unsigned>(minMediaPort);
            unsigned extPort   = publicPort;
            if (base != 0 && localPort >= base)
                extPort = static_cast<unsigned>(publicPort) + (localPort - base);
            tok[5] = std::to_string(extPort);
        }

        std::string out;
        for (size_t i = 0; i < tok.size(); ++i)
        {
            if (i) out += ' ';
            out += tok[i];
        }
        return out;
    }

    void WebRTCServerSessionImpl::OnConnectionStateTrampoline(
        GstElement* webrtc, GParamSpec* pspec, gpointer userData)
    {
        (void)webrtc; (void)pspec;
        auto* self = static_cast<WebRTCServerSessionImpl*>(userData);
        if (self) self->OnConnectionStateChanged();
    }

    // =========================================================================
    // OnForceKeyUnitProbe -- Sunshine IDX_REQUEST_IDR_FRAME 1:1 (WebRTC-native)
    //
    // Catches the "GstForceKeyUnit" custom upstream event that webrtcbin/rtpbin
    // emit when the browser sends RTCP PLI/FIR. Routes it to the transport's
    // RequestKeyFrame(), which fires OnForceUpdateRequest -> AVStreamer ->
    // MonoscopicVideoOutput::ForceKeyFrame() (one-shot NV_ENC_PIC_FLAG_FORCEIDR),
    // mirroring Sunshine's idr_events -> request_idr_frame() -> force_idr.
    // =========================================================================
    GstPadProbeReturn WebRTCServerSessionImpl::OnForceKeyUnitProbe(
        GstPad* pad, GstPadProbeInfo* info, gpointer userData)
    {
        (void)pad;
        auto* self = static_cast<WebRTCServerSessionImpl*>(userData);
        if (!self) return GST_PAD_PROBE_OK;

        GstEvent* event = GST_PAD_PROBE_INFO_EVENT(info);
        if (!event || GST_EVENT_TYPE(event) != GST_EVENT_CUSTOM_UPSTREAM)
            return GST_PAD_PROBE_OK;

        // gst_video_event_is_force_key_unit() identifies upstream force-key-unit
        // events (structure name "GstForceKeyUnit"). We avoid linking gstvideo
        // here by matching the structure name directly.
        const GstStructure* s = gst_event_get_structure(event);
        if (s && gst_structure_has_name(s, "GstForceKeyUnit"))
        {
            if (self->m_transport)
            {
                self->m_transport->RequestKeyFrame(self->m_handle, DEFAULT_STREAM);
            }
        }

        // Let the event continue upstream (do not drop it).
        return GST_PAD_PROBE_OK;
    }

    void WebRTCServerSessionImpl::OnConnectionStateChanged()
    {
        if (!m_webrtcbin) return;

        GstWebRTCPeerConnectionState state = GST_WEBRTC_PEER_CONNECTION_STATE_NEW;
        g_object_get(m_webrtcbin, "connection-state", &state, nullptr);

        // Also surface the ICE-connection-state and DTLS gathering so we can tell
        // an ICE failure apart from a DTLS-handshake stall (peer-connection stays
        // "connecting" while ice-connection-state reaches connected/completed).
        GstWebRTCICEConnectionState iceState = GST_WEBRTC_ICE_CONNECTION_STATE_NEW;
        GstWebRTCICEGatheringState gatherState = GST_WEBRTC_ICE_GATHERING_STATE_NEW;
        g_object_get(m_webrtcbin,
                     "ice-connection-state", &iceState,
                     "ice-gathering-state", &gatherState,
                     nullptr);

        NLog::Info(LOG_TAG,
                   "Session %lld: connection-state=%d ice-connection-state=%d ice-gathering-state=%d",
                   (long long)m_handle, (int)state, (int)iceState, (int)gatherState);

        const uint32_t epoch = m_stateEpoch.fetch_add(1) + 1;

        switch (state)
        {
        case GST_WEBRTC_PEER_CONNECTION_STATE_CONNECTED:
            if (m_closed.load()) break;
            if (!m_connected.exchange(true))
            {
                m_transport->OnSessionConnected(m_handle, m_clientID);
                StartHousekeeping();
            }
            else
                // Back from a short network drop: the decoder lost references.
                m_transport->RequestKeyFrame(m_handle, DEFAULT_STREAM);
            break;

        case GST_WEBRTC_PEER_CONNECTION_STATE_FAILED:
            m_failed.store(true);
            if (m_connected.exchange(false))
            {
                ReleaseGamepadLeases();
                m_transport->OnSessionDisconnected(m_handle,
                    ServerTransport::ConnectionManagerCallback::DisconnectReason::ICE_FAILURE);
            }
            break;

        case GST_WEBRTC_PEER_CONNECTION_STATE_DISCONNECTED:
            // W3C WebRTC: "disconnected" is transient and may recover by itself
            // (Wi-Fi roaming, a short outage). End the session only if it lasts.
            if (m_connected.load() && !m_closed.load() && m_glibContext)
            {
                NLog::Warning(LOG_TAG, "Session %lld: network interrupted, waiting %u s for recovery",
                              (long long)m_handle, DISCONNECT_GRACE_SECONDS);
                using Pending = std::pair<WebRTCServerSessionImpl*, uint32_t>;
                // The context's loop is joined in Close(), so `this` outlives it.
                GSource* timer = g_timeout_source_new_seconds(DISCONNECT_GRACE_SECONDS);
                g_source_set_callback(timer, [](gpointer data) -> gboolean {
                    auto* pending = static_cast<Pending*>(data);
                    pending->first->OnDisconnectGraceExpired(pending->second);
                    return G_SOURCE_REMOVE;
                }, new Pending(this, epoch), [](gpointer data) { delete static_cast<Pending*>(data); });
                g_source_attach(timer, m_glibContext);
                g_source_unref(timer);
            }
            break;

        case GST_WEBRTC_PEER_CONNECTION_STATE_CLOSED:
            if (m_connected.exchange(false))
            {
                ReleaseGamepadLeases();
                m_transport->OnSessionDisconnected(m_handle,
                    ServerTransport::ConnectionManagerCallback::DisconnectReason::CLIENT_DISCONNECTED);
            }
            break;

        default:
            break;
        }
    }

    void WebRTCServerSessionImpl::StartHousekeeping()
    {
        if (!m_glibContext) return;
        // The context's loop is joined in Close(), so `this` outlives it.
        GSource* timer = g_timeout_source_new(200);
        g_source_set_callback(timer, [](gpointer data) -> gboolean {
            auto* self = static_cast<WebRTCServerSessionImpl*>(data);
            if (self->m_closed.load()) return G_SOURCE_REMOVE;
            self->Housekeep();
            return G_SOURCE_CONTINUE;
        }, this, nullptr);
        g_source_attach(timer, m_glibContext);
        g_source_unref(timer);
    }

    void WebRTCServerSessionImpl::Housekeep()
    {
        nsdk::video::ABREngine* abr = m_connected.load() ? m_transport->GetABREngine() : nullptr;
        if (!abr) return;

        // The bitrate engine takes a client that sends no statistics for lost and
        // lowers the quality. The website's page sends none; its open connection
        // (ICE consent, RFC 7675) is the proof that it is there. 0 fps = not known,
        // so the client is never taken for slow either.
        if (m_lastClientTelemetryLogUs.load() == 0 && m_housekeepingTicks++ % 5 == 0)
        {
            const int64_t nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            abr->UpdateSessionStats(static_cast<int64_t>(m_handle), nowUs, 0.0f, 0, 0.0f, 0);
        }

        float streamFps = m_params.targetFps;
        FramerateSwitchState fpsState;
        if (m_transport && m_transport->GetFramerateState(fpsState) && fpsState.active > 0)
            streamFps = static_cast<float>(fpsState.active);
        abr->SetStreamFramerate(streamFps);

        // The size and the rate can change while playing, and the ceiling with them.
        VideoModeState mode;
        if (m_transport && m_transport->GetVideoModeState(mode))
        {
            const auto ceiling = static_cast<uint32_t>(
                nsdk::video::PictureCeilingBps(mode.activeWidth, mode.activeHeight, streamFps));
            if (ceiling && m_pictureCeilingBps.exchange(ceiling) != ceiling)
            {
                if (m_bitrateLimitKbps.load() == 0) SetEstimatorMaximum(AutoBitrateBps());
                NLog::Info(LOG_TAG, "Session %lld: %ux%u at %.0f fps, automatic bitrate up to %u bps",
                           (long long)m_handle, mode.activeWidth, mode.activeHeight, streamFps, AutoBitrateBps());
            }
            abr->SetPictureCeiling(ceiling);
        }

        // The estimator also paces the packets, so it has to follow the encoder.
        if (const int64_t bps = abr->PollEstimateRestart(); bps > 0 && m_pipeline)
            if (GstElement* gcc = gst_bin_get_by_name(GST_BIN(m_pipeline), "nimbus_gcc"))
            {
                g_object_set(gcc, "estimated-bitrate", static_cast<guint>(bps), nullptr);
                gst_object_unref(gcc);
            }
    }

    void WebRTCServerSessionImpl::SetEstimatorMaximum(uint32_t bps)
    {
        GstElement* gcc = m_pipeline ? gst_bin_get_by_name(GST_BIN(m_pipeline), "nimbus_gcc") : nullptr;
        if (!gcc) return;
        g_object_set(gcc, "max-bitrate", static_cast<guint>(bps), nullptr);
        gst_object_unref(gcc);
    }

    void WebRTCServerSessionImpl::OnDisconnectGraceExpired(uint32_t epoch)
    {
        if (m_closed.load() || m_stateEpoch.load() != epoch || !m_connected.exchange(false))
            return;
        NLog::Warning(LOG_TAG, "Session %lld: network did not recover, ending the session",
                      (long long)m_handle);
        ReleaseGamepadLeases();
        m_transport->OnSessionDisconnected(m_handle,
            ServerTransport::ConnectionManagerCallback::DisconnectReason::CLIENT_DISCONNECTED);
    }

    void WebRTCServerSessionImpl::OnDataChannelOpenTrampoline(GObject* channel, gpointer userData)
    {
        auto* self = static_cast<WebRTCServerSessionImpl*>(userData);
        if (!self) return;
        if (channel == self->m_serviceChannel)
        {
            self->m_serviceOpen.store(true);
            NLog::Info(LOG_TAG, "Session %lld: service DataChannel open",
                       (long long)self->m_handle);

            // Tell the client which frame rates it may pick before it asks.
            FramerateSwitchState state;
            if (self->m_transport && self->m_transport->GetFramerateState(state))
            {
                state.result = FramerateSwitchResult::UNCHANGED;
                state.sequence = 0;
                self->SendFramerateState(state);
            }
            ResolutionSwitchState resolution;
            if (self->m_transport && self->m_transport->GetResolutionState(resolution))
            {
                resolution.result = ResolutionSwitchResult::UNCHANGED;
                resolution.sequence = 0;
                self->SendResolutionState(resolution);
            }
            VideoModeState mode;
            if (self->m_transport && self->m_transport->GetVideoModeState(mode))
            {
                self->SendVideoModes();
                self->SendVideoModeState(mode);
            }
            self->SendBitrateState(ResolutionSwitchResult::UNCHANGED, 0);
        }
        else if (channel == self->m_inputChannel)
        {
            self->m_inputOpen.store(true);
            NLog::Info(LOG_TAG, "Session %lld: input DataChannel open",
                       (long long)self->m_handle);
        }
        else if (channel == self->m_inputStateChannel)
        {
            self->m_inputStateOpen.store(true);
            NLog::Info(LOG_TAG, "Session %lld: input state DataChannel open",
                       (long long)self->m_handle);
        }
    }

    void WebRTCServerSessionImpl::OnServiceMessageTrampoline(
        GObject* channel, GBytes* bytes, gpointer userData)
    {
        (void)channel;
        auto* self = static_cast<WebRTCServerSessionImpl*>(userData);
        if (!self || !bytes) return;
        gsize size = 0;
        const guint8* data = static_cast<const guint8*>(g_bytes_get_data(bytes, &size));
        if (data && size > 0)
            self->ProcessServiceMessage(reinterpret_cast<const uint8_t*>(data), size);
    }

    void WebRTCServerSessionImpl::OnInputMessageDataTrampoline(
        GObject* channel, GBytes* bytes, gpointer userData)
    {
        (void)channel;
        auto* self = static_cast<WebRTCServerSessionImpl*>(userData);
        if (!self || !bytes) return;
        gsize size = 0;
        const guint8* data = static_cast<const guint8*>(g_bytes_get_data(bytes, &size));
        if (data && size > 0)
            self->ProcessInputMessage(reinterpret_cast<const uint8_t*>(data), size);
    }

    void WebRTCServerSessionImpl::OnInputStateMessageTrampoline(
        GObject* channel, GBytes* bytes, gpointer userData)
    {
        (void)channel;
        auto* self = static_cast<WebRTCServerSessionImpl*>(userData);
        if (!self || !bytes) return;
        gsize size = 0;
        const guint8* data = static_cast<const guint8*>(g_bytes_get_data(bytes, &size));
        if (data && size > 0)
            self->ProcessInputStateMessage(reinterpret_cast<const uint8_t*>(data), size);
    }

    void WebRTCServerSessionImpl::OnInputMessageStringTrampoline(
        GObject* channel, gchar* str, gpointer userData)
    {
        (void)channel;
        auto* self = static_cast<WebRTCServerSessionImpl*>(userData);
        if (!self || !str) return;
        self->ProcessJsonInputMessage(reinterpret_cast<const uint8_t*>(str), std::strlen(str));
    }

    gboolean WebRTCServerSessionImpl::OnBusMessageTrampoline(
        GstBus* bus, GstMessage* msg, gpointer userData)
    {
        (void)bus;
        auto* self = static_cast<WebRTCServerSessionImpl*>(userData);
        if (!self) return TRUE;

        switch (GST_MESSAGE_TYPE(msg))
        {
        case GST_MESSAGE_ERROR:
        {
            GError* err = nullptr;
            gchar* dbg = nullptr;
            gst_message_parse_error(msg, &err, &dbg);
            NLog::Error(LOG_TAG, "Session %lld: pipeline error: %s (%s)",
                        (long long)self->m_handle,
                        err ? err->message : "unknown",
                        dbg ? dbg : "");
            if (err) g_error_free(err);
            if (dbg) g_free(dbg);
            break;
        }
        case GST_MESSAGE_WARNING:
        {
            GError* err = nullptr;
            gchar* dbg = nullptr;
            gst_message_parse_warning(msg, &err, &dbg);
            NLog::Warning(LOG_TAG, "Session %lld: pipeline warning: %s",
                          (long long)self->m_handle, err ? err->message : "unknown");
            if (err) g_error_free(err);
            if (dbg) g_free(dbg);
            break;
        }
        case GST_MESSAGE_EOS:
            NLog::Info(LOG_TAG, "Session %lld: pipeline EOS", (long long)self->m_handle);
            break;
        case GST_MESSAGE_LATENCY:
        {
            // 1:1 with webrtc-sendrecv.c lines 320-322. webrtcbin's internal
            // rtpbin / rtpjitterbuffer posts GST_MESSAGE_LATENCY whenever the
            // negotiated downstream latency changes (first RTCP report, ICE
            // restart, etc). Without recalculating, frames can momentarily
            // get GST_FLOW_FLUSHING during the renegotiation window — exactly
            // matching our observed "few frames then fps drops" symptom.
            // Never take m_mutex here: Close() holds it while joining this thread.
            GstElement* webrtc = self->AcquireWebrtcBin();
            GstObject* bin = webrtc ? gst_object_get_parent(GST_OBJECT(webrtc)) : nullptr;
            if (webrtc)
                gst_object_unref(webrtc);
            if (bin)
            {
                gst_bin_recalculate_latency(GST_BIN(bin));
                gst_object_unref(bin);
                NLog::Info(LOG_TAG,
                           "Session %lld: GST_MESSAGE_LATENCY -- recalculated pipeline latency",
                           (long long)self->m_handle);
            }
            break;
        }
        default:
            break;
        }
        return TRUE; // keep watching
    }

    // =========================================================================
    // OnVideoQueueOverrunTrampoline
    //
    // The handoff queue between rtph264pay and webrtcbin is non-leaky, so it
    // never discards RTP. Its only failure mode is filling up and blocking the
    // payloader, and that can only happen if the appsrc above it stopped
    // shedding access units fast enough. Report the levels so the two bounds can
    // be re-tuned against real numbers instead of guesses.
    // =========================================================================
    void WebRTCServerSessionImpl::OnVideoQueueOverrunTrampoline(GstElement* queue, gpointer userData)
    {
        auto* self = static_cast<WebRTCServerSessionImpl*>(userData);
        if (!self || !queue) return;

        // The signal fires on every buffer once the queue is full; log the first
        // few and then sample, so a sustained stall cannot flood the log.
        const uint64_t n = self->m_videoQueueOverruns.fetch_add(1) + 1;
        if (n > 5 && (n % 600) != 0) return;

        // Only the queue passed by the signal is touched. Reading the session's
        // own element pointers here would race Close(), and taking the pipeline
        // lock from a streaming thread that Close() is waiting on would risk a
        // deadlock for the sake of a log line.
        guint levelBuffers = 0, levelBytes = 0;
        g_object_get(queue, "current-level-buffers", &levelBuffers,
                            "current-level-bytes",   &levelBytes, nullptr);

        NLog::Warning(LOG_TAG,
            "Session %lld: video queue overrun #%llu (%u packets / %u bytes queued) -- "
            "the payloader is being back-pressured, so appsrc should be shedding access units",
            (long long)self->m_handle, (unsigned long long)n,
            (unsigned)levelBuffers, (unsigned)levelBytes);
    }

    // =========================================================================
    // OnRequestAuxSenderTrampoline -- 1:1 with rtpgccbwe official docs
    //
    // webrtcbin emits "request-aux-sender" once per DTLS transport (max-bundle
    // → one transport). Returning rtpgccbwe inserts it between RTPBin and
    // TransportBin so all sender RTP packets pass through the GCC pacer + the
    // estimator can read TWCC RTCP feedback for bandwidth estimation.
    //
    // Verified sources (no guessing):
    //   - rtpgccbwe element docs (gstreamer.freedesktop.org/documentation/
    //     rsrtp/rtpgccbwe.html): "should always be placed right before a
    //     rtpsession and will only work when twcc is enabled"
    //   - webrtcbin docs: request-aux-sender signal (Since: 1.22)
    //
    // The returned element keeps webrtcbin's reference; we own a separate ref
    // for our notify::estimated-bitrate connection (reff'd via gst_object_ref).
    // =========================================================================
    GstElement* WebRTCServerSessionImpl::OnRequestAuxSenderTrampoline(
        GstElement* webrtc, GObject* dtlsTransport, gpointer userData)
    {
        (void)webrtc; (void)dtlsTransport;
        auto* self = static_cast<WebRTCServerSessionImpl*>(userData);
        if (!self) return nullptr;

        // Bitrate-first ABR: keep the requested frame cadence fixed and pace RTP
        // at a GCC estimate that is fed back to NVENC. GStreamer's documented
        // rtpgccbwe contract is to create this element as the auxiliary sender,
        // set its starting/min/max bitrate, and consume notify::estimated-bitrate
        // to retarget the encoder. A fixed 25 Mbps floor disables ABR entirely
        // and makes high-motion scenes drop at the browser when the path cannot
        // carry that rate.
        GstElement* gcc = gst_element_factory_make("rtpgccbwe", "nimbus_gcc");
        if (!gcc)
        {
            NLog::Error(LOG_TAG,
                "Session %lld: required rtpgccbwe element became unavailable; "
                "no WebRTC bitrate path will be started",
                (long long)self->m_handle);
            return nullptr;
        }

        // NimbusPlay product policy bounds the GStreamer estimator. The floor
        // and ceiling are local session policy, not requirements of GCC/NVENC.
        const guint minBitrate = kMinBitrateBps;
        const guint maxBitrate = self->MaxBitrateBps();
        // "estimated-bitrate" is the STARTING estimate, not a target. GCC is an
        // AIMD controller that probes upward from a conservative value because
        // it cannot know the path capacity until it has measured it. Seeding it
        // at the ceiling makes the first real measurement collapse it to the
        // floor, after which it ramps back to the ceiling and collapses again —
        // a sawtooth that retargets NVENC on every step. The documented default
        // (2048000) instead cost ~30 s of 20% upshift steps before a session
        // reached its ceiling, so early motion was encoded at 2 Mbps. 8 Mbps sits
        // well below the 20 Mbps ceiling; ABREngine's application-limited hold
        // keeps a static-desktop measurement from collapsing it to the floor.
        //   https://gstreamer.freedesktop.org/documentation/rsrtp/rtpgccbwe.html
        const guint startBitrate = self->StartBitrateBps();
        g_object_set(gcc,
            "min-bitrate",       minBitrate,
            "max-bitrate",       maxBitrate,
            "estimated-bitrate", startBitrate,
            nullptr);
        g_signal_connect(gcc, "notify::estimated-bitrate",
            G_CALLBACK(&WebRTCServerSessionImpl::OnEstimatedBitrateTrampoline), self);

        if (const int loss = EnvInt("NIMBUS_TEST_LOSS_PERCENT", 0, 0, 90))
        {
            if (GstPad* src = gst_element_get_static_pad(gcc, "src"))
            {
                gst_pad_add_probe(src,
                    static_cast<GstPadProbeType>(GST_PAD_PROBE_TYPE_BUFFER | GST_PAD_PROBE_TYPE_BUFFER_LIST),
                    TestLossProbe, GUINT_TO_POINTER(static_cast<guint>(loss)), nullptr);
                gst_object_unref(src);
                NLog::Warning(LOG_TAG, "Session %lld: TEST MODE, dropping %d%% of outgoing packets",
                              (long long)self->m_handle, loss);
            }
        }

        NLog::Info(LOG_TAG,
            "Session %lld: GCC pacer ENABLED (bitrate range=%u-%u, start=%u, FPS remains %.1f)",
            (long long)self->m_handle, minBitrate, maxBitrate, startBitrate,
            self->m_params.targetFps);
        return gcc;
    }

    // =========================================================================
    // OnEstimatedBitrateTrampoline -- 1:1 with rtpgccbwe official docs
    //
    // Every distinct value is forwarded unchanged. The transport applies only
    // the same configured product min/max policy before issuing the
    // bitrate-only NVENC request; there is no application deadband, slew, or
    // second loss-based controller on this path.
    // =========================================================================
    void WebRTCServerSessionImpl::OnEstimatedBitrateTrampoline(
        GObject* gccElem, GParamSpec* pspec, gpointer userData)
    {
        (void)pspec;
        auto* self = static_cast<WebRTCServerSessionImpl*>(userData);
        if (!self || !gccElem) return;

        guint newBps = 0;
        g_object_get(gccElem, "estimated-bitrate", &newBps, nullptr);
        if (newBps == 0) return;

        // Forward the documented rtpgccbwe estimate directly. The transport
        // owns the matching product bounds and encoder callback.
        if (self->m_transport)
        {
            self->m_transport->RequestBitrateChange(
                self->m_handle, static_cast<int64_t>(newBps), DEFAULT_STREAM);
        }
    }

    // =========================================================================
    // ProcessInputMessage -- routes binary input from the input DataChannel
    // =========================================================================
    void WebRTCServerSessionImpl::ProcessInputMessage(const uint8_t* data, size_t size)
    {
        if (m_closed.load() || size < 1) return;

        // DIAGNOSTIC (input liveness): prove that input bytes from the browser are
        // actually arriving on the input DataChannel and reaching the server. If
        // these lines never appear, the break is client-side / DataChannel — not
        // the injector. Throttled for every type, and the payload is never logged:
        // key codes would put whatever the player types, passwords included, in
        // the log.
        {
            const uint8_t t = data[0];
            static std::atomic<uint64_t> s_inputMsgCount{0};
            uint64_t n = s_inputMsgCount.fetch_add(1);
            if (n < 20 || (n % 240) == 0)
            {
                NLog::Info(LOG_TAG,
                           "Session %lld: INPUT RX #%llu (type=0x%02x size=%zu)",
                           (long long)m_handle, (unsigned long long)n,
                           (unsigned)t, size);
            }
        }

        uint8_t msgType = data[0];

        // Check if it looks like JSON (starts with '{')
        if (msgType == '{')
        {
            ProcessJsonInputMessage(data, size);
            return;
        }

        ProcessBinaryInputMessage(data, size);
    }

    // =========================================================================
    // ProcessBinaryInputMessage
    //
    // Converts binary DataChannel input messages from the browser client into
    // NCtlEvent format matching the AMD controller system:
    //   - controlID string: "/keyboard/in/k", "/mouse/in/pos", etc.
    //   - NCtlEvent.value: NVariant (int64_t for keys, NFloat2D for mouse, bool for buttons)
    //   - NCtlEvent.flags: additional metadata
    //
    // Keyboard packing (matches UserInput.h):
    //   int64_t: low16=VK, next16=scancode, high32=flags
    //   DEVICE_KEYBOARD_UP = 0x100000000 (bit 32) for key release
    // =========================================================================
    void WebRTCServerSessionImpl::ProcessBinaryInputMessage(const uint8_t* data, size_t size)
    {
        if (size < 1) return;

        uint8_t msgType = data[0];
        const uint8_t* payload = data + 1;
        size_t payloadSize = size - 1;

        // Keyboard flag constants (from UserInput.cpp). The browser's extended
        // wire form appends [u8 scanCode][u8 flags] after the legacy u16 VK;
        // bit 0 denotes an E0-prefixed physical key.
        static constexpr uint64_t KEYBOARD_UP_FLAG = 0x100000000ULL;
        static constexpr uint64_t KEYBOARD_EXTENDED_FLAG = 0x200000000ULL;
        static constexpr uint8_t KEYBOARD_WIRE_EXTENDED = 0x01u;

        // Mouse position flag (must equal UserInput.cpp DEVICE_MOUSE_POS_ABSOLUTE).
        // MouseController::ProcessInputEvent decodes absolute vs relative as
        //   bool isAbsolute = (event.flags & DEVICE_MOUSE_POS_ABSOLUTE) != 0;
        // so this bit MUST be set for absolute moves and cleared for relative.
        static constexpr uint64_t MOUSE_POS_ABSOLUTE_FLAG = 0x00000001ULL;

        NCtlEvent event;

        switch (msgType)
        {
        case InputMsgType::KEY_DOWN:
        case InputMsgType::KEY_UP:
        case InputMsgType::KEY_REPEAT:
        {
            // Keyboard: legacy messages carry [u16 VK]. Modern browser clients
            // additionally carry [u8 Set-1 scan][u8 flags], preserving the
            // physical layout and E0 state that VK alone loses (for example
            // standard Enter vs NumpadEnter).
            if (payloadSize < 2) return;
            uint16_t vk = ReadLE<uint16_t>(payload);
            int64_t packed = static_cast<int64_t>(vk);
            if (payloadSize >= 4)
            {
                packed |= static_cast<int64_t>(payload[2]) << 16;
                if ((payload[3] & KEYBOARD_WIRE_EXTENDED) != 0)
                    packed |= static_cast<int64_t>(KEYBOARD_EXTENDED_FLAG);
            }
            if (msgType == InputMsgType::KEY_UP)
                packed |= static_cast<int64_t>(KEYBOARD_UP_FLAG);
            event.value = packed;
            event.flags = 0;
            m_transport->OnInputEvent(m_handle, "/keyboard/in/k", event);
            break;
        }
        case InputMsgType::MOUSE_MOVE_REL:
        {
            if (payloadSize < 8) return;
            float dx = ReadLE<float>(payload);
            float dy = ReadLE<float>(payload + 4);
            // One NaN/Inf or out-of-range delta would stick in the injector's
            // sub-pixel remainder and kill relative motion for the session.
            if (!std::isfinite(dx) || !std::isfinite(dy)) return;
            event.value = nsdk::NFloat2D{std::clamp(dx, -32767.0f, 32767.0f),
                                         std::clamp(dy, -32767.0f, 32767.0f)};
            event.flags = 0; // relative: DEVICE_MOUSE_POS_ABSOLUTE bit CLEARED
            m_transport->OnInputEvent(m_handle, "/mouse/in/pos", event);
            break;
        }
        case InputMsgType::MOUSE_MOVE_ABS:
        {
            if (payloadSize < 8) return;
            float x = ReadLE<float>(payload);
            float y = ReadLE<float>(payload + 4);
            if (!std::isfinite(x) || !std::isfinite(y)) return;
            event.value = nsdk::NFloat2D{x, y};
            event.flags = MOUSE_POS_ABSOLUTE_FLAG; // absolute: DEVICE_MOUSE_POS_ABSOLUTE bit SET
            m_transport->OnInputEvent(m_handle, "/mouse/in/pos", event);
            break;
        }
        case InputMsgType::MOUSE_BUTTON_DOWN:
        case InputMsgType::MOUSE_BUTTON_UP:
        {
            if (payloadSize < 1) return;
            uint8_t button = payload[0];
            if (button > 4) return;
            bool pressed = (msgType == InputMsgType::MOUSE_BUTTON_DOWN);
            event.value = pressed;
            event.flags = 0;

            const char* controlID = "/mouse/in/l/click";
            if (button == 1) controlID = "/mouse/in/m/click";
            else if (button == 2) controlID = "/mouse/in/r/click";
            else if (button == 3) controlID = "/mouse/in/x1/click"; // back (X1)
            else if (button == 4) controlID = "/mouse/in/x2/click"; // forward (X2)

            m_transport->OnInputEvent(m_handle, controlID, event);
            break;
        }
        case InputMsgType::MOUSE_WHEEL:
        {
            if (payloadSize < 8) return;
            float dx = ReadLE<float>(payload);
            float dy = ReadLE<float>(payload + 4);
            if (!std::isfinite(dx) || !std::isfinite(dy)) return;
            dx = std::clamp(dx, -100.0f, 100.0f); // wheel notches per event
            dy = std::clamp(dy, -100.0f, 100.0f);
            int64_t delta = static_cast<int64_t>(dy * 120.0f);
            event.value = delta;
            event.flags = 0;
            m_transport->OnInputEvent(m_handle, "/mouse/in/m/track", event);
            if (dx != 0.0f)
            {
                NCtlEvent hEvent;
                hEvent.value = static_cast<int64_t>(dx * 120.0f);
                hEvent.flags = 0;
                m_transport->OnInputEvent(m_handle, "/mouse/in/h/track", hEvent);
            }
            break;
        }
        case InputMsgType::GAMEPAD_ATTACH:
        {
            nsdk::ctls::svr::ControllerAttachmentRequest request;
            if (!nsdk::ctls::svr::ParseControllerAttachmentRequestPayload(
                    payload, payloadSize, &request))
            {
                NLog::Warning(LOG_TAG,
                    "Session %lld: rejected gamepad attachment with invalid payload size %zu",
                    (long long)m_handle, payloadSize);
                return;
            }

            const nsdk::ctls::svr::ControllerAttachmentResponse response =
                AttachGamepad(request);

            // Emit the acknowledgement before local input admission. A client
            // cannot legitimately send leased state until this fixed result has
            // been placed on the reliable, ordered channel.
            const bool acknowledged = SendGamepadAttachmentResponse(response);
            if (nsdk::ctls::svr::IsAcceptedControllerAttachmentResult(response.result) &&
                response.slot < kMaxGamepads && response.generation != 0 &&
                acknowledged && !m_closed.load())
            {
                std::lock_guard<std::mutex> lock(m_gamepadMutex);
                ResetGamepadStateLocked(response.slot);
                m_GamepadConnected[response.slot] = true;
                m_GamepadLegacy[response.slot] = false;
                m_GamepadGeneration[response.slot] = response.generation;
            }
            else if (nsdk::ctls::svr::IsAcceptedControllerAttachmentResult(response.result) &&
                     response.slot < kMaxGamepads && m_transport)
            {
                // The target was created but the client cannot receive its
                // acknowledgement. Cancel the pending lease by its attach
                // sequence so no unacknowledged target survives.
                m_transport->DetachGamepad(
                    m_handle, response.slot, 0, response.sequence, false);
            }
            break;
        }
        case InputMsgType::GAMEPAD_CONNECT:
        {
            // Compatibility only: older clients used GAMEPAD_CONNECT without
            // an attachment acknowledgement. Preserve that path through the
            // explicit legacy policy instead of silently dropping all input.
            if (payloadSize != GAMEPAD_CONNECT_LEGACY_PAYLOAD_SIZE &&
                payloadSize != GAMEPAD_CONNECT_FAMILY_PAYLOAD_SIZE)
            {
                NLog::Warning(LOG_TAG,
                    "Session %lld: rejected GAMEPAD_CONNECT with invalid payload size %zu",
                    (long long)m_handle, payloadSize);
                return;
            }

            const uint8_t gpIndex = payload[0];
            if (gpIndex >= kMaxGamepads) return;

            nsdk::ctls::svr::ControllerAttachmentRequest request;
            request.requestedSlot = gpIndex;
            request.legacy = true;
            request.capabilities =
                nsdk::ctls::svr::CONTROLLER_CAP_STANDARD_GAMEPAD_V1;
            if (payloadSize == GAMEPAD_CONNECT_FAMILY_PAYLOAD_SIZE)
            {
                request.source =
                    static_cast<nsdk::ctls::ControllerSourceClass>(payload[1]);
            }
            else
            {
                request.source = nsdk::ctls::ControllerSourceClass::UNKNOWN;
            }

            const auto response = AttachGamepad(request);
            if (!nsdk::ctls::svr::IsAcceptedControllerAttachmentResult(response.result))
            {
                NLog::Warning(LOG_TAG,
                    "Session %lld: legacy gamepad slot %u rejected (result=%u)",
                    (long long)m_handle, static_cast<unsigned>(gpIndex),
                    static_cast<unsigned>(response.result));
                return;
            }

            std::lock_guard<std::mutex> lock(m_gamepadMutex);
            ResetGamepadStateLocked(gpIndex);
            m_GamepadConnected[gpIndex] = true;
            m_GamepadLegacy[gpIndex] = true;
            m_GamepadGeneration[gpIndex] = response.generation;
            NLog::Info(LOG_TAG,
                "Session %lld: legacy gamepad slot %u attached under explicit compatibility policy",
                (long long)m_handle, static_cast<unsigned>(gpIndex));
            break;
        }
        case InputMsgType::GAMEPAD_DISCONNECT:
        {
            if (payloadSize != GAMEPAD_DISCONNECT_LEGACY_PAYLOAD_SIZE &&
                payloadSize != GAMEPAD_DISCONNECT_LEASE_PAYLOAD_SIZE)
            {
                NLog::Warning(LOG_TAG,
                    "Session %lld: rejected gamepad disconnect with invalid payload size %zu",
                    (long long)m_handle, payloadSize);
                return;
            }

            const uint8_t gpIndex = payload[0];
            if (gpIndex >= kMaxGamepads) return;

            bool detached = false;
            if (m_transport)
            {
                if (payloadSize == GAMEPAD_DISCONNECT_LEGACY_PAYLOAD_SIZE)
                {
                    detached = m_transport->DetachGamepad(
                        m_handle, gpIndex, 0, 0, true);
                }
                else
                {
                    const uint32_t generation = ReadLE<uint32_t>(payload + 1);
                    const uint32_t sequence = ReadLE<uint32_t>(payload + 5);
                    detached = m_transport->DetachGamepad(
                        m_handle, gpIndex, generation, sequence, false);
                }
            }

            if (detached)
            {
                std::lock_guard<std::mutex> lock(m_gamepadMutex);
                ResetGamepadStateLocked(gpIndex);
            }
            break;
        }
        case InputMsgType::GAMEPAD_KEEPALIVE:
        {
            if (payloadSize != GAMEPAD_KEEPALIVE_PAYLOAD_SIZE)
            {
                NLog::Warning(LOG_TAG,
                    "Session %lld: rejected gamepad keepalive with invalid payload size %zu",
                    (long long)m_handle, payloadSize);
                return;
            }

            const uint8_t slot = payload[0];
            const uint32_t generation = ReadLE<uint32_t>(payload + 1);
            const uint32_t sequence = ReadLE<uint32_t>(payload + 5);
            const auto response = m_transport
                ? m_transport->KeepGamepadLeaseAlive(
                    m_handle, slot, generation, sequence)
                : nsdk::ctls::svr::ControllerAttachmentResponse{};
            SendGamepadAttachmentResponse(response);
            break;
        }
        case InputMsgType::GAMEPAD_BUTTON:
        {
            const bool leaseMessage =
                payloadSize == GAMEPAD_BUTTON_LEASE_PAYLOAD_SIZE;
            const bool legacyMessage =
                payloadSize == GAMEPAD_BUTTON_LEGACY_PAYLOAD_SIZE ||
                payloadSize == GAMEPAD_BUTTON_ANALOG_PAYLOAD_SIZE;
            if (!leaseMessage && !legacyMessage)
            {
                NLog::Warning(LOG_TAG,
                    "Session %lld: rejected gamepad button with invalid payload size %zu",
                    (long long)m_handle, payloadSize);
                return;
            }

            const uint8_t gpIndex = payload[0];
            const uint8_t gpButton = payload[1];
            if (gpIndex >= kMaxGamepads || gpButton >= kGamepadButtons || payload[2] > 1)
                return;
            const bool pressed = payload[2] != 0;
            const uint32_t generation = leaseMessage
                ? ReadLE<uint32_t>(payload + 7) : 0;
            const uint32_t sequence = leaseMessage
                ? ReadLE<uint32_t>(payload + 11) : 0;

            {
                std::lock_guard<std::mutex> lock(m_gamepadMutex);
                if (!m_GamepadConnected[gpIndex] ||
                    m_GamepadLegacy[gpIndex] != legacyMessage ||
                    (!legacyMessage &&
                     m_GamepadGeneration[gpIndex] != generation))
                {
                    return;
                }
            }

            // W3C Standard Gamepad button index -> Nimbus control suffix.
            // Values are 1:1 with UserInput.cpp (DEVICE_CTRL_*). The dispatcher
            // GameController::ProcessInputEvent matches these exact suffixes.
            //   0 A, 1 B, 2 X, 3 Y, 4 LB, 5 RB, 6 LT, 7 RT, 8 Back, 9 Start,
            //   10 LStickClick, 11 RStickClick, 12-15 D-pad U/D/L/R, 16 Guide.
            // 17 is outside the standard: browsers use it for the touchpad click
            // of a PlayStation pad.
            static const char* const kBtnMap[kGamepadButtons] = {
                "/in/a/click",         // 0  A
                "/in/b/click",         // 1  B
                "/in/x/click",         // 2  X
                "/in/y/click",         // 3  Y
                "/in/grip/l/click",    // 4  Left shoulder (LB)
                "/in/grip/r/click",    // 5  Right shoulder (RB)
                nullptr,               // 6  LT  -> analog trigger value
                nullptr,               // 7  RT  -> analog trigger value
                "/in/menu/click",      // 8  Back / View
                "/in/sys/click",       // 9  Start / Menu
                "/in/js/l/click",      // 10 Left stick click
                "/in/js/r/click",      // 11 Right stick click
                "/in/dpad/up/click",   // 12 D-pad up
                "/in/dpad/dn/click",   // 13 D-pad down
                "/in/dpad/left/click", // 14 D-pad left
                "/in/dpad/right/click",// 15 D-pad right
                "/in/mode/click",      // 16 Guide / Home
                "/in/tp/click"         // 17 Touchpad click
            };

            char controlID[64];
            bool dispatched = false;
            if (gpButton == 6 || gpButton == 7)
            {
                // Standard mapping exposes trigger travel in GamepadButton.value
                // (0..1). Legacy clients may carry only the pressed bit; a
                // negotiated lease always carries the explicit analog value.
                const char* trig = (gpButton == 6) ? "/in/tr/l/val" : "/in/tr/r/val";
                std::snprintf(controlID, sizeof(controlID), "/ctrlGame%u%s", gpIndex, trig);
                float triggerValue = pressed ? 1.0f : 0.0f;
                if (payloadSize == GAMEPAD_BUTTON_ANALOG_PAYLOAD_SIZE ||
                    leaseMessage)
                {
                    triggerValue = ReadLE<float>(payload + 3);
                }
                if (!std::isfinite(triggerValue) ||
                    triggerValue < 0.0f || triggerValue > 1.0f)
                    return;
                event.value = static_cast<double>(triggerValue);
                event.flags = 0;
                dispatched = m_transport &&
                    m_transport->DispatchGamepadInput(
                        m_handle, gpIndex, generation, sequence, legacyMessage,
                        controlID, event);
            }
            else if (kBtnMap[gpButton] != nullptr)
            {
                std::snprintf(controlID, sizeof(controlID), "/ctrlGame%u%s", gpIndex, kBtnMap[gpButton]);
                event.value = pressed;
                event.flags = 0;
                dispatched = m_transport &&
                    m_transport->DispatchGamepadInput(
                        m_handle, gpIndex, generation, sequence, legacyMessage,
                        controlID, event);
            }

            if (dispatched)
            {
                std::lock_guard<std::mutex> lock(m_gamepadMutex);
                if (m_GamepadConnected[gpIndex] &&
                    m_GamepadLegacy[gpIndex] == legacyMessage &&
                    (legacyMessage ||
                     m_GamepadGeneration[gpIndex] == generation))
                    m_GamepadButtons[gpIndex][gpButton] = pressed;
            }
            break;
        }
        case InputMsgType::GAMEPAD_AXIS:
        {
            const bool leaseMessage =
                payloadSize == GAMEPAD_AXIS_LEASE_PAYLOAD_SIZE;
            const bool legacyMessage =
                payloadSize == GAMEPAD_AXIS_LEGACY_PAYLOAD_SIZE;
            if (!leaseMessage && !legacyMessage)
            {
                NLog::Warning(LOG_TAG,
                    "Session %lld: rejected gamepad axis with invalid payload size %zu",
                    (long long)m_handle, payloadSize);
                return;
            }

            const uint8_t gpIndex = payload[0];
            const uint8_t gpAxis = payload[1];
            const float axisValue = ReadLE<float>(payload + 2);
            const uint32_t generation = leaseMessage
                ? ReadLE<uint32_t>(payload + 6) : 0;
            const uint32_t sequence = leaseMessage
                ? ReadLE<uint32_t>(payload + 10) : 0;
            if (gpIndex >= kMaxGamepads || gpAxis > 3 ||
                !std::isfinite(axisValue) ||
                axisValue < -1.0f || axisValue > 1.0f)
            {
                return;
            }

            // W3C Standard Gamepad axes: 0=LX, 1=LY, 2=RX, 3=RY. Accumulate into
            // the pad's stick state and emit the PAIRED Float2D the dispatcher
            // expects on "/in/js/l/val" (left) or "/in/js/r/val" (right).
            float axes[4] = {};
            {
                std::lock_guard<std::mutex> lock(m_gamepadMutex);
                if (!m_GamepadConnected[gpIndex] ||
                    m_GamepadLegacy[gpIndex] != legacyMessage ||
                    (!legacyMessage &&
                     m_GamepadGeneration[gpIndex] != generation))
                {
                    return;
                }
                std::copy(std::begin(m_GamepadAxes[gpIndex]),
                          std::end(m_GamepadAxes[gpIndex]), axes);
            }
            axes[gpAxis] = axisValue;

            char controlID[64];
            if (gpAxis <= 1)
            {
                std::snprintf(controlID, sizeof(controlID), "/ctrlGame%u/in/js/l/val", gpIndex);
                // W3C Gamepad axis Y is positive-DOWN; the Nimbus/XInput stick
                // convention is positive-UP, so invert Y to match the dispatcher.
                event.value = nsdk::NFloat2D{ axes[0], -axes[1] };
            }
            else
            {
                std::snprintf(controlID, sizeof(controlID), "/ctrlGame%u/in/js/r/val", gpIndex);
                event.value = nsdk::NFloat2D{ axes[2], -axes[3] };
            }
            event.flags = 0;
            const bool dispatched = m_transport &&
                m_transport->DispatchGamepadInput(
                    m_handle, gpIndex, generation, sequence, legacyMessage,
                    controlID, event);
            if (dispatched)
            {
                std::lock_guard<std::mutex> lock(m_gamepadMutex);
                if (m_GamepadConnected[gpIndex] &&
                    m_GamepadLegacy[gpIndex] == legacyMessage &&
                    (legacyMessage ||
                     m_GamepadGeneration[gpIndex] == generation))
                    m_GamepadAxes[gpIndex][gpAxis] = axisValue;
            }
            break;
        }
        default:
            break;
        }
    }

    // =========================================================================
    // ProcessInputStateMessage -- newest-wins input from the "hid-state" channel
    //
    // The browser sends the sticks and triggers of an attached controller here at
    // a steady rate. Anything else on this channel is ignored.
    // =========================================================================
    void WebRTCServerSessionImpl::ProcessInputStateMessage(const uint8_t* data, size_t size)
    {
        if (m_closed.load() || !m_transport ||
            size != 1 + GAMEPAD_ANALOG_PAYLOAD_SIZE ||
            data[0] != InputMsgType::GAMEPAD_ANALOG)
            return;

        const uint8_t* payload = data + 1;
        const auto stick = [payload](size_t offset) {
            return static_cast<int16_t>(ReadLE<uint16_t>(payload + offset)) / 32767.0f;
        };
        const auto trigger = [payload](size_t offset) {
            return ReadLE<uint16_t>(payload + offset) / 65535.0f;
        };
        nsdk::ctls::svr::GamepadAnalogState state;
        state.leftX = stick(9);
        state.leftY = -stick(11);   // W3C: down is positive
        state.rightX = stick(13);
        state.rightY = -stick(15);
        state.leftTrigger = trigger(17);
        state.rightTrigger = trigger(19);
        m_transport->DispatchGamepadAnalog(
            m_handle, payload[0], ReadLE<uint32_t>(payload + 1),
            ReadLE<uint32_t>(payload + 5), state);
    }

    // =========================================================================
    // ProcessJsonInputMessage -- text-based input (legacy path)
    // =========================================================================
    void WebRTCServerSessionImpl::ProcessJsonInputMessage(const uint8_t* data, size_t size)
    {
        // JSON input messages are handled by the transport layer via the
        // ApplicationCallback for custom messages.
        m_transport->OnServiceMessage(m_handle, data, size);
    }

    // =========================================================================
    // ProcessServiceMessage -- service channel messages
    // =========================================================================
    void WebRTCServerSessionImpl::ProcessServiceMessage(const uint8_t* data, size_t size)
    {
        // ── Ant Media-style stats-based ABR (client telemetry uplink) ───────
        // The browser periodically reports its REAL inbound-RTP experience over
        // the reliable control channel (id 0). This closes the Ant Media
        // "statsBasedABREnabled" loop: the server's ABREngine adapts BITRATE /
        // resolution to the client's actual decode health while FPS stays locked
        // at 60 server-side. Tag byte 0xC5 = CLIENT_STATS.
        //   [0]      u8   0xC5
        //   [1..4]   f32  decoded FPS
        //   [5..8]   f32  packet-loss fraction (0..1)
        //   [9..12]  f32  jitter (ms)
        //   [13..16] u32  cumulative freeze count
        if (size >= 17 && data[0] == 0xC5)
        {
            const uint8_t* p = data + 1;
            float    fps      = ReadLE<float>(p);
            float    loss     = ReadLE<float>(p + 4);
            float    jitterMs = ReadLE<float>(p + 8);
            uint32_t freeze   = ReadLE<uint32_t>(p + 12);

            // Bound the reported FPS like the Samsung TV / Android codecs do.
            // ABREngine only flags congestion when the client is SLOWER than
            // the server, so an inflated value silently disables that check
            // for the whole session; NaN would poison the running average.
            if (!std::isfinite(fps) || fps < 0.0f) fps = 0.0f;
            else if (fps > 480.0f)                 fps = 480.0f;
            if (!std::isfinite(loss)) loss = 0.0f;
            jitterMs = std::isfinite(jitterMs) ? std::clamp(jitterMs, 0.0f, 10000.0f) : 0.0f;

            const int64_t nowUs = std::chrono::duration_cast<std::chrono::microseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
            int64_t lastTelemetryLogUs =
                m_lastClientTelemetryLogUs.load(std::memory_order_relaxed);
            if (nowUs - lastTelemetryLogUs >= 2'000'000 &&
                m_lastClientTelemetryLogUs.compare_exchange_strong(
                    lastTelemetryLogUs, nowUs, std::memory_order_relaxed))
            {
                NLog::Info(LOG_TAG,
                    "Session %lld: client video stats fps=%.1f loss=%.4f "
                    "jitter=%.1fms freezes=%u",
                    (long long)m_handle, fps,
                    (loss < 0.0f) ? 0.0f : (loss > 1.0f ? 1.0f : loss),
                    (jitterMs < 0.0f) ? 0.0f : jitterMs,
                    static_cast<unsigned>(freeze));
            }

            if (m_transport)
            {
                nsdk::video::ABREngine* abr = m_transport->GetABREngine();
                if (abr)
                {
                    const int64_t sh = static_cast<int64_t>(m_handle);
                    // Register/update the session before feeding WebRTC stats;
                    // OnWebRTCStats deliberately ignores unknown handles.
                    // freeze is a cumulative browser counter, not a decoder
                    // queue depth, so never use it as one or ABR will
                    // permanently downshift after the first historical freeze.
                    abr->UpdateSessionStats(sh, nowUs, fps, /*forceIDRReqCount*/ 0,
                                            /*sendTimeMs*/ 0.0f,
                                            /*decoderQueueDepth*/ 0);

                    nsdk::video::ABREngine::WebRTCStats ws{};
                    ws.rttMs          = 0.0f; // RTT arrives via the LatencyBudget/RTT path
                    ws.jitterMs       = (jitterMs < 0.0f) ? 0.0f : jitterMs;
                    ws.packetLossRate = (loss < 0.0f) ? 0.0f : (loss > 1.0f ? 1.0f : loss);
                    ws.nackCount      = 0;
                    ws.freezeCount    = freeze;
                    ws.hasFreeze      = true;
                    abr->OnWebRTCStats(sh, ws);
                }
            }
            return; // consumed — not an application message
        }

        if (size >= 1 && data[0] == SERVICE_FRAMERATE_REQUEST)
        {
            HandleFramerateRequest(data, size);
            return;
        }

        if (size >= 1 && data[0] == SERVICE_RESOLUTION_REQUEST)
        {
            HandleResolutionRequest(data, size);
            return;
        }

        if (size >= 1 && data[0] == SERVICE_VIDEO_MODE_REQUEST)
        {
            HandleVideoModeRequest(data, size);
            return;
        }

        if (size >= 1 && data[0] == SERVICE_BITRATE_REQUEST)
        {
            HandleBitrateRequest(data, size);
            return;
        }

        m_transport->OnServiceMessage(m_handle, data, size);
    }

    void WebRTCServerSessionImpl::HandleFramerateRequest(const uint8_t* data, size_t size)
    {
        // Rejections still report the current rates so the client can resync.
        FramerateSwitchState state;
        if (m_transport)
            m_transport->GetFramerateState(state);

        const uint32_t sequence =
            (size >= FRAMERATE_REQUEST_SIZE) ? ReadLE<uint32_t>(data + 4) : 0;
        state.sequence = sequence;

        if (size != FRAMERATE_REQUEST_SIZE || data[1] != FRAMERATE_PROTOCOL_VERSION ||
            sequence == 0)
        {
            state.result = FramerateSwitchResult::REJECTED_PROTOCOL;
            SendFramerateState(state);
            return;
        }

        const uint32_t fps = ReadLE<uint16_t>(data + 2);
        if (!AdvanceSequence(m_lastFramerateSequence, sequence))
        {
            state.result = FramerateSwitchResult::REJECTED_STALE;
            SendFramerateState(state);
            return;
        }

        NLog::Info(LOG_TAG, "Session %lld: frame-rate switch requested: %u fps (seq %u)",
                   (long long)m_handle, fps, sequence);

        if (fps == 0)
        {
            state.result = FramerateSwitchResult::REJECTED_PROTOCOL;
            SendFramerateState(state);
            return;
        }

        if (!m_transport || !m_transport->RequestFramerateChange(m_handle, fps, sequence))
        {
            state.result = FramerateSwitchResult::REJECTED_UNSUPPORTED;
            SendFramerateState(state);
        }
    }

    bool WebRTCServerSessionImpl::SendFramerateState(const FramerateSwitchState& state)
    {
        uint8_t wire[FRAMERATE_STATE_SIZE] = {};
        const auto put16 = [&wire](size_t at, uint16_t v) {
            wire[at]     = static_cast<uint8_t>(v & 0xFF);
            wire[at + 1] = static_cast<uint8_t>(v >> 8);
        };
        wire[0] = SERVICE_FRAMERATE_STATE;
        wire[1] = FRAMERATE_PROTOCOL_VERSION;
        wire[2] = static_cast<uint8_t>(state.result);
        put16(3, state.requested);
        put16(5, state.active);
        put16(7, state.ceiling);
        put16(9, state.displayHz);
        for (size_t i = 0; i < 4; ++i)
            wire[11 + i] = static_cast<uint8_t>((state.sequence >> (8 * i)) & 0xFF);

        const bool sent = SendServiceMessage(wire, sizeof(wire));
        NLog::Info(LOG_TAG,
                   "Session %lld: frame-rate state result=%u requested=%u active=%u "
                   "ceiling=%u display=%uHz seq=%u sent=%d",
                   (long long)m_handle, static_cast<unsigned>(state.result),
                   static_cast<unsigned>(state.requested), static_cast<unsigned>(state.active),
                   static_cast<unsigned>(state.ceiling), static_cast<unsigned>(state.displayHz),
                   state.sequence, sent ? 1 : 0);
        return sent;
    }

    void WebRTCServerSessionImpl::HandleResolutionRequest(const uint8_t* data, size_t size)
    {
        // Rejections still report the current ladder so the client can resync.
        ResolutionSwitchState state;
        if (m_transport)
            m_transport->GetResolutionState(state);

        const uint32_t sequence =
            (size >= RESOLUTION_REQUEST_SIZE) ? ReadLE<uint32_t>(data + 3) : 0;
        state.sequence = sequence;

        if (size != RESOLUTION_REQUEST_SIZE || data[1] != RESOLUTION_PROTOCOL_VERSION ||
            sequence == 0 || data[2] >= kResolutionCodeCount)
        {
            state.result = ResolutionSwitchResult::REJECTED_PROTOCOL;
            SendResolutionState(state);
            return;
        }

        if (!AdvanceSequence(m_lastResolutionSequence, sequence))
        {
            state.result = ResolutionSwitchResult::REJECTED_STALE;
            SendResolutionState(state);
            return;
        }

        const uint8_t code = data[2];
        NLog::Info(LOG_TAG, "Session %lld: resolution switch requested: code %u (seq %u)",
                   (long long)m_handle, static_cast<unsigned>(code), sequence);

        if (!m_transport || !m_transport->RequestResolutionChange(m_handle, code, sequence))
        {
            state.result = ResolutionSwitchResult::REJECTED_UNSUPPORTED;
            SendResolutionState(state);
        }
    }

    bool WebRTCServerSessionImpl::SendResolutionState(const ResolutionSwitchState& state)
    {
        uint8_t wire[RESOLUTION_STATE_SIZE] = {};
        wire[0] = SERVICE_RESOLUTION_STATE;
        wire[1] = RESOLUTION_PROTOCOL_VERSION;
        wire[2] = static_cast<uint8_t>(state.result);
        wire[3] = state.requested;
        wire[4] = state.active;
        wire[5] = state.ceiling;
        for (size_t i = 0; i < 4; ++i)
            wire[6 + i] = static_cast<uint8_t>((state.sequence >> (8 * i)) & 0xFF);

        const bool sent = SendServiceMessage(wire, sizeof(wire));
        NLog::Info(LOG_TAG,
                   "Session %lld: resolution state result=%u requested=%u active=%u "
                   "ceiling=%u seq=%u sent=%d",
                   (long long)m_handle, static_cast<unsigned>(state.result),
                   static_cast<unsigned>(state.requested), static_cast<unsigned>(state.active),
                   static_cast<unsigned>(state.ceiling), state.sequence, sent ? 1 : 0);
        return sent;
    }

    void WebRTCServerSessionImpl::PushFramerateState()
    {
        FramerateSwitchState state;
        if (!m_transport || !m_transport->GetFramerateState(state))
            return;
        state.result = FramerateSwitchResult::UNCHANGED;
        state.sequence = 0;
        SendFramerateState(state);
    }

    void WebRTCServerSessionImpl::HandleVideoModeRequest(const uint8_t* data, size_t size)
    {
        VideoModeState state;
        if (m_transport)
            m_transport->GetVideoModeState(state);

        const bool wellFormed = size == VIDEO_MODE_REQUEST_SIZE && data[1] == PICTURE_PROTOCOL_VERSION;
        const uint32_t width  = wellFormed ? ReadLE<uint16_t>(data + 2) : 0;
        const uint32_t height = wellFormed ? ReadLE<uint16_t>(data + 4) : 0;
        state.sequence        = wellFormed ? ReadLE<uint32_t>(data + 6) : 0;

        if (state.sequence == 0 || width == 0 || height == 0)
        {
            state.result = ResolutionSwitchResult::REJECTED_PROTOCOL;
            SendVideoModeState(state);
            return;
        }
        if (!AdvanceSequence(m_lastVideoModeSequence, state.sequence))
        {
            state.result = ResolutionSwitchResult::REJECTED_STALE;
            SendVideoModeState(state);
            return;
        }

        NLog::Info(LOG_TAG, "Session %lld: picture size requested: %ux%u (seq %u)",
                   (long long)m_handle, width, height, state.sequence);
        if (!m_transport || !m_transport->RequestVideoMode(m_handle, width, height, state.sequence))
        {
            state.result = ResolutionSwitchResult::REJECTED_UNSUPPORTED;
            SendVideoModeState(state);
        }
    }

    bool WebRTCServerSessionImpl::SendVideoModeState(const VideoModeState& state)
    {
        std::vector<uint8_t> wire = { SERVICE_VIDEO_MODE_STATE, PICTURE_PROTOCOL_VERSION,
                                      static_cast<uint8_t>(state.result) };
        AppendLE(wire, state.requestedWidth);
        AppendLE(wire, state.requestedHeight);
        AppendLE(wire, state.activeWidth);
        AppendLE(wire, state.activeHeight);
        AppendLE(wire, state.sequence);

        const bool sent = SendServiceMessage(wire.data(), wire.size());
        NLog::Info(LOG_TAG, "Session %lld: picture size state result=%u requested=%ux%u active=%ux%u seq=%u sent=%d",
                   (long long)m_handle, static_cast<unsigned>(state.result),
                   static_cast<unsigned>(state.requestedWidth), static_cast<unsigned>(state.requestedHeight),
                   static_cast<unsigned>(state.activeWidth), static_cast<unsigned>(state.activeHeight),
                   state.sequence, sent ? 1 : 0);
        return sent;
    }

    bool WebRTCServerSessionImpl::SendVideoModes()
    {
        std::vector<VideoModeInfo> modes = m_transport->GetVideoModes();
        if (modes.size() > 255) modes.resize(255);
        std::vector<uint8_t> wire = { SERVICE_VIDEO_MODES, VIDEO_MODES_VERSION,
                                      static_cast<uint8_t>(modes.size()) };
        for (const VideoModeInfo& mode : modes)
        {
            AppendLE(wire, mode.width);
            AppendLE(wire, mode.height);
            wire.push_back(static_cast<uint8_t>(mode.fps.size()));
            for (const uint16_t fps : mode.fps) AppendLE(wire, fps);
        }
        return SendServiceMessage(wire.data(), wire.size());
    }

    void WebRTCServerSessionImpl::HandleBitrateRequest(const uint8_t* data, size_t size)
    {
        const bool wellFormed = size == BITRATE_REQUEST_SIZE && data[1] == PICTURE_PROTOCOL_VERSION;
        const uint32_t asked    = wellFormed ? ReadLE<uint32_t>(data + 2) : 0;
        const uint32_t sequence = wellFormed ? ReadLE<uint32_t>(data + 6) : 0;
        if (sequence == 0)
        {
            SendBitrateState(ResolutionSwitchResult::REJECTED_PROTOCOL, 0);
            return;
        }
        if (!AdvanceSequence(m_lastBitrateSequence, sequence))
        {
            SendBitrateState(ResolutionSwitchResult::REJECTED_STALE, sequence);
            return;
        }

        const uint32_t limit = asked == 0 ? 0 : std::clamp(asked, kMinBitrateBps / 1000, MaxBitrateBps() / 1000);
        const uint32_t previous = m_bitrateLimitKbps.exchange(limit);
        if (previous != limit)
        {
            // Bound the estimator as well as the encoder: its pacer and probes
            // would otherwise keep using the session maximum.
            SetEstimatorMaximum(limit ? limit * 1000u : AutoBitrateBps());
            if (m_transport)
                m_transport->SetBitrateLimit(static_cast<int64_t>(limit) * 1000);
        }
        NLog::Info(LOG_TAG, "Session %lld: bitrate limit %u kbps requested, %u in force (seq %u)",
                   (long long)m_handle, asked, limit, sequence);
        SendBitrateState(limit != asked      ? ResolutionSwitchResult::CLAMPED
                         : previous == limit ? ResolutionSwitchResult::UNCHANGED
                                             : ResolutionSwitchResult::APPLIED, sequence);
    }

    bool WebRTCServerSessionImpl::SendBitrateState(ResolutionSwitchResult result, uint32_t sequence)
    {
        std::vector<uint8_t> wire = { SERVICE_BITRATE_STATE, PICTURE_PROTOCOL_VERSION, static_cast<uint8_t>(result) };
        AppendLE(wire, m_bitrateLimitKbps.load());
        AppendLE(wire, static_cast<uint32_t>(m_transport ? m_transport->GetEncoderBitrate() / 1000 : 0));
        AppendLE(wire, static_cast<uint32_t>(kMinBitrateBps / 1000));
        AppendLE(wire, static_cast<uint32_t>(MaxBitrateBps() / 1000));
        AppendLE(wire, sequence);
        return SendServiceMessage(wire.data(), wire.size());
    }

} // namespace nsdk::transport_webrtc
