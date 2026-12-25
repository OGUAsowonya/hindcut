// Hindcut core: the parts that do not need Windows, so they can be tested anywhere.
// All times are in 100-nanosecond units ("ticks"), the unit Windows uses.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace hc {
using Bytes = std::vector<uint8_t>;
constexpr int64_t SEC = 10'000'000;
constexpr int RATE = 48000, CH = 2;

// ---------- H.264 helpers ----------
struct Nal { const uint8_t* p; size_t n; };

inline std::vector<Nal> splitAnnexB(const uint8_t* d, size_t n) {
    std::vector<Nal> out;
    auto next = [&](size_t i) { for (; i + 3 <= n; i++) if (!d[i] && !d[i+1] && d[i+2] == 1) return i; return n; };
    size_t s = next(0);
    while (s < n) {
        size_t b = s + 3, e = next(b), t = e;
        while (t > b && d[t-1] == 0) t--;           // zeros before the next start code
        if (t > b) out.push_back({d + b, t - b});
        s = e;
    }
    return out;
}

inline void put32(Bytes& b, uint32_t v) { for (int s = 24; s >= 0; s -= 8) b.push_back(uint8_t(v >> s)); }

struct Packet { int64_t time; bool key; Bytes data; };
using PacketPtr = std::shared_ptr<const Packet>;

// Turns encoder output into MP4 style (length-prefixed) and picks out SPS/PPS.
inline Packet makePacket(const uint8_t* d, size_t n, int64_t time, Bytes& sps, Bytes& pps) {
    Packet p{time, false, {}};
    p.data.reserve(n + 16);
    for (auto& x : splitAnnexB(d, n)) {
        int type = x.p[0] & 31;
        if (type == 7) { sps.assign(x.p, x.p + x.n); continue; }
        if (type == 8) { pps.assign(x.p, x.p + x.n); continue; }
        if (type == 9) continue;
        if (type == 5) p.key = true;
        put32(p.data, uint32_t(x.n));
        p.data.insert(p.data.end(), x.p, x.p + x.n);
    }
    return p;
}

// ---------- The rolling buffer of compressed video ----------
class VideoRing {
public:
    void setLength(int64_t t) { std::lock_guard g(m); keep = t; }
    void push(Packet p) {
        if (p.data.empty()) return;
        std::lock_guard g(m);
        if (q.empty() && !p.key) return;            // a clip can only start on a key frame
        bytes_ += p.data.size();
        if (p.key) keys.push_back(p.time);
        int64_t now = p.time;
        q.push_back(std::make_shared<const Packet>(std::move(p)));
        while (keys.size() > 1 && keys[1] <= now - keep) {   // drop whole groups that are too old
            keys.pop_front();
            do { bytes_ -= q.front()->data.size(); q.pop_front(); } while (!q.front()->key);
        }
    }
    std::vector<PacketPtr> snapshot() { std::lock_guard g(m); return {q.begin(), q.end()}; }
    void clear() { std::lock_guard g(m); q.clear(); keys.clear(); bytes_ = 0; }
    size_t bytes() { std::lock_guard g(m); return bytes_; }
    // Size of each second in the buffer, oldest first. A busy second is bigger than a still one.
    std::vector<uint32_t> perSecond() {
        std::lock_guard g(m); std::vector<uint32_t> v;
        for (auto& p : q) { if (p->key) v.push_back(0); v.back() += uint32_t(p->data.size()); }
        return v;
    }
    double seconds() { std::lock_guard g(m); return q.empty() ? 0 : double(q.back()->time - q.front()->time) / SEC; }
private:
    std::mutex m; std::deque<PacketPtr> q; std::deque<int64_t> keys;
    int64_t keep = 30 * SEC; size_t bytes_ = 0;
};

