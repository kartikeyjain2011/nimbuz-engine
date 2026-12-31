// The website's player and its session pass, exactly as components/play/useRigStream.ts
// and the website backend's stream-token.service.ts produce them.
#include "../sdk/transports/transport-webrtc/StreamPass.h"

#ifdef __APPLE__
#include <CommonCrypto/CommonHMAC.h>
#endif
#include <iostream>

using namespace nsdk::transport_webrtc;
using Bytes = std::vector<uint8_t>;

namespace
{
    int g_failures = 0;

    void Expect(bool condition, const std::string& what)
    {
        if (condition) return;
        ++g_failures;
        std::cerr << "FAIL: " << what << "\n";
    }

    Bytes Floats(uint8_t type, float a, float b)
    {
        Bytes out{ type };
        webapp::detail::AppendFloat(out, a);
        webapp::detail::AppendFloat(out, b);
        return out;
    }

    void Input()
    {
        const auto encode = [](const char* json, bool hidden = false) { return webapp::EncodeInput(json, hidden); };
        Expect(encode(R"({"type":"input","kind":"key","action":"down","code":"KeyW"})") == Bytes{ 1, 0x57, 0, 0x11, 0 }, "W down");
        Expect(encode(R"({"type":"input","kind":"key","action":"up","code":"ArrowUp"})") == Bytes{ 2, 0x26, 0, 0x48, 1 }, "arrow up released, extended");
        Expect(encode(R"({"type":"input","kind":"key","action":"down","code":"AudioVolumeUp"})").empty(), "volume keys stay with the player's own system");
        Expect(encode(R"({"type":"input","kind":"mouse","action":"down","button":2})") == Bytes{ 5, 2 }, "right button");
        Expect(encode(R"({"type":"input","kind":"mouse","action":"up","button":9})").empty(), "unknown button");

        const char* move = R"({"type":"input","kind":"mouse","action":"move","x":0.25,"y":0.5,"dx":-12,"dy":3})";
        Expect(encode(move) == Floats(4, 0.25f, 0.5f), "a visible cursor follows the position");
        Expect(encode(move, true) == Floats(3, -12.0f, 3.0f), "a hidden cursor takes the movement");
        Expect(encode(R"({"type":"input","kind":"mouse","action":"move","x":7,"y":-1,"dx":0,"dy":0})") == Floats(4, 1.0f, 0.0f), "positions stay on the screen");
        Expect(encode(R"({"type":"input","kind":"mouse","action":"move","x":0.1,"y":0.1,"dx":0,"dy":0})", true).empty(), "no movement, no message");
        Expect(encode(R"({"type":"input","kind":"wheel","dx":0,"dy":120})") == Floats(7, 0.0f, -1.2f), "scrolling down");
        Expect(encode(R"({"type":"input","kind":"wheel","dx":0,"dy":4.000244140625})").size() == 9, "trackpads send fractions");
        for (const char* bad : { "", "{}", "[]", R"({"kind":"key"})", R"({"kind":"key","action":"down"})", R"({"kind":"mouse","action":"down"})", R"({"type":"input","kind":"touch","x":1})" })
            Expect(encode(bad).empty(), std::string("ignored: ") + bad);
    }

    void Sizes()
    {
        const auto is = [](const char* text, uint32_t w, uint32_t h) {
            const auto p = webapp::ParsePicture(text, 60);
            return p.width == w && p.height == h && p.fps == 60;
        };
        Expect(is("1080p", 1920, 1080) && is("1080", 1920, 1080) && is("720p", 1280, 720), "common names");
        Expect(is("1440p", 2560, 1440) && is("2160p", 3840, 2160) && is("4k", 3840, 2160), "larger names");
        Expect(is("3440x1440", 3440, 1440), "width x height");
        Expect(is("", 0, 0) && is("max", 0, 0) && is("9999999999", 0, 0) && is("5", 0, 0), "anything else is not a size");
        Expect(webapp::ParsePicture("1080p", -5).fps == 0 && webapp::ParsePicture("1080p", 1e9).fps == 0, "impossible frame rates");
    }

    void Candidate()
    {
        const std::string nested = R"({"type":"candidate","candidate":{"candidate":"candidate:1 1 UDP 1 1.2.3.4 5 typ host","sdpMid":"video0","sdpMLineIndex":0,"usernameFragment":"x"}})";
        Expect(webapp::JsonText(nested, "candidate") == "candidate:1 1 UDP 1 1.2.3.4 5 typ host", "candidate inside an object");
        Expect(webapp::JsonText(nested, "sdpMid") == "video0", "its media section");
        Expect(webapp::JsonText(R"({"type":"candidate","candidate":null})", "candidate").empty(), "end of candidates");
    }

