// Run with tests/run.sh. Needs ffmpeg only to make and check sample videos; it is not part of the app.
#include "../recorder/core.h"
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
using namespace hc;
static int fails = 0, checks = 0;
#define CHECK(x) do { checks++; if (!(x)) { fails++; printf("FAIL line %d: %s\n", __LINE__, #x); } } while (0)
static Bytes load(const char* f) { std::ifstream i(f, std::ios::binary); return Bytes(std::istreambuf_iterator<char>(i), {}); }

int main(int argc, char** argv) {
    { // splitting H.264
        uint8_t d[] = {0,0,0,1,0x67,1,2,3,0,0,0,1,0x68,9,0,0,1,0x65,7,7,0};
        auto n = splitAnnexB(d, sizeof d); CHECK(n.size() == 3); CHECK(n[0].n == 4 && n[1].n == 2 && n[2].n == 3);
        Bytes s, p; auto k = makePacket(d, sizeof d, 5, s, p);
        CHECK(k.key && s.size() == 4 && p.size() == 2 && k.data.size() == 7 && k.data[3] == 3);
        CHECK(splitAnnexB(d, 0).empty());
    }
    for (int len : {15, 30, 60, 120}) { // the buffer keeps the asked length, never much more
        VideoRing r; r.setLength(len * SEC);
        for (int i = 0; i < 60 * 300; i++) {
            r.push({i * SEC / 60, i % 60 == 0, Bytes(10)});
            if (i > 60 * (len + 1)) { double s = r.seconds(); if (s < len - 0.05 || s > len + 1.05) { CHECK(!"length"); break; } }
        }
        auto q = r.snapshot(); CHECK(q.front()->key); CHECK(r.bytes() == q.size() * 10);
    }
    { VideoRing r; r.push({0, false, Bytes(5)}); CHECK(r.snapshot().empty()); r.push({1, true, Bytes(5)}); CHECK(r.snapshot().size() == 1);
      auto held = r.snapshot(); r.clear(); CHECK(held[0]->data.size() == 5 && r.bytes() == 0); }
    { // sound: gaps become silence, jitter is smoothed, old sound is not repeated
        AudioRing a(2); a.reset(1000 * SEC);
        std::vector<int16_t> one(480 * 2, 7);
        for (int i = 0; i < 100; i++) a.write(one.data(), 480, 1000 * SEC + i * SEC / 100 + (i % 3) * 20000);
        auto x = a.read(1000 * SEC, 1001 * SEC); CHECK(x.size() == 96000); bool ok = true; for (auto s : x) ok &= s == 7; CHECK(ok);
        a.write(one.data(), 480, 1000 * SEC + 15 * SEC / 10);
        x = a.read(1001 * SEC, 1002 * SEC); CHECK(x[0] == 0 && x[48000 - 2] == 0 && x[48000] == 7 && x[48000 + 960] == 0);
        a.write(one.data(), 480, 1010 * SEC);                        // long silence
        x = a.read(1008 * SEC + SEC / 10, 1011 * SEC); int64_t sum = 0; for (auto s : x) sum += s; CHECK(sum == 7 * 960);
        a.write(one.data(), 480, 1005 * SEC);                        // late data must not rewind
        x = a.read(1010 * SEC, 1010 * SEC + SEC / 100); CHECK(x[0] == 7 && x[959] == 7);
        AudioRing b(1); b.reset(0); b.write(nullptr, 48000 * 5, 0); CHECK(b.read(4 * SEC, 5 * SEC)[0] == 0);
    }
    { Hotkey h; CHECK(parseHotkey("Alt+F10", h) && h.mods == 1 && h.vk == 0x79); CHECK(parseHotkey("ctrl + shift + s", h) && h.mods == 6 && h.vk == 'S');
      CHECK(!parseHotkey("", h)); CHECK(!parseHotkey("Alt+", h)); CHECK(!parseHotkey("S", h)); CHECK(!parseHotkey("Alt+F99", h)); CHECK(!parseHotkey("A+B", h)); CHECK(parseHotkey("F9", h)); }
    { // still screens cost little, moving ones keep every frame, and there is a key frame every second
        VideoRing r; r.setLength(30 * SEC); Pacer p; int still = 0, moving = 0;
        for (int i = 0; i < 60 * 80; i++) {
            int64_t t = i * SEC / 60; bool fresh = i >= 60 * 40; if (!p.send(fresh, t)) continue;
            bool key = p.wantKey(t); p.sent(t, key); (fresh ? moving : still)++; r.push({t, key, Bytes(10)});
            if (i > 60 * 35) { double s = r.seconds(); if (s < 29.8 || s > 31.2) { CHECK(!"paced length"); break; } }
        }
        CHECK(still >= 398 && still <= 402); CHECK(moving == 60 * 40);
        Pacer q; q.skipStill = false; q.sent(0, true); CHECK(q.send(false, 1));
    }
    { AudioRing a(3); a.reset(0); std::vector<int16_t> one(480 * 2, 5); for (int i = 0; i < 1000; i++) { std::fill(one.begin(), one.end(), int16_t(i)); a.write(one.data(), 480, i * SEC / 100); if (i == 500) a.resize(8); }
      auto x = a.read(5 * SEC, 6 * SEC); CHECK(x[0] == 500 && x[960] == 501); x = a.read(3 * SEC, 4 * SEC); CHECK(x[0] == 300); a.resize(1); x = a.read(9 * SEC, 10 * SEC); CHECK(x[0] == 900 && x[95999] == 999); }
    { std::string j = "{\"v\":1,\"client_id\":\"123456789012345678\"}"; auto f = rpcFrame(0, j);   // example from Discord's documentation
      CHECK(f.size() == 8 + j.size() && f.substr(0, 4) == std::string(4, 0) && uint8_t(f[4]) == j.size() && f[5] == 0 && f.substr(8) == j); CHECK(rpcFrame(1, std::string(300, 'x')).substr(0, 8) == std::string("\1\0\0\0\x2c\1\0\0", 8)); }
    CHECK(discordId("123456789012345678") && !discordId("") && !discordId("12345678901234567a") && !discordId("1\",\"x\":\"345678901"));
    for (double s : {1.0, 5.0, 15.0, 30.0, 60.0, 120.0}) { auto p = sharePlan(s, DISCORD_BYTES); CHECK((p.bitrate + 160000) / 8.0 * s < 19e6); }
    CHECK(sharePlan(30, DISCORD_BYTES).maxHeight == 720 && sharePlan(10, DISCORD_BYTES).maxHeight == 1080 && sharePlan(120, DISCORD_BYTES).fps == 30);
    { std::vector<int16_t> a{30000, -30000, 5}, b{10000, -10000, 6}; mixInto(a, b); CHECK(a[0] == 32767 && a[1] == -32768 && a[2] == 11); }
    { std::vector<int16_t> p; for (int i = 0; i < 48000; i++) { p.push_back(int16_t(i / 48)); p.push_back(1); } auto a = slice(p, SEC, SEC + SEC / 10, SEC); CHECK(a.size() == 96000 && a[0] == 100 && a[2 * 43199] == 999 && a[2 * 43200] == 0);
      a = slice(p, SEC, SEC - SEC / 50, SEC / 10); CHECK(a[2 * 959 + 1] == 0 && a[2 * 960 + 1] == 1); }
    { // name tag: text gets bright, far pixels stay the same, nothing is drawn outside the box
        const int w = 40, h = 20; Bytes t(w * h, 0); for (int j = 8; j < 12; j++) for (int i = 14; i < 26; i++) t[size_t(j * w + i)] = 255;
        NameTag n; n.build(t, w, h, 2, 0.9); std::vector<uint8_t> f(100 * 60 * 3 / 2, 100); auto o = f; n.place(3, 100, 60, 4); CHECK(n.x == 56 && n.y == 36);
        n.draw(&f[size_t(n.y * 100 + n.x)], 100, &f[size_t(6000 + n.y / 2 * 100 + n.x)], 100);
        CHECK(f[size_t((n.y + 10) * 100 + n.x + 20)] > 200); CHECK(f[size_t((n.y + 6) * 100 + n.x + 20)] < 100); CHECK(std::abs(f[size_t(n.y * 100 + n.x)] - 100) <= 1);
        bool ok = true; for (int j = 0; j < 60; j++) for (int i = 0; i < 100; i++) if (i < n.x || j < n.y || i >= n.x + w || j >= n.y + h) ok &= f[size_t(j * 100 + i)] == o[size_t(j * 100 + i)]; CHECK(ok);
        for (int c = 0; c < 4; c++) { n.place(c, 100, 60, 4); CHECK(n.x >= 0 && n.x + w <= 100 && n.y >= 0 && n.y + h <= 60 && !(n.x & 1) && !(n.y & 1)); }
    }
    for (std::wstring s : {L"C:\\Users\\uabc1\\Vid", L"Zo\u00eb \u6e38 50%u", L"%u0041", L"plain"}) CHECK(iniUnpack(iniPack(s)) == s);
    CHECK(iniUnpack(L"C:\\Users\\me") == L"C:\\Users\\me"); CHECK(cleanTag(L"  a \n b  ") == L"a b" && cleanTag(std::wstring(50, L'x')).size() == 24);
    { // login helpers, with the official PKCE example (RFC 7636, appendix B)
        uint8_t d[] = {19,211,30,150,26,26,216,236,47,22,177,12,76,152,46,8,118,168,120,173,109,241,68,86,110,225,137,74,203,112,249,195};
        CHECK(base64(d, 32, true) == "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM"); CHECK(base64((const uint8_t*)"Ma", 2, false) == "TWE=" && base64((const uint8_t*)"M", 1, false) == "TQ==" && base64((const uint8_t*)"Man", 3, false) == "TWFu");
        auto c = parseCallback("GET /callback?code=ab%2Dc&state=x_y HTTP/1.1\r\nHost: a\r\n\r\n"); CHECK(c.valid && c.code == "ab-c" && c.state == "x_y");
        CHECK(!parseCallback("GET /favicon.ico HTTP/1.1").valid && !parseCallback("").valid && !parseCallback("POST /callback?code=1 HTTP/1.1").valid); c = parseCallback("GET /callback?error=access_denied&state=q HTTP/1.1"); CHECK(c.valid && c.code.empty() && c.state == "q");
        std::string j = "{\"clan\":{\"id\":\"9\",\"avatar\":\"no\"},\"id\":\"80351\",\"list\":[{\"username\":\"bad\"}],\"username\":\"nelly\",\"global_name\":\"Zo\\u00eb \\ud83c\\udfae \\\"x\\\"\",\"avatar\":null,\"n\":42}";
        CHECK(jsonTop(j, "id") == "80351"); CHECK(jsonTop(j, "username") == "nelly"); CHECK(jsonTop(j, "avatar").empty()); CHECK(jsonTop(j, "global_name") == "Zo\xc3\xab \xf0\x9f\x8e\xae \"x\""); CHECK(jsonTop(j, "n") == "42" && jsonTop(j, "nope").empty() && jsonTop("", "id").empty() && jsonTop("{\"id\":\"a\\", "id") == "a");
        CHECK(urlEncode("a b/:") == "a%20b%2F%3A");
    }
    { auto a = discordActivity(30, 0, 5, ""), b = discordActivity(120, 3, 5, "https://example.org"); CHECK(a.find("buttons") == std::string::npos && a.find("url") == std::string::npos && a.find("30 seconds") != std::string::npos);
      CHECK(b.find("{\"label\":\"Get Hindcut\",\"url\":\"https://example.org\"}") != std::string::npos && b.find("3 great moments saved") != std::string::npos && b.find("2 minutes") != std::string::npos); CHECK(discordActivity(30, 1, 5, "javascript:x").find("javascript") == std::string::npos);
      printf("%s\n%s\n", a.c_str(), b.c_str()); }
    { auto o = mixVolumes({1000, -1000, 30000}, 50, {100, 100, 30000}, 200); CHECK(o[0] == 700 && o[1] == -300 && o[2] == 32767); o = mixVolumes({500}, 100, {900}, 0); CHECK(o[0] == 500); }
    { auto c = cropFor(1920, 1080, 500); CHECK(c.w == 606 && c.x == 656); c = cropFor(1920, 1080, 1000); CHECK(c.x + c.w <= 1920 && c.x + c.w >= 1918); c = cropFor(1920, 1080, 0); CHECK(c.x == 0); c = cropFor(1920, 1080, -1); CHECK(c.x == 0 && c.w == 1920); c = cropFor(500, 1080, 500); CHECK(c.w == 500 && c.x == 0); }
    { VideoRing r; r.setLength(120 * SEC); for (int i = 0; i < 60 * 130; i++) r.push({i * SEC / 60, i % 60 == 0, Bytes(4)}); auto v = r.snapshot(); int64_t now = v.back()->time; keepLast(v, now, 30 * SEC); double s = double(now - v[0]->time) / SEC; CHECK(v[0]->key && s >= 30 && s <= 31.05); keepLast(v, now, 500 * SEC); CHECK(!v.empty()); }
    CHECK(quality(2).fps == 60 && quality(0).fps == 30 && quality(1).maxHeight == 720);
    CHECK(cleanName(L"Counter-Strike 2") == L"Counter-Strike 2"); CHECK(cleanName(L"a/b\\c:  d?. ") == L"a b c d"); CHECK(cleanName(L"???") == L"Clip"); CHECK(cleanName(std::wstring(200, L'x')).size() == 60);
    CHECK(jsonText("a\"b\\c\n") == "\"a\\\"b\\\\c\\u000a\"");
    { VideoRing r; for (int i = 0; i < 180; i++) r.push({i * SEC / 60, i % 60 == 0, Bytes(size_t(i / 60 + 1))}); auto v = r.perSecond(); CHECK(v.size() == 3 && v[0] == 60 && v[2] == 180); }
    CHECK(cleanLength(0) == 15 && cleanLength(30) == 30 && cleanLength(45) == 60 && cleanLength(999) == 120);
    if (argc == 4) { // real video + sound through the same path the app uses
        Bytes h264 = load(argv[1]), adts = load(argv[2]); Mp4Input m; m.width = 640; m.height = 360;
        VideoRing r; r.setLength(3 * SEC); Bytes au; int n = 0; int64_t base = 777 * SEC;
        auto flush = [&]{ if (!au.empty()) r.push(makePacket(au.data(), au.size(), base + n++ * SEC / 60, m.sps, m.pps)); au.clear(); };
        for (auto& x : splitAnnexB(h264.data(), h264.size())) { if ((x.p[0] & 31) == 9) flush(); put32(au, 1); au.insert(au.end(), x.p, x.p + x.n); }
        flush();
        m.video = r.snapshot(); m.endTime = base + n * SEC / 60; m.asc = {0x11, 0x90};
        for (size_t i = 0; i + 7 < adts.size();) { size_t l = size_t((adts[i+3] & 3) << 11 | adts[i+4] << 3 | adts[i+5] >> 5); if (m.aac.size() < 150) m.aac.push_back(Bytes(adts.begin() + long(i) + 7, adts.begin() + long(i + l))); i += l; }
        m.extra = {{"Hindcut game", m.aac}, {"Hindcut mic", {m.aac.begin(), m.aac.begin() + 100}}};
        auto out = writeMp4(m); CHECK(!out.empty()); std::ofstream(argv[3], std::ios::binary).write((char*)out.data(), long(out.size()));
        printf("frames in clip: %zu\n", m.video.size());
    }
    CHECK(writeMp4({}).empty());
    printf("%d checks, %d failed\n", checks, fails); return fails != 0;
}