// ---------- Rolling sound buffer ----------
// Sound is placed by its timestamp. Windows sends nothing while it is quiet, so gaps are silence.
class AudioRing {
public:
    explicit AudioRing(int seconds) : cap(int64_t(seconds) * RATE), buf(size_t(cap) * CH) {}
    void resize(int seconds) {                       // keeps the newest sound that still fits
        std::lock_guard g(m); int64_t n = int64_t(seconds) * RATE; if (n == cap) return;
        std::vector<int16_t> b(size_t(n) * CH);
        for (int64_t i = std::max<int64_t>(0, end - std::min(n, cap)); i < end; i++) for (int c = 0; c < CH; c++) b[size_t(i % n) * CH + size_t(c)] = buf[size_t(i % cap) * CH + size_t(c)];
        buf.swap(b); cap = n;
    }
    void reset(int64_t t0) { std::lock_guard g(m); origin = t0; end = 0; std::fill(buf.begin(), buf.end(), 0); }
    void write(const int16_t* s, int64_t frames, int64_t time) {   // s == nullptr means silence
        std::lock_guard g(m);
        int64_t at = toFrames(time);
        int64_t diff = at - end;
        if (diff > -SLACK && diff < SLACK) at = end;               // small timing jitter: keep it seamless
        if (at < end) { int64_t cut = end - at; if (cut >= frames) return; if (s) s += cut * CH; frames -= cut; at = end; }
        if (at < 0) { int64_t cut = -at; if (cut >= frames) return; if (s) s += cut * CH; frames -= cut; at = 0; }
        for (int64_t i = std::max(end, at - cap); i < at; i++) put(i, 0, 0);
        for (int64_t i = 0; i < frames; i++) s ? put(at + i, s[i*2], s[i*2+1]) : put(at + i, 0, 0);
        end = at + frames;
    }
    std::vector<int16_t> read(int64_t from, int64_t to) {
        std::lock_guard g(m);
        int64_t a = toFrames(from), b = std::max(a, toFrames(to));
        std::vector<int16_t> out(size_t(b - a) * CH);
        for (int64_t i = a; i < b; i++)
            if (i >= 0 && i < end && i >= end - cap) {
                out[size_t(i - a) * 2] = buf[size_t(i % cap) * 2];
                out[size_t(i - a) * 2 + 1] = buf[size_t(i % cap) * 2 + 1];
            }
        return out;
    }
private:
    static constexpr int64_t SLACK = RATE / 20;     // 50 ms
    int64_t toFrames(int64_t t) const { return (t - origin) * RATE / SEC; }
    void put(int64_t i, int16_t l, int16_t r) { size_t k = size_t(i % cap) * 2; buf[k] = l; buf[k+1] = r; }
    std::mutex m; int64_t cap, origin = 0, end = 0; std::vector<int16_t> buf;
};

// ---------- MP4 writer ----------
struct Mp4Input {
    int width = 0, height = 0;
    Bytes sps, pps;
    std::vector<PacketPtr> video;
    int64_t endTime = 0;                 // when the last frame stops being shown
    std::vector<Bytes> aac;              // raw AAC frames, 1024 samples each
    Bytes asc;                           // AAC settings
    int aacPriming = 1024;               // samples the encoder adds at the start
    int aacBitrate = 160000;
    // Game and microphone apart, so their volume can be changed later. Players ignore these and play the main track.
    struct Extra { std::string name; std::vector<Bytes> aac; }; std::vector<Extra> extra;
};

namespace mp4 {
struct W {
    Bytes b;
    void u8(int v) { b.push_back(uint8_t(v)); }
    void u16(int v) { u8(v >> 8); u8(v); }
    void u32(uint32_t v) { put32(b, v); }
    void z(int n) { b.insert(b.end(), size_t(n), 0); }
    void s(const char* t) { b.insert(b.end(), t, t + strlen(t)); }
    void raw(const Bytes& x) { b.insert(b.end(), x.begin(), x.end()); }
    template <class F> void box(const char* t, F f) {
        size_t at = b.size(); u32(0); s(t); f();
        uint32_t n = uint32_t(b.size() - at);
        for (int i = 0; i < 4; i++) b[at + size_t(i)] = uint8_t(n >> (24 - 8 * i));
    }
    void matrix() { for (uint32_t v : {0x10000u,0u,0u,0u,0x10000u,0u,0u,0u,0x40000000u}) u32(v); }
};
struct Track {
    bool video; uint32_t scale; std::vector<uint32_t> dur, size; std::vector<uint32_t> sync;
    std::vector<uint32_t> chunkFirst; std::vector<uint64_t> chunkOff;   // offsets inside mdat
    uint64_t total() const { uint64_t t = 0; for (auto d : dur) t += d; return t; }
};
}

