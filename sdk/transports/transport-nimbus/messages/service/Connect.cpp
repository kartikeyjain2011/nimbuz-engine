/*
 * NimbusStream SDK — Connection Handshake Implementation
 *
 * File #24 of 38 — Section 2: transport-nimbus
 * AMD reference: sdk/transports/transport-amd/messages/service/Connect.cpp
 * Namespace: nsdk::transport_nimbus (AMD: nsdk::transport_amd)
 *
 * MIT License
 * Copyright (c) 2025 NimbusPlay. All rights reserved.
 */

#include "Connect.h"
#include "transports/transport-nimbus/Channels.h"

namespace nsdk::transport_nimbus
{
    // -------------------------------------------------------------------------
    // JSON tag constants — match AMD wire protocol for interop
    // -------------------------------------------------------------------------

    static constexpr const char* TAG_CLIENT_ID          = "ClientID";
    static constexpr const char* TAG_DISPLAY_MODEL      = "DisplayModel";
    static constexpr const char* TAG_DISPLAY_WIDTH      = "DisplayWidth";
    static constexpr const char* TAG_DISPLAY_HEIGHT     = "DisplayHeight";
    static constexpr const char* TAG_FRAMERATE          = "FrameRate";
    static constexpr const char* TAG_BITRATE            = "Bitrate";
    static constexpr const char* TAG_CLIENT_WIDTH       = "ClientWidth";
    static constexpr const char* TAG_CLIENT_HEIGHT      = "ClientHeight";
    static constexpr const char* TAG_VIDEO_CODECS       = "VideoCodecs";
    static constexpr const char* TAG_AUDIO_CODECS       = "AudioCodecs";
    static constexpr const char* TAG_ENCRYPTION         = "Encryption";
    static constexpr const char* TAG_PROTOCOL_VER_MIN   = "ProtocolVersionMin";
    static constexpr const char* TAG_PROTOCOL_VER_MAX   = "ProtocolVersionMax";
    static constexpr const char* TAG_SDP_OFFER          = "SdpOffer";

    static constexpr const char* TAG_SERVER_NAME        = "ServerName";
    static constexpr const char* TAG_OS_NAME            = "OsName";
    static constexpr const char* TAG_PROTOCOL_VERSION   = "ProtocolVersion";
    static constexpr const char* TAG_DATAGRAM_SIZE      = "DatagramSize";
    static constexpr const char* TAG_SESSION_HANDLE     = "SessionHandle";
    static constexpr const char* TAG_VIDEO_STREAMS      = "VideoStreams";
    static constexpr const char* TAG_AUDIO_STREAMS      = "AudioStreams";
    static constexpr const char* TAG_SDP_ANSWER         = "SdpAnswer";

    static constexpr const char* TAG_CODEC_NAME         = "Name";
    static constexpr const char* TAG_CODEC_WIDTH        = "Width";
    static constexpr const char* TAG_CODEC_HEIGHT       = "Height";
    static constexpr const char* TAG_CODEC_FPS_NUM      = "FpsNum";
    static constexpr const char* TAG_CODEC_FPS_DEN      = "FpsDen";
    static constexpr const char* TAG_CODEC_SAMPLE_RATE  = "SampleRate";
    static constexpr const char* TAG_CODEC_CHANNELS     = "Channels";
    static constexpr const char* TAG_CODEC_LAYOUT       = "Layout";

    static constexpr const char* TAG_STREAM_SOURCE_ID   = "SourceID";
    static constexpr const char* TAG_STREAM_DESCRIPTION = "Description";
    static constexpr const char* TAG_STREAM_CODEC       = "Codec";
    static constexpr const char* TAG_STREAM_RESOLUTION  = "Resolution";
    static constexpr const char* TAG_STREAM_FPS         = "Fps";
    static constexpr const char* TAG_STREAM_BITRATE     = "Bitrate";
    static constexpr const char* TAG_STREAM_LANGUAGE    = "Language";

    static constexpr const char* TAG_REASON             = "Reason";
    static constexpr const char* TAG_DESCRIPTION        = "Description";

