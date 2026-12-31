/*
 * NimbusStream SDK — Enterprise Linux uinput Keyboard Injector Implementation
 *
 * AMD ref: controllers/server/lnx/KeyboardControllerLnxSvr.cpp
 * GFN ref: NVIDIA GeForce NOW uinput keyboard injection
 * Linux kernel ref: Documentation/input/event-codes.rst, input/uinput.rst
 *
 * Enterprise-grade implementation:
 *   1. Full KEY_ESC through KEY_MAX registration
 *   2. Windows VK → Linux keycode via ScancodeTable
 *   3. Kernel timestamps via clock_gettime(CLOCK_MONOTONIC)
 *   4. MSC_SCAN emission for raw-input applications (SDL, Proton games)
 *   5. EV_REP configuration for proper key repeat behavior
 *   6. Non-blocking writes with EAGAIN retry
 *   7. Automatic key release on destroy (anti-stuck-key)
 *   8. Proper device identity (BUS_USB, keyboard-like vendor/product)
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#if defined(__linux__) && !defined(__ANDROID__)

#include "UinputKeyboardInjector.h"
#include "../../tbls/ScancodeTable.h"
#include "NLog.h"

#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#include <time.h>
#include <cstring>

#include <linux/uinput.h>
#include <linux/input-event-codes.h>

namespace
{
    static constexpr const char* LOG_TAG = "UinputKeyboardInjector";
}

namespace nsdk::ctls::svr
{
    // =========================================================================
    // Constructor
    // =========================================================================

    UinputKeyboardInjector::UinputKeyboardInjector(ControllerManagerPtr pControllerManager)
        : KeyboardController(pControllerManager)
    {
        if (!CreateDevice())
        {
            NLog::Error(LOG_TAG, "Failed to create uinput keyboard device — "
                        "keyboard injection will be unavailable. "
                        "Check /dev/uinput permissions.");
        }
    }

    // =========================================================================
    // Destructor — release all held keys before destroying device
    // =========================================================================

    UinputKeyboardInjector::~UinputKeyboardInjector()
    {
        // Release all currently held keys to prevent stuck keys
        // after session disconnect. This is critical for cloud gaming:
        // if the user holds W (walk forward) and disconnects, the game
        // would keep receiving the key-down event forever.
        //
        // NOTE: ReleaseKeyboardScanCodes() calls SendKeyboardScanCode()
        // which is a virtual method. Calling virtual methods in destructors
        // is normally UB, but since UinputKeyboardInjector is the most-derived
        // class, the vtable still points to our implementation at this point.
        // The base class KeyboardController::~KeyboardController() does NOT
        // call this (it was fixed to avoid the pure-virtual-call crash).
        if (m_deviceCreated)
        {
            ReleaseKeyboardScanCodes();
        }

        DestroyDevice();
    }

    // =========================================================================
    // CreateDevice — set up virtual keyboard via /dev/uinput
    //
    // Registers all standard keys (KEY_ESC through KEY_MAX) so any
    // keycode can be injected. Also enables EV_REP for proper key
    // repeat behavior (the kernel handles repeat timing, not us).
    // =========================================================================

    bool UinputKeyboardInjector::CreateDevice()
    {
        m_fd = open("/dev/uinput", O_WRONLY | O_NONBLOCK);
        if (m_fd < 0)
        {
            NLog::Error(LOG_TAG, "Cannot open /dev/uinput: %s (errno=%d)",
                        strerror(errno), errno);
            return false;
        }

        // Enable EV_KEY for all standard keys
        if (ioctl(m_fd, UI_SET_EVBIT, EV_KEY) < 0) goto fail;
        for (int i = 1; i < KEY_MAX; ++i)
        {
            ioctl(m_fd, UI_SET_KEYBIT, i);
            // Ignore errors for individual keys — some may not be valid
        }

        // Enable EV_MSC for scancode passthrough
        // Games using SDL_SCANCODE or raw input read MSC_SCAN events
        if (ioctl(m_fd, UI_SET_EVBIT, EV_MSC) < 0) goto fail;
        if (ioctl(m_fd, UI_SET_MSCBIT, MSC_SCAN) < 0) goto fail;

        // Enable EV_REP for kernel-managed key repeat
        // The kernel generates EV_KEY events with value=2 (repeat) automatically.
        // This matches physical keyboard behavior and is expected by games.
        if (ioctl(m_fd, UI_SET_EVBIT, EV_REP) < 0) goto fail;

        // Enable EV_LED for LED state synchronization
        // Caps Lock, Num Lock, Scroll Lock indicators
        if (ioctl(m_fd, UI_SET_EVBIT, EV_LED) < 0) goto fail;
        ioctl(m_fd, UI_SET_LEDBIT, LED_CAPSL);
        ioctl(m_fd, UI_SET_LEDBIT, LED_NUML);
        ioctl(m_fd, UI_SET_LEDBIT, LED_SCROLLL);

        // Device identity — looks like a standard USB keyboard
        {
            struct uinput_setup setup = {};
            std::strncpy(setup.name, "NimbusStream Virtual Keyboard",
                         UINPUT_MAX_NAME_SIZE - 1);
            setup.id.bustype = BUS_USB;
            setup.id.vendor  = 0x046D;  // Logitech vendor ID
            setup.id.product = 0xC549;  // Unique product ID
            setup.id.version = 0x0001;
            if (ioctl(m_fd, UI_DEV_SETUP, &setup) < 0) goto fail;
        }

        if (ioctl(m_fd, UI_DEV_CREATE) < 0) goto fail;

        // Brief delay for udev enumeration
        usleep(50000);

        m_deviceCreated = true;
        NLog::Info(LOG_TAG, "Virtual keyboard created: full 256-key, "
                   "MSC_SCAN, EV_REP, LED sync");
        return true;

    fail:
        NLog::Error(LOG_TAG, "uinput ioctl failed: %s (errno=%d)",
                    strerror(errno), errno);
        close(m_fd);
        m_fd = -1;
        return false;
    }

    // =========================================================================
    // DestroyDevice
    // =========================================================================

    void UinputKeyboardInjector::DestroyDevice()
    {
        if (m_fd >= 0)
        {
            ioctl(m_fd, UI_DEV_DESTROY);
            close(m_fd);
            m_fd = -1;
            m_deviceCreated = false;
            NLog::Info(LOG_TAG, "Virtual keyboard destroyed");
        }
    }

    // =========================================================================
    // EmitEvent — write input_event with kernel timestamp
    // =========================================================================

    void UinputKeyboardInjector::EmitEvent(uint16_t type, uint16_t code, int32_t value)
    {
        if (m_fd < 0) return;

        struct input_event ev = {};

        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        ev.input_event_sec = ts.tv_sec;
        ev.input_event_usec = ts.tv_nsec / 1000;

        ev.type = type;
        ev.code = code;
        ev.value = value;

        ssize_t written = write(m_fd, &ev, sizeof(ev));
        if (written < 0 && errno == EAGAIN)
        {
            usleep(100);
            written = write(m_fd, &ev, sizeof(ev));
        }

        if (written < 0 && errno != EAGAIN)
        {
            NLog::Error(LOG_TAG, "write() failed: %s (errno=%d, type=%u, code=%u)",
                        strerror(errno), errno, type, code);
        }
    }

    // =========================================================================
    // SendKeyboardScanCode — inject key press/release
    //
    // AMD format: int64_t key = VK_code | (scancode << 16) | DEVICE_KEYBOARD_UP
    //   Lower 16 bits: Windows Virtual Key code
    //   Bit 32 (0x100000000): key release flag (DEVICE_KEYBOARD_UP)
    //
    // We convert the Windows VK to a Linux keycode via ScancodeTable,
    // then emit:
    //   1. MSC_SCAN with the Windows scancode (for raw-input apps)
    //   2. EV_KEY with the Linux keycode and press/release state
    //   3. SYN_REPORT to flush
    //
    // The InsertKeyboardScanCode() call in the base class tracks held keys
    // for automatic release on disconnect.
    // =========================================================================

    void UinputKeyboardInjector::SendKeyboardScanCode(int64_t key)
    {
        if (m_fd < 0) return;

        // Track key state for anti-stuck-key
        InsertKeyboardScanCode(key);

        // Extract Windows VK code and press/release state
        uint16_t winVK = static_cast<uint16_t>(key & 0xFFFF);
        bool isUp = (key & static_cast<int64_t>(DEVICE_KEYBOARD_UP)) != 0;

        // Convert Windows VK → Linux keycode
        uint16_t linuxKeycode = ScancodeTable::WindowsVKToLinux(winVK);
        if (linuxKeycode == 0)
        {
            // No mapping found — log at debug level (some VK codes are Windows-only)
            return;
        }

        // Emit scancode for raw-input applications (SDL, Proton/Wine games)
        // The scancode is the Windows VK code — games that use DirectInput
        // through Proton/Wine expect Windows scancodes in MSC_SCAN.
        EmitEvent(EV_MSC, MSC_SCAN, static_cast<int32_t>(winVK));

        // Emit key event: 0 = release, 1 = press
        EmitEvent(EV_KEY, linuxKeycode, isUp ? 0 : 1);

        // Flush
        EmitEvent(EV_SYN, SYN_REPORT, 0);
    }

    // =========================================================================
    // SendKeyboardCharacter — Unicode character injection
    //
    // uinput doesn't support direct Unicode character injection.
    // For Unicode input, the application should use:
    //   - XTest with XKeysymToKeycode (X11)
    //   - XDG RemoteDesktop portal NotifyKeyboardKeysym (Wayland)
    //   - ibus/fcitx input method framework
    //
    // For cloud gaming, this is rarely needed — games use scancodes,
    // not Unicode characters. Text input in chat/search uses the
    // browser's own input handling.
    // =========================================================================

    void UinputKeyboardInjector::SendKeyboardCharacter(uint32_t /*unicodeChar*/)
    {
        // Not supported via uinput — use XTest or input method framework
        // for Unicode character injection if needed.
    }

} // namespace nsdk::ctls::svr

#endif