inline Bytes writeMp4(const Mp4Input& in) {
    using namespace mp4;
    if (in.video.empty() || in.sps.size() < 4 || in.pps.empty()) return {};
    const int64_t t0 = in.video[0]->time;
    auto v90 = [&](int64_t t) { return uint64_t((t - t0) * 9 / 1000); };
    Track v{true, 90000, {}, {}, {}, {}, {}}, a{false, RATE, {}, {}, {}, {}, {}};
    for (size_t i = 0; i < in.video.size(); i++) {
        int64_t next = i + 1 < in.video.size() ? in.video[i+1]->time : std::max(in.endTime, in.video[i]->time + SEC / 60);
        v.dur.push_back(uint32_t(std::max<uint64_t>(1, v90(next) - v90(in.video[i]->time))));
        v.size.push_back(uint32_t(in.video[i]->data.size()));
        if (in.video[i]->key) v.sync.push_back(uint32_t(i + 1));
    }
    for (auto& f : in.aac) { a.dur.push_back(1024); a.size.push_back(uint32_t(f.size())); }
    std::vector<Track> ex; for (auto& e : in.extra) { Track t{false, RATE, {}, {}, {}, {}, {}}; for (auto& f : e.aac) { t.dur.push_back(1024); t.size.push_back(uint32_t(f.size())); } ex.push_back(t); }
    std::vector<size_t> ei(ex.size()); auto extraLeft = [&] { for (size_t k = 0; k < ex.size(); k++) if (ei[k] < in.extra[k].aac.size()) return true; return false; };

    // Media data, one second of video then one second of sound, so players do not need to seek.
    Bytes data; size_t vi = 0, ai = 0;
    for (int64_t s = 1; vi < in.video.size() || ai < in.aac.size() || extraLeft(); s++) {
        if (vi < in.video.size() && in.video[vi]->time - t0 < s * SEC) {
            v.chunkFirst.push_back(uint32_t(vi)); v.chunkOff.push_back(data.size());
            while (vi < in.video.size() && in.video[vi]->time - t0 < s * SEC) { auto& d = in.video[vi++]->data; data.insert(data.end(), d.begin(), d.end()); }
        }
        if (ai < in.aac.size() && int64_t(ai) * 1024 < s * RATE) {
            a.chunkFirst.push_back(uint32_t(ai)); a.chunkOff.push_back(data.size());
            while (ai < in.aac.size() && int64_t(ai) * 1024 < s * RATE) { auto& d = in.aac[ai++]; data.insert(data.end(), d.begin(), d.end()); }
        }
        for (size_t k = 0; k < ex.size(); k++) { auto& f = in.extra[k].aac; if (ei[k] >= f.size() || int64_t(ei[k]) * 1024 >= s * RATE) continue;
            ex[k].chunkFirst.push_back(uint32_t(ei[k])); ex[k].chunkOff.push_back(data.size()); while (ei[k] < f.size() && int64_t(ei[k]) * 1024 < s * RATE) { auto& d = f[ei[k]++]; data.insert(data.end(), d.begin(), d.end()); } }
    }
    const uint32_t movieMs = uint32_t(v.total() / 90);

    auto build = [&](uint64_t base) {
        W w;
        w.box("ftyp", [&]{ w.s("isom"); w.u32(512); w.s("isomiso2avc1mp41"); });
        w.box("moov", [&]{
            w.box("mvhd", [&]{ w.u32(0); w.z(8); w.u32(1000); w.u32(movieMs); w.u32(0x10000); w.u16(0x100); w.z(10); w.matrix(); w.z(24); w.u32(uint32_t(3 + ex.size())); });
            auto track = [&](const Track& t, uint32_t id, const char* name, bool on) {
                w.box("trak", [&]{
                    w.box("tkhd", [&]{ w.u32(on ? 3 : 2); w.z(8); w.u32(id); w.u32(0); w.u32(movieMs); w.z(8); w.u16(0); w.u16(t.video ? 0 : 1); w.u16(t.video ? 0 : 0x100); w.u16(0); w.matrix();
                        w.u32(t.video ? uint32_t(in.width) << 16 : 0); w.u32(t.video ? uint32_t(in.height) << 16 : 0); });
                    if (!t.video) w.box("edts", [&]{ w.box("elst", [&]{ w.u32(0); w.u32(1); w.u32(movieMs); w.u32(uint32_t(in.aacPriming)); w.u32(0x10000); }); });
                    w.box("mdia", [&]{
                        w.box("mdhd", [&]{ w.u32(0); w.z(8); w.u32(t.scale); w.u32(uint32_t(t.total())); w.u16(0x55c4); w.u16(0); });
                        w.box("hdlr", [&]{ w.u32(0); w.u32(0); w.s(t.video ? "vide" : "soun"); w.z(12); w.s(name); w.u8(0); });
                        w.box("minf", [&]{
                            if (t.video) w.box("vmhd", [&]{ w.u32(1); w.z(8); }); else w.box("smhd", [&]{ w.u32(0); w.z(4); });
                            w.box("dinf", [&]{ w.box("dref", [&]{ w.u32(0); w.u32(1); w.box("url ", [&]{ w.u32(1); }); }); });
                            w.box("stbl", [&]{
                                w.box("stsd", [&]{ w.u32(0); w.u32(1);
                                    if (t.video) w.box("avc1", [&]{
                                        w.z(6); w.u16(1); w.z(16); w.u16(in.width); w.u16(in.height); w.u32(0x480000); w.u32(0x480000); w.u32(0); w.u16(1); w.z(32); w.u16(24); w.u16(0xffff);
                                        w.box("avcC", [&]{ w.u8(1); w.u8(in.sps[1]); w.u8(in.sps[2]); w.u8(in.sps[3]); w.u8(0xff); w.u8(0xe1);
                                            w.u16(int(in.sps.size())); w.raw(in.sps); w.u8(1); w.u16(int(in.pps.size())); w.raw(in.pps);
                                            if (in.sps[1] == 100) { w.u8(0xfd); w.u8(0xf8); w.u8(0xf8); w.u8(0); } });
                                        w.box("colr", [&]{ w.s("nclx"); w.u16(1); w.u16(1); w.u16(1); w.u8(0); });
                                    });
                                    else w.box("mp4a", [&]{
                                        w.z(6); w.u16(1); w.z(8); w.u16(CH); w.u16(16); w.z(4); w.u32(uint32_t(RATE) << 16);
                                        w.box("esds", [&]{ int n = int(in.asc.size()); w.u32(0);
                                            w.u8(3); w.u8(23 + n); w.u16(0); w.u8(0);
                                            w.u8(4); w.u8(15 + n); w.u8(0x40); w.u8(0x15); w.z(3); w.u32(uint32_t(in.aacBitrate)); w.u32(uint32_t(in.aacBitrate));
                                            w.u8(5); w.u8(n); w.raw(in.asc); w.u8(6); w.u8(1); w.u8(2); });
                                    });
                                });
                                w.box("stts", [&]{ std::vector<std::pair<uint32_t,uint32_t>> r; for (auto d : t.dur) { if (!r.empty() && r.back().second == d) r.back().first++; else r.push_back({1, d}); }
                                    w.u32(0); w.u32(uint32_t(r.size())); for (auto& x : r) { w.u32(x.first); w.u32(x.second); } });
                                if (t.video) w.box("stss", [&]{ w.u32(0); w.u32(uint32_t(t.sync.size())); for (auto x : t.sync) w.u32(x); });
                                w.box("stsc", [&]{ w.u32(0); w.u32(uint32_t(t.chunkFirst.size())); for (size_t i = 0; i < t.chunkFirst.size(); i++) {
                                    uint32_t e = i + 1 < t.chunkFirst.size() ? t.chunkFirst[i+1] : uint32_t(t.size.size()); w.u32(uint32_t(i + 1)); w.u32(e - t.chunkFirst[i]); w.u32(1); } });
                                w.box("stsz", [&]{ w.u32(0); w.u32(0); w.u32(uint32_t(t.size.size())); for (auto x : t.size) w.u32(x); });
                                w.box("stco", [&]{ w.u32(0); w.u32(uint32_t(t.chunkOff.size())); for (auto x : t.chunkOff) w.u32(uint32_t(base + x)); });
                            });
                        });
                    });
                });
            };
            track(v, 1, "Hindcut", true);
            if (!in.aac.empty()) track(a, 2, "Hindcut", true);
            for (size_t k = 0; k < ex.size(); k++) if (!in.extra[k].aac.empty()) track(ex[k], uint32_t(3 + k), in.extra[k].name.c_str(), false);
        });
        w.u32(uint32_t(data.size() + 8)); w.s("mdat");
        return w.b;
    };
    Bytes out = build(0);
    out = build(out.size());
    out.insert(out.end(), data.begin(), data.end());
    return out;
}

