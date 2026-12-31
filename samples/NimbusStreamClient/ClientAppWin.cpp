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

#ifdef _WIN32

#define WIN32_LEAN_AND_MEAN
#define _CRT_SECURE_NO_WARNINGS

#include "ClientAppWin.h"

#include "sdk/controllers/client/win/WinMouseCapture.h"
#include "sdk/controllers/client/win/WinKeyboardCapture.h"
#include "sdk/controllers/client/win/WinGamepadCapture.h"
#include "sdk/controllers/client/win/WinTouchCapture.h"

#include <iostream>
#include <objbase.h>

#pragma comment(lib, "imm32.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "xinput.lib")

namespace nsdk
{

LRESULT CALLBACK ClientAppWin::WndProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
{
    LRESULT result = 0;
    ClientAppWin* instance = static_cast<ClientAppWin*>(ClientApp::GetInstance());

    switch (message)
    {
    case WM_PAINT:
        {
            PAINTSTRUCT ps = {};
            BeginPaint(hWnd, &ps);
            EndPaint(hWnd, &ps);
        }
        break;

    case WM_CREATE:
        result = DefWindowProc(hWnd, message, wParam, lParam);
        if (instance != nullptr)
        {
            instance->InitPresenter(hWnd);
        }
        break;

    case WM_CLOSE:
        if (instance != nullptr)
        {
            instance->Terminate();
        }
        result = DefWindowProc(hWnd, message, wParam, lParam);
        break;

    case WM_DESTROY:
        PostQuitMessage(0);
        break;

    case WM_SIZE:
        result = DefWindowProc(hWnd, message, wParam, lParam);
        if (instance != nullptr)
        {
            instance->m_presenterWidth = LOWORD(lParam);
            instance->m_presenterHeight = HIWORD(lParam);
        }
        break;

    default:
        if (instance != nullptr)
        {
            MSG msg = {};
            msg.message = message;
            msg.wParam = wParam;
            msg.lParam = lParam;
            msg.hwnd = hWnd;
            if (instance->ProcessMessage(msg) == true)
            {
                return 0;
            }
        }
        result = DefWindowProc(hWnd, message, wParam, lParam);
    }
    return result;
}

ClientAppWin::ClientAppWin(HINSTANCE hInstance, int nCmdShow, const wchar_t* cmdLine)
    : m_hInstance(hInstance)
    , m_nCmdShow(nCmdShow)
    , m_cmdLine(cmdLine ? cmdLine : L"")
{
}

ClientAppWin::~ClientAppWin()
{
    Terminate();
}

bool ClientAppWin::OnAppInit()
{
    if (ClientApp::OnAppInit() != true)
    {
        return false;
    }

    // Attach or allocate console for debug output
    if (FALSE == AttachConsole(ATTACH_PARENT_PROCESS))
    {
        AllocConsole();
    }
    freopen("CONOUT$", "w", stdout);
    freopen("CONOUT$", "w", stderr);

    // TODO: Initialize DX11 context for NVDEC decode and presentation
    //
    // DX11 initialization:
    //   1. D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, ...)
    //   2. Query IDXGIDevice → IDXGIAdapter to verify NVIDIA GPU
    //   3. Create swap chain for presentation window

    static constexpr LPCWSTR szWindowClass = L"NIMBUS_STREAM_CLIENT";
    static constexpr LPCWSTR szTitle = L"NimbusStream Client";

    WNDCLASSEXW wcex = {};
    wcex.cbSize = sizeof(WNDCLASSEX);
    wcex.style = CS_HREDRAW | CS_VREDRAW;
    wcex.lpfnWndProc = WndProc;
    wcex.hInstance = m_hInstance;
    wcex.hCursor = LoadCursor(NULL, IDC_ARROW);
    wcex.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wcex.lpszClassName = szWindowClass;

    RegisterClassExW(&wcex);

    HWND hWnd = CreateWindowW(
        szWindowClass, szTitle,
        m_config.fullscreen ? WS_POPUP : WS_OVERLAPPEDWINDOW,
        0, 0, 1920, 1080,
        nullptr, nullptr, m_hInstance, nullptr);

    if (hWnd == NULL)
    {
        std::cerr << "[NimbusStreamClient] Failed to create window\n";
        return false;
    }

    m_hWnd = hWnd;
    ShowWindow(hWnd, m_nCmdShow);
    UpdateWindow(hWnd);
    ImmAssociateContext(hWnd, NULL);

    RECT clientRect = {};
    GetClientRect(hWnd, &clientRect);
    m_presenterWidth = static_cast<uint32_t>(clientRect.right - clientRect.left);
    m_presenterHeight = static_cast<uint32_t>(clientRect.bottom - clientRect.top);

    std::cerr << "[NimbusStreamClient] Win32 window created: "
              << m_presenterWidth << "x" << m_presenterHeight << "\n";
    return true;
}

void ClientAppWin::OnAppTerminate()
{
    TerminatePresenter();
    m_hWnd = NULL;
    ClientApp::OnAppTerminate();
}

void ClientAppWin::InitPresenter(HWND hWnd)
{
    // TODO: Create DX11 video presenter with swap chain
    //
    // Presentation pipeline:
    //   1. Create IDXGISwapChain1 with DXGI_SWAP_EFFECT_FLIP_DISCARD
    //   2. Create render target view from swap chain back buffer
    //   3. NVDEC decoded frames → copy to back buffer → Present()
    //
    // For lowest latency:
    //   - Use DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT
    //   - SetMaximumFrameLatency(1)

    // TODO: Create WASAPI audio presenter
    //   IAudioClient::Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK, ...)

    // TODO: Create AV synchronizer
    //   m_avSynchronizer = nsdk::util::AVSynchronizer::Ptr(new nsdk::util::AVSynchronizer(...));

    std::cerr << "[NimbusStreamClient] DX11 presenter: stub initialized\n";
}

void ClientAppWin::TerminatePresenter()
{
    m_avSynchronizer.reset();
    m_audioPresenter = nullptr;
    m_videoPresenter = nullptr;
}

bool ClientAppWin::ProcessMessage(MSG msg)
{
    bool handled = false;

    // Forward Win32 messages to the controller manager, which dispatches to
    // each capture controller's ProcessMessage (AMD pattern). The capture
    // controllers translate Win32 messages to nsdk input events:
    //   - WinMouseCapture:    WM_INPUT (raw/relative) + WM_*BUTTON* + WM_MOUSEMOVE
    //   - WinKeyboardCapture: WM_KEYDOWN/WM_KEYUP/WM_SYSKEYDOWN/WM_SYSKEYUP
    //   - WinTouchCapture:    WM_TOUCH
    // and send them through the client transport to the server's injectors.
    if (m_controllerManager != nullptr)
    {
        handled = m_controllerManager->ProcessMessage(&msg);
    }

    return handled;
}

void ClientAppWin::RunMessageLoop()
{
    std::cerr << "[NimbusStreamClient] Entering Win32 message loop...\n";

    MSG msg = {};
    while (GetMessage(&msg, NULL, 0, 0))
    {
        TranslateMessage(&msg);
        DispatchMessage(&msg);
        if (msg.message == WM_QUIT)
        {
            break;
        }
    }

    std::cerr << "[NimbusStreamClient] Message loop exited\n";
}

bool ClientAppWin::InitControllers()
{
    if (ClientApp::InitControllers() != true)
    {
        return false;
    }

    if (m_controllerManager == nullptr)
    {
        return false;
    }

    // AMD pattern (SimpleStreamingClientWin): create the platform capture
    // controllers and register them with the ControllerManager. They translate
    // Win32 window messages (routed via ProcessMessage) into nsdk input events
    // and send them through the client transport to the server's injectors.
    //   WinMouseCapture    — WM_INPUT raw/relative mouse (FPS) + buttons + wheel
    //   WinKeyboardCapture — WM_KEYDOWN/UP scancode + modifier tracking
    //   WinGamepadCapture  — XInput poll (axes/triggers/buttons), up to 4 pads
    //   WinTouchCapture    — WM_TOUCH multi-touch
    auto mouse = std::make_shared<ctls::WinMouseCapture>(
        m_controllerManager, m_hWnd, m_config.relativeMouseCapture);
    m_controllerManager->AddController(mouse);

    auto keyboard = std::make_shared<ctls::WinKeyboardCapture>(m_controllerManager);
    m_controllerManager->AddController(keyboard);

    // XInput supports up to XUSER_MAX_COUNT (4) controllers. Each is polled in
    // its Update() from the ControllerManager sensor/update thread; an
    // unconnected slot reports DISCONNECTED until a pad is plugged in.
    for (DWORD i = 0; i < XUSER_MAX_COUNT; ++i)
    {
        auto gamepad = std::make_shared<ctls::WinGamepadCapture>(m_controllerManager, i);
        m_controllerManager->AddController(gamepad);
    }

    auto touch = std::make_shared<ctls::WinTouchCapture>(m_controllerManager, m_hWnd);
    m_controllerManager->AddController(touch);

    std::cerr << "[NimbusStreamClient] Windows controllers: raw mouse + keyboard, "
              << XUSER_MAX_COUNT << "x XInput gamepad, WM_TOUCH\n";
    return true;
}

std::string ClientAppWin::GenerateDeviceID() const
{
    GUID guid = {};
    CoCreateGuid(&guid);

    char guidStr[64] = {};
    snprintf(guidStr, sizeof(guidStr),
        "%08lx-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x",
        guid.Data1, guid.Data2, guid.Data3,
        guid.Data4[0], guid.Data4[1], guid.Data4[2], guid.Data4[3],
        guid.Data4[4], guid.Data4[5], guid.Data4[6], guid.Data4[7]);

    return std::string(guidStr);
}

} // namespace nsdk

#endif // _WIN32
