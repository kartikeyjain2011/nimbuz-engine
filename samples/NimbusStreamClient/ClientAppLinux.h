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

#ifndef _WIN32

#include "ClientApp.h"

#include <cuda.h>

#include <X11/Xlib.h>
#include <X11/extensions/XInput2.h>

namespace nsdk
{
    class ClientAppLinux : public ClientApp
    {
    public:
        explicit ClientAppLinux(const char** cmdLine);
        virtual ~ClientAppLinux() override;

        virtual void RunMessageLoop() override;

    protected:
        virtual bool OnAppInit() override;
        virtual void OnAppTerminate() override;

        virtual bool InitControllers() override;

        virtual std::string GenerateDeviceID() const override;

    private:
        bool InitX11Window();
        void TerminateX11Window();

        bool InitCUDA();
        void TerminateCUDA();

        void InitPresenter();
        void TerminatePresenter();

        void ProcessX11Event(XEvent& event);

    private:
        Display*    m_display       = nullptr;
        Window      m_window        = 0;
        Atom        m_wmDeleteWindow = 0;
        int         m_xiOpcode      = 0;

        // CUDA context for NVDEC decode (same pattern as ServerAppLinux)
        CUcontext   m_cudaContext   = nullptr;
    };

} // namespace nsdk

#endif