// ---------- Saving work ----------
// Decides whether a frame is worth encoding. A still screen only needs a few frames a second.
struct Pacer {
    int64_t lastSent = INT64_MIN / 2, lastKey = INT64_MIN / 2;
    bool skipStill = true;                           // only allowed when key frames can be requested by time
    bool send(bool fresh, int64_t t) const { return fresh || !skipStill || t - lastSent >= SEC / 10 - SEC / 1000; }
    bool wantKey(int64_t t) const { return t - lastKey >= SEC - SEC / 200; }
    void sent(int64_t t, bool key) { lastSent = t; if (key) lastKey = t; }
};

// ---------- Settings ----------
struct Quality { int maxHeight, fps, bitrate; };
inline Quality quality(int level) { return level >= 2 ? Quality{1080, 60, 16'000'000} : level == 1 ? Quality{720, 60, 9'000'000} : Quality{720, 30, 5'000'000}; }
struct Hotkey { unsigned mods = 0, vk = 0; };   // mods: 1 Alt, 2 Ctrl, 4 Shift, 8 Win (same as Windows)
inline bool parseHotkey(const std::string& text, Hotkey& out) {
    Hotkey h; std::string part;
    auto take = [&]() {
        std::string p; for (char c : part) if (c != ' ' && c != '\t') p += char(toupper((unsigned char)c));
        part.clear();
        if (p == "ALT") h.mods |= 1; else if (p == "CTRL" || p == "CONTROL") h.mods |= 2;
        else if (p == "SHIFT") h.mods |= 4; else if (p == "WIN") h.mods |= 8;
        else if (h.vk) return false;
        else if (p.size() == 1 && isalnum((unsigned char)p[0])) h.vk = (unsigned char)p[0];
        else if (p.size() >= 2 && p.size() <= 3 && p[0] == 'F' && isdigit((unsigned char)p[1]) && (p.size() == 2 || isdigit((unsigned char)p[2]))) {
            int n = atoi(p.c_str() + 1); if (n < 1 || n > 24) return false; h.vk = unsigned(0x6F + n);
        } else return false;
        return true;
    };
    for (char c : text) { if (c == '+') { if (!take()) return false; } else part += c; }
    if (!take() || !h.vk) return false;
    if (!h.mods && h.vk < 0x70) return false;      // a bare letter would break typing
    out = h; return true;
}
// Makes a window title safe to use as a file name.
inline std::wstring cleanName(std::wstring s) {
    std::wstring o;
    for (wchar_t c : s) { if (c < 32 || wcschr(L"<>:\"/\\|?*%#", c)) c = L' '; if (c == L' ' && (o.empty() || o.back() == L' ')) continue; o += c; }
    if (o.size() > 60) o.resize(60);
    while (!o.empty() && (o.back() == L' ' || o.back() == L'.')) o.pop_back();
    return o.empty() ? L"Clip" : o;
}
inline std::string jsonText(const std::string& s) {
    std::string o = "\""; char b[8];
    for (unsigned char c : s) { if (c == '"' || c == '\\') { o += '\\'; o += char(c); } else if (c < 32) { snprintf(b, sizeof b, "\\u%04x", c); o += b; } else o += char(c); }
    return o + "\"";
}
// How to squeeze a clip under a size limit: the longer the clip, the smaller the picture.
struct SharePlan { int maxHeight, fps, bitrate; };
constexpr int64_t DISCORD_BYTES = 19'000'000;       // Discord's free limit is 20 MB (checked December 2026)
inline SharePlan sharePlan(double seconds, int64_t maxBytes) {
    double v = double(maxBytes) * 8 * 0.93 / std::max(0.5, seconds) - 170000;
    int b = int(std::clamp(v, 200000.0, 14e6));
    return b >= 7'000'000 ? SharePlan{1080, 60, b} : b >= 3'200'000 ? SharePlan{720, 60, b} : b >= 1'600'000 ? SharePlan{720, 30, b} : SharePlan{480, 30, b};
}
// ---------- Small web helpers for the Discord login ----------
inline std::string base64(const uint8_t* d, size_t n, bool url) {
    const char* t = url ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_" : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/"; std::string o;
    for (size_t i = 0; i < n; i += 3) { uint32_t v = uint32_t(d[i]) << 16 | (i + 1 < n ? uint32_t(d[i+1]) << 8 : 0) | (i + 2 < n ? d[i+2] : 0); size_t k = std::min<size_t>(3, n - i) + 1; for (size_t j = 0; j < 4; j++) if (j < k) o += t[v >> (18 - 6 * j) & 63]; else if (!url) o += '='; }
    return o;
}
inline std::string urlEncode(const std::string& s) { std::string o; char b[4]; for (unsigned char c : s) if (isalnum(c) || strchr("-_.~", c)) o += char(c); else { snprintf(b, 4, "%%%02X", c); o += b; } return o; }
inline std::string urlDecode(const std::string& s) { std::string o; for (size_t i = 0; i < s.size(); i++) if (s[i] == '%' && i + 2 < s.size() && isxdigit((unsigned char)s[i+1]) && isxdigit((unsigned char)s[i+2])) { o += char(strtol(s.substr(i + 1, 2).c_str(), nullptr, 16)); i += 2; } else o += s[i] == '+' ? ' ' : s[i]; return o; }
struct Callback { bool valid = false; std::string code, state; };
inline Callback parseCallback(const std::string& request) {
    Callback c; const std::string head = "GET /callback?"; if (request.compare(0, head.size(), head)) return c; size_t e = request.find(' ', head.size()); if (e == std::string::npos) return c;
    std::string q = request.substr(head.size(), e - head.size()); c.valid = true;
    for (size_t i = 0; i <= q.size();) { size_t n = std::min(q.find('&', i), q.size()), m = q.find('=', i); if (m < n) { auto k = q.substr(i, m - i), v = urlDecode(q.substr(m + 1, n - m - 1)); if (k == "code") c.code = v; if (k == "state") c.state = v; } i = n + 1; }
    return c;
}
// Reads one text or number from the outer level of a JSON object. Anything else gives "".
inline std::string jsonTop(const std::string& s, const std::string& key) {
    size_t i = 0; int depth = 0; bool wantKey = false; std::string last;
    auto text = [&](std::string& o) {
        o.clear(); i++; auto hex = [&](size_t p) { return p + 4 <= s.size() ? unsigned(strtoul(s.substr(p, 4).c_str(), nullptr, 16)) : 0u; };
        for (; i < s.size() && s[i] != '"'; i++) {
            if (s[i] != '\\') { o += s[i]; continue; }
            if (++i >= s.size()) return;
            char c = s[i];
            if (c == 'u') { unsigned u = hex(i + 1); i += 4; if (u >= 0xD800 && u < 0xDC00 && i + 6 < s.size() && s[i+1] == '\\' && s[i+2] == 'u') { u = 0x10000 + ((u - 0xD800) << 10) + (hex(i + 3) - 0xDC00); i += 6; }
                if (u < 0x80) o += char(u); else if (u < 0x800) { o += char(0xC0 | u >> 6); o += char(0x80 | (u & 63)); } else if (u < 0x10000) { o += char(0xE0 | u >> 12); o += char(0x80 | (u >> 6 & 63)); o += char(0x80 | (u & 63)); } else { o += char(0xF0 | (u >> 18 & 7)); o += char(0x80 | (u >> 12 & 63)); o += char(0x80 | (u >> 6 & 63)); o += char(0x80 | (u & 63)); } }
            else o += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c;
        }
    };
    for (; i < s.size(); i++) {
        char c = s[i];
        if (c == '{' || c == '[') { if (++depth == 1) wantKey = true; }
        else if (c == '}' || c == ']') depth--;
        else if (c == ',' && depth == 1) wantKey = true;
        else if (c == '"') { std::string v; text(v); if (depth == 1) { if (wantKey) { last = v; wantKey = false; } else if (last == key) return v; } }
        else if (depth == 1 && !wantKey && last == key && (isdigit((unsigned char)c) || c == '-')) { size_t e = s.find_first_of(",}] \n", i); return s.substr(i, e - i); }
    }
    return "";
}

