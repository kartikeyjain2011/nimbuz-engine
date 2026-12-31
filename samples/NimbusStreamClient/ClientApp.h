// MIT License
//
// Copyright (c) 2025 NimbusPlay. All rights reserved.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

#pragma once

#include "ClientConfig.h"

#include "sdk/transports/transport-common/ClientTransport.h"
#include "sdk/video/VideoDispatcher.h"
#include "sdk/video/VideoReceiverPipelinePC.h"
#include "sdk/audio/AudioDispatcher.h"
#include "sdk/audio/AudioReceiverPipeline.h"
#include "sdk/util/pipeline/AVSynchronizer.h"
#include "sdk/util/stats/ClientStatsManager.h"
#include "sdk/controllers/client/ControllerManager.h"

#include <string>
#include <memory>
#include <mutex>
#include <atomic>

namespace nsdk
{
    // Forward declaration — defined in ClientApp.cpp
    class ConnectThread;

    class ClientApp
        : public transport_common::ClientTransport::ConnectionManagerCallback
    {
    public:
        typedef std::unique_ptr<ClientApp> Ptr;

    protected:
        ClientApp();

    public:
        virtual ~ClientApp();

        static ClientApp* GetInstance();

        virtual bool Init(int argc, const char** argv);
        virtual bool Terminate();

        virtual void RunMessageLoop() = 0;

        // ConnectionManagerCallback interface (REQ-1)
        void OnConnectionEstablished(const transport_common::ClientTransport::ServerDescriptor& server) override;
        void OnConnectionTerminated(transport_common::ClientTransport::ConnectionManagerCallback::TerminationReason reason) override;

    protected:
        virtual bool OnAppInit();
        virtual void OnAppTerminate();

        virtual bool InitNetwork();
        virtual void TerminateNetwork();

        virtual bool InitVideo();
        virtual void TerminateVideo();

        virtual bool InitAudio();
        virtual void TerminateAudio();

        virtual bool InitControllers();
        virtual void TerminateControllers();

        virtual bool InitStatistics();
        virtual void TerminateStatistics();

        virtual std::string GenerateDeviceID() const = 0;

        void ParseCommandLine(int argc, const char** argv);

    protected:
        static ClientApp*                                   m_instance;

        ClientConfig                                        m_config;
        bool                                                m_initialized = false;

        // AV synchronization (created in platform-specific OnAppInit)
        nsdk::util::AVSynchronizer::Ptr                     m_avSynchronizer;

        // Video pipeline (REQ-2)
        nsdk::video::VideoDispatcher::Ptr                   m_videoDispatcher;
        nsdk::video::VideoReceiverPipelinePC::Ptr           m_videoPipeline;
        void*                                               m_videoPresenter = nullptr;  // Platform-specific presenter
        uint32_t                                            m_presenterWidth = 0;
        uint32_t                                            m_presenterHeight = 0;

        // Audio pipeline (REQ-3)
        nsdk::audio::AudioDispatcher::Ptr                   m_audioDispatcher;
        nsdk::audio::AudioReceiverPipeline::Ptr             m_audioPipeline;
        nsdk::audio::AudioPresenter::Ptr                    m_audioPresenterPtr;
        void*                                               m_audioPresenter = nullptr;  // Legacy compat

        // Network (REQ-1)
        nsdk::transport_common::ClientTransport::Ptr        m_transport;
        std::unique_ptr<ConnectThread>                      m_connectThread;

        // Statistics (REQ-5)
        nsdk::util::ClientStatsManager::Ptr                 m_statsManager;

        // Controllers (REQ-4)
        nsdk::ctls::ControllerManager::Ptr                  m_controllerManager;
    };

} // namespace nsdk