    // =========================================================================
    // HelloRequest
    // =========================================================================

    HelloRequest::HelloRequest() : Message(uint8_t(SERVICE_OP_CODE::HELLO)) {}

    HelloRequest::HelloRequest(const std::string& clientID, const std::string& displayModel,
                               int32_t displayWidth, int32_t displayHeight, float framerate, uint32_t bitrate,
                               int32_t clientWidth, int32_t clientHeight,
                               const std::vector<VideoCodec>& videoCodecs,
                               const std::vector<AudioCodec>& audioCodecs,
                               bool encryption, uint32_t protocolVersionMin, uint32_t protocolVersionMax) :
        Message(uint8_t(SERVICE_OP_CODE::HELLO)),
        m_ClientID(clientID), m_DisplayModel(displayModel),
        m_DisplayWidth(displayWidth), m_DisplayHeight(displayHeight),
        m_Framerate(framerate), m_Bitrate(bitrate),
        m_ClientWidth(clientWidth), m_ClientHeight(clientHeight),
        m_VideoCodecs(videoCodecs), m_AudioCodecs(audioCodecs),
        m_Encryption(encryption),
        m_ProtocolVersionMin(protocolVersionMin), m_ProtocolVersionMax(protocolVersionMax)
    {
        nlohmann::json root;
        root[TAG_CLIENT_ID]         = m_ClientID;
        root[TAG_DISPLAY_MODEL]     = m_DisplayModel;
        root[TAG_DISPLAY_WIDTH]     = m_DisplayWidth;
        root[TAG_DISPLAY_HEIGHT]    = m_DisplayHeight;
        root[TAG_FRAMERATE]         = m_Framerate;
        root[TAG_BITRATE]           = m_Bitrate;
        root[TAG_CLIENT_WIDTH]      = m_ClientWidth;
        root[TAG_CLIENT_HEIGHT]     = m_ClientHeight;
        root[TAG_ENCRYPTION]        = m_Encryption;
        root[TAG_PROTOCOL_VER_MIN]  = m_ProtocolVersionMin;
        root[TAG_PROTOCOL_VER_MAX]  = m_ProtocolVersionMax;

        // Serialize video codec list
        nlohmann::json vCodecsArr = nlohmann::json::array();
        for (const auto& vc : m_VideoCodecs)
        {
            nlohmann::json vcObj;
            vcObj[TAG_CODEC_NAME]    = vc.GetName();
            vcObj[TAG_CODEC_WIDTH]   = vc.GetResolution().width;
            vcObj[TAG_CODEC_HEIGHT]  = vc.GetResolution().height;
            vcObj[TAG_CODEC_FPS_NUM] = vc.GetFrameRate().num;
            vcObj[TAG_CODEC_FPS_DEN] = vc.GetFrameRate().den;
            vCodecsArr.push_back(vcObj);
        }
        root[TAG_VIDEO_CODECS] = vCodecsArr;

        // Serialize audio codec list
        nlohmann::json aCodecsArr = nlohmann::json::array();
        for (const auto& ac : m_AudioCodecs)
        {
            nlohmann::json acObj;
            acObj[TAG_CODEC_NAME]        = ac.GetName();
            acObj[TAG_CODEC_SAMPLE_RATE] = ac.GetSamplingRate();
            acObj[TAG_CODEC_CHANNELS]    = ac.GetChannels();
            acObj[TAG_CODEC_LAYOUT]      = ac.GetLayout();
            aCodecsArr.push_back(acObj);
        }
        root[TAG_AUDIO_CODECS] = aCodecsArr;

        m_Data += root.dump();
    }