// ---------- Name tag ----------
// White text with a soft shadow. For each pixel: new = old * keep / 255 + add. Works on NV12, the encoder's own format.
struct NameTag {
    int x = 0, y = 0, w = 0, h = 0;                  // all even
    Bytes keepY, addY, keepC, addC;
    explicit operator bool() const { return w > 0; }
    // text: coverage 0..255 per pixel, w*h
    void build(const Bytes& text, int width, int height, int blur, double strength) {
        w = width; h = height; Bytes sh = text, tmp(sh.size());
        for (int pass = 0; pass < 2; pass++) {
            for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) { int s = 0; for (int k = -blur; k <= blur; k++) if (i + k >= 0 && i + k < w) s += sh[size_t(j * w + i + k)]; tmp[size_t(j * w + i)] = uint8_t(s / (2 * blur + 1)); }
            for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) { int s = 0; for (int k = -blur; k <= blur; k++) if (j + k >= 0 && j + k < h) s += tmp[size_t((j + k) * w + i)]; sh[size_t(j * w + i)] = uint8_t(s / (2 * blur + 1)); }
        }
        size_t n = size_t(w * h); keepY.resize(n); addY.resize(n); keepC.resize(n / 4); addC.resize(n / 4); std::vector<double> k(n);
        for (size_t i = 0; i < n; i++) { double t = text[i] / 255.0 * strength, s = std::min(1.0, sh[i] / 255.0 * 1.6) * 0.6; k[i] = (1 - s) * (1 - t); keepY[i] = uint8_t(k[i] * 255 + .5); addY[i] = uint8_t(16 * s * (1 - t) + 235 * t + .5); }
        for (int j = 0; j < h / 2; j++) for (int i = 0; i < w / 2; i++) { size_t a = size_t(2 * j * w + 2 * i); double c = (k[a] + k[a+1] + k[a+size_t(w)] + k[a+size_t(w)+1]) / 4; keepC[size_t(j * w / 2 + i)] = uint8_t(c * 255 + .5); addC[size_t(j * w / 2 + i)] = uint8_t(128 * (1 - c) + .5); }
    }
    // corner: 0 top left, 1 top right, 2 bottom left, 3 bottom right
    void place(int corner, int width, int height, int margin) { x = (corner & 1 ? width - margin - w : margin) & ~1; y = (corner & 2 ? height - margin - h : margin) & ~1; x = std::max(0, x); y = std::max(0, y); }
    // Y and UV point at the tag's own top left pixel
    void draw(uint8_t* Y, size_t pitchY, uint8_t* UV, size_t pitchC) const {
        for (int j = 0; j < h; j++) for (int i = 0; i < w; i++) { uint8_t& p = Y[size_t(j) * pitchY + size_t(i)]; size_t a = size_t(j * w + i); p = uint8_t(std::min(255, p * keepY[a] / 255 + addY[a])); }
        for (int j = 0; j < h / 2; j++) for (int i = 0; i < w; i++) { uint8_t& p = UV[size_t(j) * pitchC + size_t(i)]; size_t a = size_t(j * w / 2 + i / 2); p = uint8_t(std::min(255, p * keepC[a] / 255 + addC[a])); }
    }
};
// settings.ini only stores plain letters safely, so other letters are written as %uXXXX.
inline std::wstring iniPack(const std::wstring& s) { std::wstring o; wchar_t b[8]; for (wchar_t c : s) if (c < 32 || c > 126 || c == L'%') { swprintf(b, 8, L"%%u%04x", unsigned(c) & 0xffff); o += b; } else o += c; return o; }
inline std::wstring iniUnpack(const std::wstring& s) {
    std::wstring o; for (size_t i = 0; i < s.size(); i++) if (s[i] == L'%' && i + 5 < s.size() && s[i+1] == L'u' && s.find_first_not_of(L"0123456789abcdef", i + 2) >= i + 6) { o += wchar_t(wcstol(s.substr(i + 2, 4).c_str(), nullptr, 16)); i += 5; } else o += s[i];
    return o;
}
inline std::wstring cleanTag(const std::wstring& s) { std::wstring o; for (wchar_t c : s) { if (c < 32) c = L' '; if (c == L' ' && (o.empty() || o.back() == L' ')) continue; o += c; } if (o.size() > 24) o.resize(24); while (!o.empty() && o.back() == L' ') o.pop_back(); return o; }

