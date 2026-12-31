/*
 * NimbusStream SDK — Apple GameController Gamepad Capture (Client)
 * AMD ref: controllers/client/<plat>/GameController<Plat>.h
 * Namespace: nsdk::ctls
 *
 * Captures a physical or virtual game controller on iOS / iPadOS / tvOS /
 * macOS / visionOS via Apple's GameController framework (GCController +
 * GCExtendedGamepad). This is the Apple-native equivalent of the Windows
 * XInput capture (WinGamepadCapture) and the Linux evdev capture
 * (EvdevGamepadCapture).
 *
 * Bluetooth and USB controllers (Xbox Wireless, DualSense/DualShock 4,
 * Switch Pro, MFi pads) are all surfaced by GameController as a GCController
 * with an `extendedGamepad` profile — Apple's HID/Bluetooth stack does the
 * pairing and enumeration. We do NOT touch CoreBluetooth/BLE GATT: a game
 * controller is a HID device, not a custom GATT peripheral. (Verified
 * against developer.apple.com/documentation/gamecontroller/gcextendedgamepad
 * and "Discovering game controllers".)
 *
 * Events are normalised to the SDK's canonical control IDs (UserInput.cpp:
 *   /in/js/l/val, /in/js/r/val   (Float2D, +Y up)
 *   /in/tr/l/val, /in/tr/r/val   (float 0..1)
 *   /in/a/click .. /in/dpad/*    (bool)
 * ) and pushed through GameControllerBase::FireEvent -> ControllerManager ->
 * ClientTransport, exactly like every other native capture. The server's
 * GameController::ProcessInputEvent injects them to the virtual X360 / DS4 pad.
 *
 * MIT License — Copyright (c) 2025 NimbusPlay
 */

#pragma once

#ifdef __APPLE__

#include "../GameController.h"

namespace nsdk::ctls
{
    class AppleGamepadCapture : public GameControllerBase
    {
    public:
        AppleGamepadCapture(ControllerManagerPtr pControllerManager, int32_t index);
        virtual ~AppleGamepadCapture();

        // Wire the GCExtendedGamepad valueChangedHandler to this capture.
        // `gcController` is an unretained (__bridge) GCController*. The
        // AppleInputManager owns the controller lifecycle and destroys this
        // capture on GCControllerDidDisconnect, so an unowned pointer is safe.
        void AttachController(void* gcController);
        void DetachController();

        // ControllerBase / GameControllerBase overrides
        void Update() override {}                 // event-driven, no polling
        bool ProcessInputEvent(const char* eventID, const CtlEvent& event) override;
        void OnConnectionEstablished() override;
        void OnConnectionTerminated() override;

        Float2D GetLeftStick() const override;
        Float2D GetRightStick() const override;
        float   GetLeftTrigger() const override;
        float   GetRightTrigger() const override;
        bool    IsButtonDown(int button) const override;
        CTRL_DEVICE_STATE GetState() const override;

    private:
        // Called from the GameController valueChangedHandler block (in the .mm).
        // Reads the whole extended-gamepad state, diffs against the cached
        // state, and fires a CtlEvent for each changed element.
        void OnGamepadValueChanged(void* extendedGamepad);

        void* m_pController = nullptr;     // unretained GCController*

        // Cached normalised state (for diffing + accessor queries)
        Float2D m_LeftStick{0.0f, 0.0f};
        Float2D m_RightStick{0.0f, 0.0f};
        float   m_LeftTrigger  = 0.0f;
        float   m_RightTrigger = 0.0f;
        uint32_t m_ButtonMask  = 0;        // bit layout == XUSB wButtons
        bool     m_bConnected  = false;
    };

} // namespace nsdk::ctls

#endif // __APPLE__