    bool HelloRequest::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_CLIENT_ID))        root.at(TAG_CLIENT_ID).get_to(m_ClientID);
        if (root.contains(TAG_DISPLAY_MODEL))    root.at(TAG_DISPLAY_MODEL).get_to(m_DisplayModel);
        if (root.contains(TAG_DISPLAY_WIDTH))    root.at(TAG_DISPLAY_WIDTH).get_to(m_DisplayWidth);
        if (root.contains(TAG_DISPLAY_HEIGHT))   root.at(TAG_DISPLAY_HEIGHT).get_to(m_DisplayHeight);
        if (root.contains(TAG_FRAMERATE))        root.at(TAG_FRAMERATE).get_to(m_Framerate);
        if (root.contains(TAG_BITRATE))          root.at(TAG_BITRATE).get_to(m_Bitrate);
        if (root.contains(TAG_CLIENT_WIDTH))     root.at(TAG_CLIENT_WIDTH).get_to(m_ClientWidth);
        if (root.contains(TAG_CLIENT_HEIGHT))    root.at(TAG_CLIENT_HEIGHT).get_to(m_ClientHeight);
        if (root.contains(TAG_ENCRYPTION))       root.at(TAG_ENCRYPTION).get_to(m_Encryption);
        if (root.contains(TAG_PROTOCOL_VER_MIN)) root.at(TAG_PROTOCOL_VER_MIN).get_to(m_ProtocolVersionMin);
        if (root.contains(TAG_PROTOCOL_VER_MAX)) root.at(TAG_PROTOCOL_VER_MAX).get_to(m_ProtocolVersionMax);
        if (root.contains(TAG_SDP_OFFER))        root.at(TAG_SDP_OFFER).get_to(m_SdpOffer);

        // Deserialize video codecs
        if (root.contains(TAG_VIDEO_CODECS) && root[TAG_VIDEO_CODECS].is_array())
        {
            m_VideoCodecs.clear();
            for (const auto& vcObj : root[TAG_VIDEO_CODECS])
            {
                std::string name = vcObj.value(TAG_CODEC_NAME, "");
                NSize res = NConstructSize(vcObj.value(TAG_CODEC_WIDTH, 0), vcObj.value(TAG_CODEC_HEIGHT, 0));
                NRate fps = NConstructRate(vcObj.value(TAG_CODEC_FPS_NUM, 0u), vcObj.value(TAG_CODEC_FPS_DEN, 1u));
                m_VideoCodecs.emplace_back(name, res, fps);
            }
        }

        // Deserialize audio codecs
        if (root.contains(TAG_AUDIO_CODECS) && root[TAG_AUDIO_CODECS].is_array())
        {
            m_AudioCodecs.clear();
            for (const auto& acObj : root[TAG_AUDIO_CODECS])
            {
                std::string name = acObj.value(TAG_CODEC_NAME, "");
                uint32_t sampleRate = acObj.value(TAG_CODEC_SAMPLE_RATE, 44100u);
                uint32_t channels   = acObj.value(TAG_CODEC_CHANNELS, 2u);
                uint32_t layout     = acObj.value(TAG_CODEC_LAYOUT, 3u);
                m_AudioCodecs.emplace_back(name, sampleRate, channels, layout);
            }
        }

        return true;
    }

    // =========================================================================
    // HelloResponse
    // =========================================================================

    HelloResponse::HelloResponse() : Message(uint8_t(SERVICE_OP_CODE::HELLO)) {}

    // 5-arg constructor — AMD: HelloResponse(name, version, minVersion, port, datagramSize)
    // Used by TCPServerSessionImpl and UDPServerSessionImpl for HELLO response
    HelloResponse::HelloResponse(const char* serverName, uint32_t protocolVersion,
                                 uint32_t /*protocolVersionMin*/, uint16_t port, uint32_t flags) :
        Message(uint8_t(SERVICE_OP_CODE::HELLO)),
        m_ServerName(serverName ? serverName : ""),
        m_ProtocolVersion(protocolVersion),
        m_Port(port),
        m_DatagramSize(flags)
    {
        nlohmann::json root;
        root[TAG_SERVER_NAME]       = m_ServerName;
        root[TAG_PROTOCOL_VERSION]  = m_ProtocolVersion;
        root["Port"]                = m_Port;
        root[TAG_DATAGRAM_SIZE]     = m_DatagramSize;
        m_Data += root.dump();
    }

    HelloResponse::HelloResponse(const std::string& serverName, const std::string& osName,
                                 const std::vector<VideoCodec>& videoCodecs,
                                 const std::vector<AudioCodec>& audioCodecs,
                                 uint32_t protocolVersion, bool encryption,
                                 size_t datagramSize, transport_common::SessionHandle sessionHandle) :
        Message(uint8_t(SERVICE_OP_CODE::HELLO)),
        m_ServerName(serverName), m_OsName(osName),
        m_VideoCodecs(videoCodecs), m_AudioCodecs(audioCodecs),
        m_ProtocolVersion(protocolVersion), m_Encryption(encryption),
        m_DatagramSize(datagramSize), m_SessionHandle(sessionHandle)
    {
        nlohmann::json root;
        root[TAG_SERVER_NAME]       = m_ServerName;
        root[TAG_OS_NAME]           = m_OsName;
        root[TAG_PROTOCOL_VERSION]  = m_ProtocolVersion;
        root[TAG_ENCRYPTION]        = m_Encryption;
        root[TAG_DATAGRAM_SIZE]     = m_DatagramSize;
        root[TAG_SESSION_HANDLE]    = m_SessionHandle;

        // Serialize video codecs
        nlohmann::json vCodecsArr = nlohmann::json::array();
        for (const auto& vc : m_VideoCodecs)
        {
            nlohmann::json vcObj;
            vcObj[TAG_CODEC_NAME]    = vc.GetName();
            vcObj[TAG_CODEC_WIDTH]   = vc.GetResolution().width;
            vcObj[TAG_CODEC_HEIGHT]  = vc.GetResolution().height;
            vcObj[TAG_CODEC_FPS_NUM] = vc.GetFrameRate().num;
            vcObj[TAG_CODEC_FPS_DEN] = vc.GetFrameRate().den;
            vCodecsArr.push_back(vcObj);
        }
        root[TAG_VIDEO_CODECS] = vCodecsArr;

        // Serialize audio codecs
        nlohmann::json aCodecsArr = nlohmann::json::array();
        for (const auto& ac : m_AudioCodecs)
        {
            nlohmann::json acObj;
            acObj[TAG_CODEC_NAME]        = ac.GetName();
            acObj[TAG_CODEC_SAMPLE_RATE] = ac.GetSamplingRate();
            acObj[TAG_CODEC_CHANNELS]    = ac.GetChannels();
            acObj[TAG_CODEC_LAYOUT]      = ac.GetLayout();
            aCodecsArr.push_back(acObj);
        }
        root[TAG_AUDIO_CODECS] = aCodecsArr;

        // Serialize video stream descriptors
        nlohmann::json vStreamsArr = nlohmann::json::array();
        for (const auto& vs : m_VideoStreams)
        {
            nlohmann::json vsObj;
            vsObj[TAG_STREAM_SOURCE_ID]   = vs.GetSourceID();
            vsObj[TAG_STREAM_DESCRIPTION] = vs.GetDescription();
            vsObj[TAG_STREAM_CODEC]       = vs.GetCodec();
            vsObj[TAG_STREAM_RESOLUTION]  = {{"width", vs.GetResolution().width}, {"height", vs.GetResolution().height}};
            vsObj[TAG_STREAM_FPS]         = vs.GetFramerate();
            vsObj[TAG_STREAM_BITRATE]     = vs.GetBitrate();
            vStreamsArr.push_back(vsObj);
        }
        root[TAG_VIDEO_STREAMS] = vStreamsArr;

        // Serialize audio stream descriptors
        nlohmann::json aStreamsArr = nlohmann::json::array();
        for (const auto& as : m_AudioStreams)
        {
            nlohmann::json asObj;
            asObj[TAG_STREAM_DESCRIPTION] = as.GetDescription();
            asObj[TAG_STREAM_CODEC]       = as.GetCodec();
            asObj[TAG_CODEC_CHANNELS]     = as.GetNumOfChannels();
            asObj[TAG_CODEC_LAYOUT]       = as.GetLayout();
            asObj[TAG_STREAM_BITRATE]     = as.GetBitrate();
            asObj[TAG_CODEC_SAMPLE_RATE]  = as.GetSamplingRate();
            if (!as.GetLanguage().empty())
                asObj[TAG_STREAM_LANGUAGE] = as.GetLanguage();
            aStreamsArr.push_back(asObj);
        }
        root[TAG_AUDIO_STREAMS] = aStreamsArr;

        m_Data += root.dump();
    }

    bool HelloResponse::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_SERVER_NAME))      root.at(TAG_SERVER_NAME).get_to(m_ServerName);
        if (root.contains(TAG_OS_NAME))          root.at(TAG_OS_NAME).get_to(m_OsName);
        if (root.contains(TAG_PROTOCOL_VERSION)) root.at(TAG_PROTOCOL_VERSION).get_to(m_ProtocolVersion);
        if (root.contains(TAG_ENCRYPTION))       root.at(TAG_ENCRYPTION).get_to(m_Encryption);
        if (root.contains(TAG_DATAGRAM_SIZE))    root.at(TAG_DATAGRAM_SIZE).get_to(m_DatagramSize);
        if (root.contains(TAG_SESSION_HANDLE))   root.at(TAG_SESSION_HANDLE).get_to(m_SessionHandle);
        if (root.contains(TAG_SDP_ANSWER))       root.at(TAG_SDP_ANSWER).get_to(m_SdpAnswer);

        // Deserialize video codecs
        if (root.contains(TAG_VIDEO_CODECS) && root[TAG_VIDEO_CODECS].is_array())
        {
            m_VideoCodecs.clear();
            for (const auto& vcObj : root[TAG_VIDEO_CODECS])
            {
                std::string name = vcObj.value(TAG_CODEC_NAME, "");
                NSize res = NConstructSize(vcObj.value(TAG_CODEC_WIDTH, 0), vcObj.value(TAG_CODEC_HEIGHT, 0));
                NRate fps = NConstructRate(vcObj.value(TAG_CODEC_FPS_NUM, 0u), vcObj.value(TAG_CODEC_FPS_DEN, 1u));
                m_VideoCodecs.emplace_back(name, res, fps);
            }
        }

        // Deserialize audio codecs
        if (root.contains(TAG_AUDIO_CODECS) && root[TAG_AUDIO_CODECS].is_array())
        {
            m_AudioCodecs.clear();
            for (const auto& acObj : root[TAG_AUDIO_CODECS])
            {
                std::string name = acObj.value(TAG_CODEC_NAME, "");
                uint32_t sampleRate = acObj.value(TAG_CODEC_SAMPLE_RATE, 44100u);
                uint32_t channels   = acObj.value(TAG_CODEC_CHANNELS, 2u);
                uint32_t layout     = acObj.value(TAG_CODEC_LAYOUT, 3u);
                m_AudioCodecs.emplace_back(name, sampleRate, channels, layout);
            }
        }

        // Deserialize video stream descriptors
        if (root.contains(TAG_VIDEO_STREAMS) && root[TAG_VIDEO_STREAMS].is_array())
        {
            m_VideoStreams.clear();
            for (const auto& vsObj : root[TAG_VIDEO_STREAMS])
            {
                transport_common::VideoStreamDescriptor vsd;
                vsd.SetSourceID(vsObj.value(TAG_STREAM_SOURCE_ID, 0u));
                vsd.SetDescription(vsObj.value(TAG_STREAM_DESCRIPTION, ""));
                vsd.SetCodec(vsObj.value(TAG_STREAM_CODEC, ""));
                if (vsObj.contains(TAG_STREAM_RESOLUTION))
                {
                    const auto& res = vsObj[TAG_STREAM_RESOLUTION];
                    vsd.SetResolution(NConstructSize(res.value("width", 0), res.value("height", 0)));
                }
                vsd.SetFramerate(vsObj.value(TAG_STREAM_FPS, 0.0f));
                vsd.SetBitrate(vsObj.value(TAG_STREAM_BITRATE, 0));
                m_VideoStreams.push_back(vsd);
            }
        }

        // Deserialize audio stream descriptors
        if (root.contains(TAG_AUDIO_STREAMS) && root[TAG_AUDIO_STREAMS].is_array())
        {
            m_AudioStreams.clear();
            for (const auto& asObj : root[TAG_AUDIO_STREAMS])
            {
                transport_common::AudioStreamDescriptor asd;
                asd.SetDescription(asObj.value(TAG_STREAM_DESCRIPTION, ""));
                asd.SetCodec(asObj.value(TAG_STREAM_CODEC, ""));
                asd.SetNumOfChannels(asObj.value(TAG_CODEC_CHANNELS, 2));
                asd.SetLayout(asObj.value(TAG_CODEC_LAYOUT, 3));
                asd.SetBitrate(asObj.value(TAG_STREAM_BITRATE, 0));
                asd.SetSamplingRate(asObj.value(TAG_CODEC_SAMPLE_RATE, 44100));
                if (asObj.contains(TAG_STREAM_LANGUAGE))
                    asd.SetLanguage(asObj.value(TAG_STREAM_LANGUAGE, ""));
                m_AudioStreams.push_back(asd);
            }
        }

        return true;
    }

    // =========================================================================
    // ConnectionRefused
    // =========================================================================

    ConnectionRefused::ConnectionRefused() : Message(uint8_t(SERVICE_OP_CODE::CONNECTION_REFUSED)) {}

    ConnectionRefused::ConnectionRefused(Reason reason, const std::string& description) :
        Message(uint8_t(SERVICE_OP_CODE::CONNECTION_REFUSED)),
        m_Reason(reason), m_Description(description)
    {
        nlohmann::json root;
        root[TAG_REASON] = static_cast<int>(m_Reason);
        if (!m_Description.empty())
            root[TAG_DESCRIPTION] = m_Description;
        m_Data += root.dump();
    }

    bool ConnectionRefused::FromJSON(const nlohmann::json& root)
    {
        if (root.contains(TAG_REASON))
            m_Reason = static_cast<Reason>(root.at(TAG_REASON).get<int>());
        if (root.contains(TAG_DESCRIPTION))
            root.at(TAG_DESCRIPTION).get_to(m_Description);
        return true;
    }

    // =========================================================================
    // ConnectRequest — AMD-compatible HELLO connection request
    // =========================================================================

