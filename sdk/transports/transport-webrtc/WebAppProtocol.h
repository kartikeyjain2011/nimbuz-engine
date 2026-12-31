// The website's player (components/play/useRigStream.ts) talks JSON over the
// signaling socket and opens no DataChannels. This turns its messages into the
// ones the server already handles, so input has one validation and injection path.
//
//   page -> server  {"type":"hello","session":ID,"token":PASS,"resolution":"1080p","fps":60}
//                   {"type":"answer","sdp":SDP}
//                   {"type":"candidate","candidate":{"candidate":C,"sdpMid":M,"sdpMLineIndex":0}}
//                   {"type":"input","kind":"key","action":"down"|"up","code":"KeyW"}
//                   {"type":"input","kind":"mouse","action":"down"|"up","button":0}
//                   {"type":"input","kind":"mouse","action":"move","x":0..1,"y":0..1,"dx":px,"dy":px}
//                   {"type":"input","kind":"wheel","dx":px,"dy":px}
//   server -> page  {"type":"offer","sdp":SDP}, {"type":"candidate","candidate":{...}},
//                   {"type":"error","message":TEXT}
//
// Header-only and free of platform code, so it can be tested anywhere.
// MIT License - Copyright (c) 2025 NimbusPlay
#pragma once

#include "InputMessageTypes.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <locale>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace nsdk::transport_webrtc::webapp
{
    namespace detail
    {
        // Start of the value of `key`. The same text can also be a value, or a key
        // with another kind of value: {"type":"candidate","candidate":{"candidate":"..."}}.
        template <typename IsStart>
        size_t FindValue(const std::string& json, const char* key, IsStart isStart)
        {
            const std::string quoted = "\"" + std::string(key) + "\"";
            for (size_t at = json.find(quoted); at != std::string::npos; at = json.find(quoted, at + 1))
            {
                size_t value = json.find_first_not_of(" \t\r\n", at + quoted.size());
                if (value == std::string::npos || json[value] != ':') continue;
                value = json.find_first_not_of(" \t\r\n", value + 1);
                if (value != std::string::npos && isStart(json[value])) return value;
            }
            return std::string::npos;
        }

        inline void AppendFloat(std::vector<uint8_t>& out, float value)
        {
            uint32_t bits = 0;
            std::memcpy(&bits, &value, sizeof(bits));
            for (int i = 0; i < 4; ++i) out.push_back(static_cast<uint8_t>(bits >> (8 * i)));
        }
    }

    // For short values without escapes: names, ids, sizes.
    inline std::string JsonText(const std::string& json, const char* key)
    {
        const size_t start = detail::FindValue(json, key, [](char c) { return c == '"'; });
        if (start == std::string::npos) return {};
        const size_t end = json.find('"', start + 1);
        return end == std::string::npos ? std::string() : json.substr(start + 1, end - start - 1);
    }

    inline std::optional<double> JsonNumber(const std::string& json, const char* key)
    {
        const size_t start = detail::FindValue(json, key, [](char c) { return c == '-' || (c >= '0' && c <= '9'); });
        if (start == std::string::npos) return std::nullopt;
        std::istringstream text(json.substr(start, 32));
        text.imbue(std::locale::classic());
        double value = 0.0;
        return (text >> value) && std::isfinite(value) ? std::optional<double>(value) : std::nullopt;
    }

    struct Picture
    {
        uint32_t width = 0;   // 0 = not given
        uint32_t height = 0;
        uint32_t fps = 0;
    };

    // "1080", "1080p", "4k" and "1920x1080" are all in use.
    inline Picture ParsePicture(const std::string& size, double fps)
    {
        Picture picture;
        if (fps >= 1.0 && fps <= 1000.0) picture.fps = static_cast<uint32_t>(fps);

        std::istringstream text(size);
        text.imbue(std::locale::classic());
        uint32_t first = 0, second = 0;
        char separator = 0;
        if (!(text >> first)) return picture;
        const bool pair = (text >> separator) && (separator == 'x' || separator == 'X') && (text >> second);
        if (!pair)
        {
            second = first == 4 && (separator == 'k' || separator == 'K') ? 2160 : first;
            first = second * 16 / 9;
        }
        if (first < 320 || second < 240 || first > 7680 || second > 7680) return picture;
        picture.width = first & ~1u;
        picture.height = second & ~1u;
        return picture;
    }

    struct Key
    {
        const char* code;     // W3C KeyboardEvent.code: the physical key
        uint8_t     virtualKey;
        uint8_t     scanCode; // Set 1; 0 = inject by virtual key
        bool        extended; // E0 prefix
    };

    // Same table as WINDOWS_SCAN_CODES in frontend/web-app/lib/streamInput.ts.
    inline constexpr Key kKeys[] = {
        { "Escape", 0x1b, 0x01, false }, { "Digit1", 0x31, 0x02, false }, { "Digit2", 0x32, 0x03, false },
        { "Digit3", 0x33, 0x04, false }, { "Digit4", 0x34, 0x05, false }, { "Digit5", 0x35, 0x06, false },
        { "Digit6", 0x36, 0x07, false }, { "Digit7", 0x37, 0x08, false }, { "Digit8", 0x38, 0x09, false },
        { "Digit9", 0x39, 0x0a, false }, { "Digit0", 0x30, 0x0b, false }, { "Minus", 0xbd, 0x0c, false },
        { "Equal", 0xbb, 0x0d, false }, { "Backspace", 0x08, 0x0e, false }, { "Tab", 0x09, 0x0f, false },
        { "KeyQ", 0x51, 0x10, false }, { "KeyW", 0x57, 0x11, false }, { "KeyE", 0x45, 0x12, false },
        { "KeyR", 0x52, 0x13, false }, { "KeyT", 0x54, 0x14, false }, { "KeyY", 0x59, 0x15, false },
        { "KeyU", 0x55, 0x16, false }, { "KeyI", 0x49, 0x17, false }, { "KeyO", 0x4f, 0x18, false },
        { "KeyP", 0x50, 0x19, false }, { "BracketLeft", 0xdb, 0x1a, false },
        { "BracketRight", 0xdd, 0x1b, false }, { "Enter", 0x0d, 0x1c, false },
        { "ControlLeft", 0xa2, 0x1d, false }, { "KeyA", 0x41, 0x1e, false }, { "KeyS", 0x53, 0x1f, false },
        { "KeyD", 0x44, 0x20, false }, { "KeyF", 0x46, 0x21, false }, { "KeyG", 0x47, 0x22, false },
        { "KeyH", 0x48, 0x23, false }, { "KeyJ", 0x4a, 0x24, false }, { "KeyK", 0x4b, 0x25, false },
        { "KeyL", 0x4c, 0x26, false }, { "Semicolon", 0xba, 0x27, false }, { "Quote", 0xde, 0x28, false },
        { "Backquote", 0xc0, 0x29, false }, { "ShiftLeft", 0xa0, 0x2a, false },
        { "Backslash", 0xdc, 0x2b, false }, { "KeyZ", 0x5a, 0x2c, false }, { "KeyX", 0x58, 0x2d, false },
        { "KeyC", 0x43, 0x2e, false }, { "KeyV", 0x56, 0x2f, false }, { "KeyB", 0x42, 0x30, false },
        { "KeyN", 0x4e, 0x31, false }, { "KeyM", 0x4d, 0x32, false }, { "Comma", 0xbc, 0x33, false },
        { "Period", 0xbe, 0x34, false }, { "Slash", 0xbf, 0x35, false }, { "ShiftRight", 0xa1, 0x36, false },
        { "NumpadMultiply", 0x6a, 0x37, false }, { "AltLeft", 0xa4, 0x38, false },
        { "Space", 0x20, 0x39, false }, { "CapsLock", 0x14, 0x3a, false }, { "F1", 0x70, 0x3b, false },
        { "F2", 0x71, 0x3c, false }, { "F3", 0x72, 0x3d, false }, { "F4", 0x73, 0x3e, false },
        { "F5", 0x74, 0x3f, false }, { "F6", 0x75, 0x40, false }, { "F7", 0x76, 0x41, false },
        { "F8", 0x77, 0x42, false }, { "F9", 0x78, 0x43, false }, { "F10", 0x79, 0x44, false },
        { "NumLock", 0x90, 0x45, false }, { "ScrollLock", 0x91, 0x46, false }, { "Numpad7", 0x67, 0x47, false },
        { "Numpad8", 0x68, 0x48, false }, { "Numpad9", 0x69, 0x49, false },
        { "NumpadSubtract", 0x6d, 0x4a, false }, { "Numpad4", 0x64, 0x4b, false },
        { "Numpad5", 0x65, 0x4c, false }, { "Numpad6", 0x66, 0x4d, false }, { "NumpadAdd", 0x6b, 0x4e, false },
        { "Numpad1", 0x61, 0x4f, false }, { "Numpad2", 0x62, 0x50, false }, { "Numpad3", 0x63, 0x51, false },
        { "Numpad0", 0x60, 0x52, false }, { "NumpadDecimal", 0x6e, 0x53, false }, { "F11", 0x7a, 0x57, false },
        { "F12", 0x7b, 0x58, false }, { "IntlBackslash", 0xe2, 0x56, false },
        { "ControlRight", 0xa3, 0x1d, true }, { "AltRight", 0xa5, 0x38, true },
        { "NumpadEnter", 0x0d, 0x1c, true }, { "NumpadDivide", 0x6f, 0x35, true },
        { "Insert", 0x2d, 0x52, true }, { "Delete", 0x2e, 0x53, true }, { "Home", 0x24, 0x47, true },
        { "End", 0x23, 0x4f, true }, { "PageUp", 0x21, 0x49, true }, { "PageDown", 0x22, 0x51, true },
        { "ArrowUp", 0x26, 0x48, true }, { "ArrowDown", 0x28, 0x50, true }, { "ArrowLeft", 0x25, 0x4b, true },
        { "ArrowRight", 0x27, 0x4d, true }, { "MetaLeft", 0x5b, 0x5b, true }, { "MetaRight", 0x5c, 0x5c, true },
        { "ContextMenu", 0x5d, 0x5d, true }, { "PrintScreen", 0x2c, 0x37, true }, { "Pause", 0x13, 0, false },
        { "F13", 0x7c, 0x64, false }, { "F14", 0x7d, 0x65, false }, { "F15", 0x7e, 0x66, false },
        { "F16", 0x7f, 0x67, false }, { "F17", 0x80, 0x68, false }, { "F18", 0x81, 0x69, false },
        { "F19", 0x82, 0x6a, false }, { "F20", 0x83, 0x6b, false }, { "F21", 0x84, 0x6c, false },
        { "F22", 0x85, 0x6d, false }, { "F23", 0x86, 0x6e, false }, { "F24", 0x87, 0x76, false },
        { "NumpadEqual", 0x92, 0x59, false }, { "NumpadComma", 0xc2, 0x7e, false },
        { "IntlRo", 0xc1, 0x73, false }, { "IntlYen", 0xdc, 0x7d, false }, { "KanaMode", 0x15, 0x70, false },
        { "Convert", 0x1c, 0x79, false }, { "NonConvert", 0x1d, 0x7b, false }, { "Lang1", 0x15, 0x72, false },
        { "Lang2", 0x19, 0x71, false }, { "MediaTrackPrevious", 0xb1, 0x10, true },
        { "MediaTrackNext", 0xb0, 0x19, true }, { "MediaPlayPause", 0xb3, 0x22, true },
        { "MediaStop", 0xb2, 0x24, true },
    };

    // The binary form of one input message; empty when it is not a valid one.
    // `cursorHidden`: the game has hidden the cursor and steers with mouse
    // movement, so a position on the screen would mean nothing to it.
    inline std::vector<uint8_t> EncodeInput(const std::string& json, bool cursorHidden)
    {
        const std::string kind = JsonText(json, "kind");
        const std::string action = JsonText(json, "action");
        const bool down = action == "down";
        const auto number = [&json](const char* key) { return static_cast<float>(JsonNumber(json, key).value_or(0.0)); };

        if (kind == "key" && (down || action == "up"))
        {
            const std::string code = JsonText(json, "code");
            const auto key = std::find_if(std::begin(kKeys), std::end(kKeys),
                                          [&code](const Key& k) { return code == k.code; });
            if (key == std::end(kKeys)) return {};
            return { down ? InputMsgType::KEY_DOWN : InputMsgType::KEY_UP, key->virtualKey, 0, key->scanCode,
                     static_cast<uint8_t>(key->extended ? 1 : 0) };
        }

        if (kind == "mouse" && (down || action == "up"))
        {
            const double button = JsonNumber(json, "button").value_or(-1.0);
            if (button < 0.0 || button > 4.0) return {};
            return { down ? InputMsgType::MOUSE_BUTTON_DOWN : InputMsgType::MOUSE_BUTTON_UP,
                     static_cast<uint8_t>(button) };
        }

        std::vector<uint8_t> out;
        if (kind == "mouse" && action == "move")
        {
            const float x = number(cursorHidden ? "dx" : "x");
            const float y = number(cursorHidden ? "dy" : "y");
            if (cursorHidden && x == 0.0f && y == 0.0f) return {};
            out.push_back(cursorHidden ? InputMsgType::MOUSE_MOVE_REL : InputMsgType::MOUSE_MOVE_ABS);
            detail::AppendFloat(out, cursorHidden ? x : std::clamp(x, 0.0f, 1.0f));
            detail::AppendFloat(out, cursorHidden ? y : std::clamp(y, 0.0f, 1.0f));
        }
        else if (kind == "wheel")
        {
            // Browsers report pixels, about 100 per notch and positive when
            // scrolling down; Windows counts notches upwards.
            constexpr float kPixelsPerNotch = 100.0f;
            out.push_back(InputMsgType::MOUSE_WHEEL);
            detail::AppendFloat(out, number("dx") / kPixelsPerNotch);
            detail::AppendFloat(out, -number("dy") / kPixelsPerNotch);
        }
        return out;
    }

    // Puts picture and sound into one MediaStream. webrtcbin names only the sound,
    // and a page that plays `event.streams[0]` then has sound but no picture.
    inline void NameMediaStream(std::string& sdp)
    {
        const std::string stream = "nimbuz";
        std::string out, track;
        bool named = true; // nothing to name before the first m= line
        size_t at = 0;
        while (at < sdp.size())
        {
            const size_t next = sdp.find('\n', at);
            const size_t end = next == std::string::npos ? sdp.size() : next + 1;
            std::string line = sdp.substr(at, end - at);
            at = end;

            if (line.rfind("m=", 0) == 0)
            {
                track = line.rfind("m=video", 0) == 0 ? "video" : line.rfind("m=audio", 0) == 0 ? "audio" : "";
                named = track.empty();
            }
            else if (line.rfind("a=", 0) == 0 && !track.empty())
            {
                // Attributes follow c= and b= (RFC 8866 section 5).
                if (!named) out += "a=msid:" + stream + " " + track + "\r\n";
                named = true;
                if (line.rfind("a=msid:", 0) == 0) continue;
                if (const size_t msid = line.find(" msid:"); line.rfind("a=ssrc:", 0) == 0 && msid != std::string::npos)
                    line = line.substr(0, msid) + " msid:" + stream + " " + track + "\r\n";
            }
            out += line;
        }
        sdp = std::move(out);
    }
}