    void Streams()
    {
        // From a real offer: only the sound is named.
        std::string sdp = "v=0\r\na=group:BUNDLE video0 audio1 application2\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96 97\r\nc=IN IP4 0.0.0.0\r\na=mid:video0\r\n"
            "m=audio 0 UDP/TLS/RTP/SAVPF 111\r\nc=IN IP4 0.0.0.0\r\n"
            "a=ssrc:2791879331 msid:user1120625568@host-1778eaa webrtctransceiver5\r\na=ssrc:2791879331 cname:user1\r\na=mid:audio1\r\n"
            "m=application 0 UDP/DTLS/SCTP webrtc-datachannel\r\nc=IN IP4 0.0.0.0\r\na=mid:application2\r\n";
        webapp::NameMediaStream(sdp);
        const std::string want = "v=0\r\na=group:BUNDLE video0 audio1 application2\r\n"
            "m=video 9 UDP/TLS/RTP/SAVPF 96 97\r\nc=IN IP4 0.0.0.0\r\na=msid:nimbuz video\r\na=mid:video0\r\n"
            "m=audio 0 UDP/TLS/RTP/SAVPF 111\r\nc=IN IP4 0.0.0.0\r\na=msid:nimbuz audio\r\n"
            "a=ssrc:2791879331 msid:nimbuz audio\r\na=ssrc:2791879331 cname:user1\r\na=mid:audio1\r\n"
            "m=application 0 UDP/DTLS/SCTP webrtc-datachannel\r\nc=IN IP4 0.0.0.0\r\na=mid:application2\r\n";
        Expect(sdp == want, "picture and sound share one stream");
        webapp::NameMediaStream(sdp);
        Expect(sdp == want, "naming twice changes nothing");
    }

#ifdef __APPLE__
    const std::string kSecret(40, 'x');

    std::string Mac(const std::string& text, const std::string& secret = kSecret)
    {
        std::string out(32, '\0');
        CCHmac(kCCHmacAlgSHA256, secret.data(), secret.size(), text.data(), text.size(), out.data());
        return out;
    }

    std::string Encode(const std::string& in)
    {
        static const char* kAlphabet = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";
        std::string out;
        uint32_t buffer = 0;
        int bits = 0;
        for (const unsigned char c : in)
        {
            buffer = (buffer << 8) | c;
            for (bits += 8; bits >= 6;) { bits -= 6; out += kAlphabet[(buffer >> bits) & 63]; }
        }
        if (bits > 0) out += kAlphabet[(buffer << (6 - bits)) & 63];
        return out;
    }

    void Pass()
    {
        PassRules rules;
        rules.nowSeconds = 1000;
        rules.isSignatureOf = [](const std::string& text, const std::string& mac) { return Mac(text) == mac; };
        StreamPass pass;
        const auto website = [](const std::string& json, const std::string& secret = kSecret) {
            const std::string body = Encode(json);
            return body + "." + Encode(Mac(body, secret));
        };
        const auto gateway = [](const std::string& text) { return Encode(text) + "." + Encode(Mac(text)); };
        const std::string json = R"({"sid":"s1","uid":"u1","vm":"vm1","res":"1080p","fps":60,"exp":1120})";

        Expect(ReadPass(website(json), rules, pass) == TicketResult::Valid && pass.sessionId == "s1" && pass.vm == "vm1" && pass.fromWebsite &&
                   pass.limit.width == 1920 && pass.limit.height == 1080 && pass.limit.fps == 60, "website pass with its plan");
        Expect(ReadPass(gateway("ses.with.dots.1120"), rules, pass) == TicketResult::Valid && pass.sessionId == "ses.with.dots" && !pass.fromWebsite &&
                   pass.limit.width == 0 && pass.limit.fps == 0, "gateway pass still works");

        Expect(ReadPass(website(json, std::string(40, 'y')), rules, pass) == TicketResult::BadSignature && pass.sessionId.empty(), "another secret");
        const std::string good = website(json);
        const std::string forged = Encode(R"({"sid":"s1","vm":"vm1","res":"2160p","fps":240,"exp":9000000000})") + good.substr(good.find('.'));
        Expect(ReadPass(forged, rules, pass) == TicketResult::BadSignature, "a better plan with an old signature");
        // The same signed text, presented as the other kind.
        Expect(ReadPass(Encode(good.substr(0, good.find('.'))) + good.substr(good.find('.')), rules, pass) != TicketResult::Valid, "website text as a gateway pass");
        Expect(ReadPass(website(R"({"sid":"s1","exp":999})"), rules, pass) == TicketResult::Expired, "expired");
        Expect(ReadPass(website(R"({"sid":"s1"})"), rules, pass) == TicketResult::Malformed, "never expires");
        Expect(ReadPass(website(R"({"exp":1120})"), rules, pass) == TicketResult::Malformed, "for no session");
        Expect(ReadPass(gateway("s1.soon"), rules, pass) == TicketResult::Malformed, "unreadable expiry");
        Expect(ReadPass("", rules, pass) == TicketResult::Missing, "no pass");
        for (const char* bad : { ".", "a.", ".b", "abc", "a!b.c", "e30.AAAA" })
            Expect(ReadPass(bad, rules, pass) == TicketResult::Malformed, std::string("malformed: ") + bad);

        rules.vm = "vm2";
        Expect(ReadPass(website(json), rules, pass) == TicketResult::SessionMismatch, "a pass for another VM");
        Expect(ReadPass(gateway("s1.1120"), rules, pass) == TicketResult::Valid, "a pass that names no VM");
        rules.vm = "vm1";
        rules.sessionId = "s2";
        Expect(ReadPass(website(json), rules, pass) == TicketResult::SessionMismatch, "a pass for another session");
    }
#endif
}

int main()
{
    Input();
    Sizes();
    Candidate();
    Streams();
#ifdef __APPLE__
    Pass();
#endif
    if (g_failures == 0) std::cout << "web_app_protocol_tests: all passed\n";
    return g_failures == 0 ? 0 : 1;
}