#if defined(_WIN32)
    static constexpr const char* PLATFORM = "Windows";
#elif defined(__APPLE__)
    static constexpr const char* PLATFORM = "iOS";
#elif defined(__ANDROID__) || defined(ANDROID)
    static constexpr const char* PLATFORM = "Android";
#elif defined(__linux)
    static constexpr const char* PLATFORM = "Linux";
#else
    static constexpr const char* PLATFORM = "Unknown";
#endif

    static constexpr const char* TAG_PROTOCOL_VERSION_LEGACY   = "ProtocolVersion";
    static constexpr const char* TAG_PROTOCOL_MIN_VERSION      = "ProtocolMinVersion";
    static constexpr const char* TAG_MAX_DGRAM_SIZE            = "MaxDatagramSize";
    static constexpr const char* TAG_HEADSET_DEVICE_ID         = "DeviceID";
    static constexpr const char* TAG_PLATFORM_INFO             = "PlatformInfo";
    static constexpr const char* TAG_OPTIONS                   = "Options";

    ConnectRequest::ConnectRequest() :
        Message(uint8_t(SERVICE_OP_CODE::HELLO))
    {
    }

    ConnectRequest::ConnectRequest(int32_t version, int32_t minVersion, const char* deviceID,
                                   size_t maxDatagramSize,
                                   const std::vector<VideoCodec>& videoCodecs,
                                   const std::vector<AudioCodec>& audioCodecs,
                                   void* /*properties*/) :
        Message(uint8_t(SERVICE_OP_CODE::HELLO)),
        m_ProtocolVersion(version),
        m_MinProtocolVersion(minVersion),
        m_MaxDatagramSize(maxDatagramSize),
        m_PlatformInfo(PLATFORM),
        m_VideoCodecs(videoCodecs),
        m_AudioCodecs(audioCodecs)
    {
        if (deviceID != nullptr)
        {
            m_DeviceID = deviceID;
        }

        nlohmann::json root;
        root[TAG_PROTOCOL_VERSION_LEGACY] = m_ProtocolVersion;
        root[TAG_PROTOCOL_MIN_VERSION]    = m_MinProtocolVersion;
        root[TAG_MAX_DGRAM_SIZE]          = static_cast<int32_t>(m_MaxDatagramSize);
        root[TAG_PLATFORM_INFO]           = m_PlatformInfo;

        if (!m_DeviceID.empty())
        {
            root[TAG_HEADSET_DEVICE_ID] = m_DeviceID;
        }

        // Serialize options with codec lists
        nlohmann::json options = nlohmann::json::object();

        if (!m_VideoCodecs.empty())
        {
            nlohmann::json vCodecsArr = nlohmann::json::array();
            for (const auto& vc : m_VideoCodecs)
            {
                nlohmann::json vcObj;
                vcObj[TAG_CODEC_NAME]    = vc.GetName();
                vcObj[TAG_CODEC_WIDTH]   = vc.GetResolution().width;
                vcObj[TAG_CODEC_HEIGHT]  = vc.GetResolution().height;
                vcObj[TAG_CODEC_FPS_NUM] = vc.GetFrameRate().num;
                vcObj[TAG_CODEC_FPS_DEN] = vc.GetFrameRate().den;
                vCodecsArr.push_back(vcObj);
            }
            options[TAG_VIDEO_CODECS] = vCodecsArr;
        }

        if (!m_AudioCodecs.empty())
        {
            nlohmann::json aCodecsArr = nlohmann::json::array();
            for (const auto& ac : m_AudioCodecs)
            {
                nlohmann::json acObj;
                acObj[TAG_CODEC_NAME]        = ac.GetName();
                acObj[TAG_CODEC_SAMPLE_RATE] = ac.GetSamplingRate();
                acObj[TAG_CODEC_CHANNELS]    = ac.GetChannels();
                acObj[TAG_CODEC_LAYOUT]      = ac.GetLayout();
                aCodecsArr.push_back(acObj);
            }
            options[TAG_AUDIO_CODECS] = aCodecsArr;
        }

        if (!options.empty())
        {
            root[TAG_OPTIONS] = options;
        }

        m_Data += root.dump();
    }

    bool ConnectRequest::FromJSON(const nlohmann::json& root)
    {
        m_ProtocolVersion    = root.value(TAG_PROTOCOL_VERSION_LEGACY, 3);
        m_MinProtocolVersion = root.value(TAG_PROTOCOL_MIN_VERSION, 3);
        m_MaxDatagramSize    = root.value(TAG_MAX_DGRAM_SIZE, 0);
        m_PlatformInfo       = root.value(TAG_PLATFORM_INFO, "");
        m_DeviceID           = root.value(TAG_HEADSET_DEVICE_ID, "");

        if (root.contains(TAG_OPTIONS) && root[TAG_OPTIONS].is_object())
        {
            const auto& options = root[TAG_OPTIONS];

            // Parse video codecs
            if (options.contains(TAG_VIDEO_CODECS) && options[TAG_VIDEO_CODECS].is_array())
            {
                m_VideoCodecs.clear();
                for (const auto& vcObj : options[TAG_VIDEO_CODECS])
                {
                    std::string name = vcObj.value(TAG_CODEC_NAME, "");
                    NSize res = NConstructSize(vcObj.value(TAG_CODEC_WIDTH, 0), vcObj.value(TAG_CODEC_HEIGHT, 0));
                    NRate fps = NConstructRate(vcObj.value(TAG_CODEC_FPS_NUM, 0u), vcObj.value(TAG_CODEC_FPS_DEN, 1u));
                    m_VideoCodecs.emplace_back(name, res, fps);
                }
            }

            // Parse audio codecs
            if (options.contains(TAG_AUDIO_CODECS) && options[TAG_AUDIO_CODECS].is_array())
            {
                m_AudioCodecs.clear();
                for (const auto& acObj : options[TAG_AUDIO_CODECS])
                {
                    std::string name = acObj.value(TAG_CODEC_NAME, "");
                    uint32_t sampleRate = acObj.value(TAG_CODEC_SAMPLE_RATE, 44100u);
                    uint32_t channels   = acObj.value(TAG_CODEC_CHANNELS, 2u);
                    uint32_t layout     = acObj.value(TAG_CODEC_LAYOUT, 3u);
                    m_AudioCodecs.emplace_back(name, sampleRate, channels, layout);
                }
            }

            // Parse remaining options as string key-value pairs
            for (auto it = options.begin(); it != options.end(); ++it)
            {
                if (it.key() != TAG_VIDEO_CODECS && it.key() != TAG_AUDIO_CODECS)
                {
                    if (it.value().is_string())
                    {
                        m_Options[it.key()] = it.value().get<std::string>();
                    }
                    else
                    {
                        m_Options[it.key()] = it.value().dump();
                    }
                }
            }
        }

        return true;
    }

    bool ConnectRequest::GetOption(const char* name, std::string& value) const
    {
        auto it = m_Options.find(name);
        if (it != m_Options.end())
        {
            value = it->second;
            return true;
        }
        return false;
    }

    bool ConnectRequest::GetOption(size_t optIdx, std::string& name, std::string& value) const
    {
        size_t idx = 0;
        for (auto it = m_Options.begin(); it != m_Options.end(); ++it, ++idx)
        {
            if (idx == optIdx)
            {
                name = it->first;
                value = it->second;
                return true;
            }
        }
        return false;
    }

    // =========================================================================
    // DiscoveryRequest — AMD-compatible DISCOVERY broadcast request
    // =========================================================================

    DiscoveryRequest::DiscoveryRequest() :
        Message(uint8_t(SERVICE_OP_CODE::DISCOVERY))
    {
    }

    DiscoveryRequest::DiscoveryRequest(int32_t version, int32_t minVersion, const char* deviceID,
                                       size_t maxDatagramSize, void* /*properties*/) :
        Message(uint8_t(SERVICE_OP_CODE::DISCOVERY)),
        m_ProtocolVersion(version),
        m_MinProtocolVersion(minVersion),
        m_MaxDatagramSize(maxDatagramSize),
        m_PlatformInfo(PLATFORM)
    {
        if (deviceID != nullptr)
        {
            m_DeviceID = deviceID;
        }

        nlohmann::json root;
        root[TAG_PROTOCOL_VERSION_LEGACY] = m_ProtocolVersion;
        root[TAG_PROTOCOL_MIN_VERSION]    = m_MinProtocolVersion;
        root[TAG_MAX_DGRAM_SIZE]          = static_cast<int32_t>(m_MaxDatagramSize);
        root[TAG_PLATFORM_INFO]           = m_PlatformInfo;

        if (!m_DeviceID.empty())
        {
            root[TAG_HEADSET_DEVICE_ID] = m_DeviceID;
        }

        m_Data += root.dump();
    }

    bool DiscoveryRequest::FromJSON(const nlohmann::json& root)
    {
        m_ProtocolVersion    = root.value(TAG_PROTOCOL_VERSION_LEGACY, 3);
        m_MinProtocolVersion = root.value(TAG_PROTOCOL_MIN_VERSION, 3);
        m_MaxDatagramSize    = root.value(TAG_MAX_DGRAM_SIZE, 0);
        m_PlatformInfo       = root.value(TAG_PLATFORM_INFO, "");
        m_DeviceID           = root.value(TAG_HEADSET_DEVICE_ID, "");
        return true;
    }

    // =========================================================================
    // HelloRefused — AMD-compatible connection refusal (simple)
    // =========================================================================

    HelloRefused::HelloRefused() :
        Message(uint8_t(SERVICE_OP_CODE::CONNECTION_REFUSED))
    {
        nlohmann::json root = nlohmann::json::object();
        m_Data += root.dump();
    }

    bool HelloRefused::FromJSON(const nlohmann::json& /*root*/)
    {
        return true;
    }

} // namespace nsdk::transport_nimbus