// Picks `length` of sound starting at `from`, out of samples that begin at time `at`. Missing parts are silent.
inline std::vector<int16_t> slice(const std::vector<int16_t>& pcm, int64_t at, int64_t from, int64_t length) {
    int64_t n = length * RATE / SEC, off = (from - at) * RATE / SEC, have = int64_t(pcm.size() / CH); std::vector<int16_t> o(size_t(n) * CH);
    for (int64_t i = std::max<int64_t>(0, -off); i < n && i + off < have; i++) for (int c = 0; c < CH; c++) o[size_t(i) * CH + size_t(c)] = pcm[size_t(i + off) * CH + size_t(c)];
    return o;
}
// Game and microphone with their own volume, 100 = unchanged.
inline std::vector<int16_t> mixVolumes(const std::vector<int16_t>& a, int va, const std::vector<int16_t>& b, int vb) {
    std::vector<int16_t> o(std::max(a.size(), b.size())); for (size_t i = 0; i < o.size(); i++) o[i] = int16_t(std::clamp((i < a.size() ? a[i] * va : 0) / 100 + (i < b.size() ? b[i] * vb : 0) / 100, -32768, 32767)); return o;
}
// Which part of the picture a vertical clip keeps. at: 0 left, 1000 right; below 0 = whole picture.
struct Crop { int x, w; };
inline Crop cropFor(int w, int h, int at) { if (at < 0) return {0, w}; int n = std::min(w, h * 9 / 16) & ~1; return {int(int64_t(w - n) * std::min(at, 1000) / 1000) & ~1, n}; }
// Drops everything before the last key frame that still leaves `length`.
inline void keepLast(std::vector<PacketPtr>& v, int64_t pressed, int64_t length) {
    size_t from = 0; for (size_t i = 0; i < v.size() && v[i]->time <= pressed - length; i++) if (v[i]->key) from = i;
    v.erase(v.begin(), v.begin() + long(from));
}
inline void mixInto(std::vector<int16_t>& a, const std::vector<int16_t>& b) {
    for (size_t i = 0; i < std::min(a.size(), b.size()); i++) a[i] = int16_t(std::clamp(int(a[i]) + int(b[i]), -32768, 32767));
}
// What friends see on Discord. "website" adds a button and makes the logo clickable; empty means no link at all.
// The game, clip names and videos are never part of it.
inline std::string discordActivity(int seconds, int saved, int64_t start, const std::string& website) {
    std::string len = seconds >= 120 ? "2 minutes" : std::to_string(seconds) + " seconds";
    std::string state = !saved ? "Ready for the next great moment" : saved == 1 ? "1 great moment saved" : std::to_string(saved) + " great moments saved";
    bool link = website.rfind("https://", 0) == 0;
    std::string a = "{\"type\":0,\"details\":" + jsonText("Keeping the last " + len) + ",\"state\":" + jsonText(state) + ",\"timestamps\":{\"start\":" + std::to_string(start) +
        "},\"assets\":{\"large_image\":\"hindcut_logo\",\"large_text\":\"Hindcut, free game clips for Windows\",\"small_image\":\"recording\",\"small_text\":\"Recording\"" + (link ? ",\"large_url\":" + jsonText(website) : "") + "}";
    if (link) a += ",\"buttons\":[{\"label\":\"Get Hindcut\",\"url\":" + jsonText(website) + "}]";
    return a + "}";
}
// Discord's local message format: type, length (both little-endian), then JSON.
inline std::string rpcFrame(uint32_t op, const std::string& json) {
    std::string f; for (uint32_t v : {op, uint32_t(json.size())}) for (int i = 0; i < 4; i++) f += char(v >> (8 * i) & 255);
    return f + json;
}
inline bool discordId(const std::string& s) { return s.size() >= 17 && s.size() <= 20 && s.find_first_not_of("0123456789") == std::string::npos; }
inline int cleanLength(int s) { return s <= 15 ? 15 : s <= 30 ? 30 : s <= 60 ? 60 : 120; }
}
