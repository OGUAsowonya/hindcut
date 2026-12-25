// Cuts a piece out of a clip, and can make it small enough for Discord. Runs after recording, never during a save.
#pragma once
#include "encoder.h"
#include <mfreadwrite.h>
#include <functional>

struct ExportJob { std::wstring src, dst; int64_t start = 0, end = 0; int64_t maxBytes = 0; std::wstring tag; int corner = 3; int game = 100, mic = 100, crop = -1; };   // volumes in percent; crop: see hc::cropFor   // maxBytes 0 = full quality
DEFINE_GUID(HC_RD_HW, 0xa634a91c, 0x822b, 0x41b9, 0xa4,0x94,0x4d,0xe4,0x64,0x36,0x12,0xb0);
DEFINE_GUID(HC_RD_PROC, 0x0f81da2c, 0xb537, 0x4672, 0xa8,0xb2,0xa6,0x81,0xb1,0x73,0x07,0xa3);
DEFINE_GUID(HC_RD_D3D, 0xec822da2, 0xe1e9, 0x4b29, 0xa0,0xd8,0x56,0x3c,0x71,0x9f,0x52,0x69);

// Draws the name with Windows' own text engine into a small mask.
// Under the name sits one small line that says where the app comes from.
inline const wchar_t* TAG_LINE = L"Make your clips on hindcut.org";
inline hc::NameTag makeTag(const std::wstring& name, int corner, int w, int h) {
    hc::NameTag t; if (name.empty()) return t;
    struct Line { std::wstring text; int px, weight, shade, w = 0, h = 0; HFONT f = nullptr; } lines[2] = {{name, std::max(14, h * 27 / 1000), 600, 255}, {TAG_LINE, std::max(11, h * 16 / 1000), 600, 215}};
    HDC dc = CreateCompatibleDC(nullptr); HGDIOBJ of = nullptr; int px = lines[0].px, pad = px / 2 & ~1, tw = 0, th = 0, room = w * 45 / 100;
    for (auto& l : lines) {
        l.f = CreateFontW(-l.px, 0, 0, 0, l.weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, ANTIALIASED_QUALITY, 0, L"Segoe UI"); auto o = SelectObject(dc, l.f); if (!of) of = o;
        RECT r{0, 0, room, l.px * 2}; DrawTextW(dc, l.text.c_str(), -1, &r, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX); l.w = std::min<int>(r.right, room); l.h = r.bottom; tw = std::max(tw, l.w); th += l.h;
    }
    int bw = (tw + 2 * pad + 1) & ~1, bh = (th + 2 * pad + 1) & ~1; BITMAPINFO bi{}; bi.bmiHeader = {sizeof(BITMAPINFOHEADER), bw, -bh, 1, 32, BI_RGB, 0, 0, 0, 0, 0}; void* bits = nullptr;
    HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bm && bits) {
        auto ob = SelectObject(dc, bm); memset(bits, 0, size_t(bw) * size_t(bh) * 4); SetBkMode(dc, TRANSPARENT); int y = pad;
        for (auto& l : lines) {      // both lines line up with the edge of the video they are next to
            int x = corner & 1 ? bw - pad - l.w : pad; RECT d{x, y, x + l.w, y + l.h}; SelectObject(dc, l.f); SetTextColor(dc, RGB(l.shade, l.shade, l.shade)); DrawTextW(dc, l.text.c_str(), -1, &d, DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS); y += l.h;
        }
        GdiFlush(); hc::Bytes m(size_t(bw) * size_t(bh)); for (size_t i = 0; i < m.size(); i++) m[i] = ((uint8_t*)bits)[i * 4 + 1];
        t.build(m, bw, bh, std::max(1, px / 9), 0.88); t.place(corner, w, h, std::max(4, h * 24 / 1000 - pad / 2)); SelectObject(dc, ob);
    }
    if (bm) DeleteObject(bm);
    SelectObject(dc, of); for (auto& l : lines) DeleteObject(l.f);
    DeleteDC(dc); return t;
}

// Copies each frame, so the decoder gets its own picture back at once (it only has a few), and puts the name tag on the copy.
struct Framer {
    hc::NameTag tag; int w, h, x, srcW; ComPtr<ID3D11Device> dev;   // x and srcW: which part of the wide picture is kept
    ComPtr<ID3D11DeviceContext> ctx; ComPtr<ID3D11Texture2D> pool[8], patch; int next = 0;
    HRESULT open(ID3D11Device* d) {
        dev = d; dev->GetImmediateContext(&ctx); D3D11_TEXTURE2D_DESC t{}; t.Width = UINT(w); t.Height = UINT(h); t.MipLevels = t.ArraySize = 1; t.Format = DXGI_FORMAT_NV12; t.SampleDesc.Count = 1; t.BindFlags = D3D11_BIND_RENDER_TARGET; HRESULT hr;
        for (auto& p : pool) if (FAILED(hr = dev->CreateTexture2D(&t, nullptr, &p))) return hr;
        if (!tag) return S_OK;
        t.Width = UINT(tag.w); t.Height = UINT(tag.h); t.BindFlags = 0; t.Usage = D3D11_USAGE_STAGING; t.CPUAccessFlags = D3D11_CPU_ACCESS_READ | D3D11_CPU_ACCESS_WRITE; return dev->CreateTexture2D(&t, nullptr, &patch);
    }
    HRESULT apply(ComPtr<IMFSample>& s) {
        if (!dev && !tag && w == srcW) return S_OK;
        HRESULT hr; ComPtr<IMFMediaBuffer> in, out; LONGLONG dur = 0; s->GetSampleDuration(&dur);
        if (dev) {
            ComPtr<IMFDXGIBuffer> db; ComPtr<ID3D11Texture2D> tex; UINT sub = 0; if (FAILED(hr = s->GetBufferByIndex(0, &in)) || FAILED(hr = in.As(&db)) || FAILED(hr = db->GetResource(__uuidof(ID3D11Texture2D), (void**)tex.GetAddressOf()))) return hr; db->GetSubresourceIndex(&sub);
            auto& t = pool[next++ % 8]; D3D11_BOX all{UINT(x), 0, 0, UINT(x + w), UINT(h), 1}, b{UINT(tag.x), UINT(tag.y), 0, UINT(tag.x + tag.w), UINT(tag.y + tag.h), 1};
            ctx->CopySubresourceRegion(t.Get(), 0, 0, 0, 0, tex.Get(), sub, &all);
            if (tag) {
            ctx->CopySubresourceRegion(patch.Get(), 0, 0, 0, 0, t.Get(), 0, &b);
            D3D11_MAPPED_SUBRESOURCE m; if (FAILED(hr = ctx->Map(patch.Get(), 0, D3D11_MAP_READ_WRITE, 0, &m))) return hr;
            tag.draw((uint8_t*)m.pData, m.RowPitch, (uint8_t*)m.pData + size_t(m.RowPitch) * size_t(tag.h), m.RowPitch); ctx->Unmap(patch.Get(), 0);
            ctx->CopySubresourceRegion(t.Get(), 0, UINT(tag.x), UINT(tag.y), 0, patch.Get(), 0, nullptr); }
            if (FAILED(hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), t.Get(), 0, FALSE, &out))) return hr;
            DWORD len = 0; ComPtr<IMF2DBuffer> b2; if (SUCCEEDED(out.As(&b2))) b2->GetContiguousLength(&len); out->SetCurrentLength(len);
        } else {
            BYTE *p, *q; DWORD n, need = DWORD(w * h * 3 / 2); if (FAILED(hr = s->ConvertToContiguousBuffer(&in)) || FAILED(hr = MFCreateMemoryBuffer(need, &out)) || FAILED(hr = in->Lock(&p, nullptr, &n))) return hr;
            if (n < DWORD(srcW * h * 3 / 2)) { in->Unlock(); return E_UNEXPECTED; } out->Lock(&q, nullptr, nullptr); for (int y = 0; y < h * 3 / 2; y++) memcpy(q + y * w, p + y * srcW + x, size_t(w)); in->Unlock();
            if (tag) tag.draw(q + tag.y * w + tag.x, size_t(w), q + w * h + tag.y / 2 * w + tag.x, size_t(w)); out->Unlock(); out->SetCurrentLength(need);
        }
        ComPtr<IMFSample> r; MFCreateSample(&r); r->AddBuffer(out.Get()); r->SetSampleDuration(dur); s = r; return S_OK;
    }
};

// One pass. Returns the finished file in memory, or empty.
inline hc::Bytes exportPass(const ExportJob& job, hc::SharePlan plan, bool gpu, const std::function<void(double)>& progress) {
    HRESULT hr; ComPtr<ID3D11Device> dev; ComPtr<IMFDXGIDeviceManager> man; UINT vendor = 0;
    ComPtr<IMFAttributes> at; MFCreateAttributes(&at, 4); at->SetUINT32(HC_RD_PROC, TRUE);
    if (gpu) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, nullptr);
        if (FAILED(hr)) { logf("export: no graphics device 0x%08lx", hr); return {}; }
        ComPtr<ID3D10Multithread> mt; if (SUCCEEDED(dev.As(&mt))) mt->SetMultithreadProtected(TRUE);
        ComPtr<IDXGIDevice> dx; ComPtr<IDXGIAdapter> ad; DXGI_ADAPTER_DESC d{}; dev.As(&dx); if (dx && SUCCEEDED(dx->GetAdapter(&ad))) { ad->GetDesc(&d); vendor = d.VendorId; }
        UINT tok; MFCreateDXGIDeviceManager(&tok, &man); man->ResetDevice(dev.Get(), tok); at->SetUnknown(HC_RD_D3D, man.Get()); at->SetUINT32(HC_RD_HW, TRUE);
    }
    ComPtr<IMFSourceReader> rd;
    if (FAILED(hr = MFCreateSourceReaderFromURL(job.src.c_str(), at.Get(), &rd))) { logf("export: cannot open clip 0x%08lx", hr); return {}; }
    rd->SetStreamSelection(DWORD(MF_SOURCE_READER_ALL_STREAMS), FALSE);
    int vs = -1; UINT32 sw = 0, sh = 0; struct Sound { int stream, volume; int64_t at = -1, start = -1; bool done = false; std::vector<int16_t> pcm; }; std::vector<Sound> snd;
    for (DWORD i = 0; i < 8; i++) {
        ComPtr<IMFMediaType> t; if (FAILED(rd->GetNativeMediaType(i, 0, &t))) break; GUID g{}; t->GetMajorType(&g);
        if (g == MFMediaType_Video && vs < 0) { vs = int(i); MFGetAttributeSize(t.Get(), MF_MT_FRAME_SIZE, &sw, &sh); } else if (g == MFMediaType_Audio) snd.push_back({int(i), 100});
    }
    // Track 1 is the normal mix. Tracks 2 and 3 are game and microphone; they are only needed when a volume was changed.
    if (snd.size() >= 3 && job.game != job.mic) { snd.erase(snd.begin()); snd.resize(2); snd[0].volume = job.game; snd[1].volume = job.mic; } else if (!snd.empty()) { snd.resize(1); snd[0].volume = job.game; }
    if (vs < 0 || !sw || !sh) { logf("export: no picture in clip"); return {}; }
    int h = std::min(int(sh), plan.maxHeight) & ~1, w = int(int64_t(sw) * h / sh) & ~1;
    ComPtr<IMFMediaType> vt; MFCreateMediaType(&vt); vt->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); vt->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12); MFSetAttributeSize(vt.Get(), MF_MT_FRAME_SIZE, UINT32(w), UINT32(h));
    rd->SetStreamSelection(DWORD(vs), TRUE);
    if (FAILED(hr = rd->SetCurrentMediaType(DWORD(vs), nullptr, vt.Get()))) { logf("export: cannot decode picture 0x%08lx", hr); return {}; }
    for (auto& a : snd) {
        ComPtr<IMFMediaType> t; MFCreateMediaType(&t); t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); t->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM); t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16); t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, hc::RATE); t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, hc::CH); t->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4); t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, hc::RATE * 4);
        rd->SetStreamSelection(DWORD(a.stream), TRUE);
        if (FAILED(hr = rd->SetCurrentMediaType(DWORD(a.stream), nullptr, t.Get()))) { logf("export: cannot decode sound 0x%08lx", hr); rd->SetStreamSelection(DWORD(a.stream), FALSE); a.done = true; }
    }
    PROPVARIANT pos{}; pos.vt = VT_I8; pos.hVal.QuadPart = std::max<int64_t>(0, job.start); rd->SetCurrentPosition(GUID_NULL, pos);

    const int srcW = w; const hc::Crop crop = hc::cropFor(srcW, h, job.crop); w = crop.w;
    Encoder enc; struct Close { Encoder& e; ~Close() { e.close(); } } cl{enc};
    if (!(gpu ? enc.openHardware(dev.Get(), vendor, w, h, plan.fps, plan.bitrate) : enc.openSoftware(w, h, plan.fps, plan.bitrate))) return {};
    Framer tg{makeTag(job.tag, job.corner, w, h), w, h, crop.x, srcW, {}, {}, {}, {}, 0}; int frames = 0; if (gpu && FAILED(hr = tg.open(dev.Get()))) { logf("export: frame setup failed 0x%08lx", hr); return {}; }
    hc::VideoRing ring; ring.setLength(3600 * hc::SEC); int64_t first = -1, last = -1, nextDue = 0; bool vDone = false;
    auto wait = [&](auto ok) { const int64_t until = nowTicks() + 5 * hc::SEC; while (!ok() && nowTicks() < until) { if (FAILED(enc.poll(ring))) return false; if (!ok()) shortWait(300); } return bool(ok()); };
    // Reads picture and sound by name, whichever is behind. Asking for "any stream" near the end of a file can fail in Windows.
    int64_t vAt = -1;
    for (;;) {
        Sound* a = nullptr; for (auto& q : snd) if (!q.done && (!a || q.at < a->at)) a = &q;
        if (vDone && !a) break;
        DWORD si = 0, fl = 0; LONGLONG t = 0; ComPtr<IMFSample> s; const bool video = !vDone && (!a || vAt <= a->at);
        hr = rd->ReadSample(DWORD(video ? vs : a->stream), 0, &si, &fl, &t, &s); bool& done = video ? vDone : a->done; int64_t& now = video ? vAt : a->at;
        if (FAILED(hr) || (fl & MF_SOURCE_READERF_ERROR)) {
            logf("export: reading %s stopped 0x%08lx after %d frames, at %.2f of %.2f s", video ? "picture" : "sound", hr, frames, double(now) / hc::SEC, double(job.end) / hc::SEC);
            if (video && (frames < 2 || vAt < job.end - hc::SEC / 2)) return {};      // a real problem; at the very end we already have everything
            done = true; continue;
        }
        if (s) now = t;
        if ((fl & MF_SOURCE_READERF_ENDOFSTREAM) || (s && t >= job.end)) { done = true; continue; }
        if (!s) continue;
        if (video) {
            if (t < job.start || t < nextDue) continue;
            if (first < 0) { first = t; nextDue = t; }
            if (plan.fps < 60) while (nextDue <= t + 20000) nextDue += hc::SEC / plan.fps;      // thin out to 30 fps
            if (!wait([&] { return enc.ready() && enc.inFlight < 4; })) { logf("export: encoder is stuck"); return {}; }
            if (FAILED(hr = tg.apply(s))) { logf("export: frame copy failed 0x%08lx", hr); return {}; }
            s->SetSampleTime(t - first); frames++; hr = enc.submit(s.Get());
            for (int i = 0; i < 200 && hr == MF_E_NOTACCEPTING; i++) { if (FAILED(enc.poll(ring))) break; hr = enc.submit(s.Get()); if (hr == MF_E_NOTACCEPTING) shortWait(500); }   // the processor encoder must be emptied first
            if (FAILED(hr)) { logf("export: encoder refused a frame 0x%08lx", hr); return {}; }
            last = t; progress(std::clamp(double(t - job.start) / double(job.end - job.start), 0.0, 1.0));
        } else {
            ComPtr<IMFMediaBuffer> b; BYTE* p; DWORD n; if (FAILED(s->ConvertToContiguousBuffer(&b)) || FAILED(b->Lock(&p, nullptr, &n))) continue;
            if (a->start < 0) a->start = t;
            auto q = (const int16_t*)p; a->pcm.insert(a->pcm.end(), q, q + n / 2); b->Unlock();
        }
    }
    if (first < 0) { logf("export: nothing in this range"); return {}; }
    enc.finish(ring); wait([&] { return enc.inFlight <= 0; });
    hc::Mp4Input m; m.width = w; m.height = h; m.sps = enc.sps; m.pps = enc.pps; m.video = ring.snapshot(); if (m.video.empty()) return {};
    m.endTime = std::max(job.end - first, last - first + hc::SEC / plan.fps); if (job.end - last > hc::SEC / 2) m.endTime = last - first + hc::SEC / plan.fps;
    std::vector<int16_t> mix; for (auto& a : snd) if (a.start >= 0) mix = hc::mixVolumes(mix, 100, hc::slice(a.pcm, a.start, first, m.endTime), a.volume);
    if (!mix.empty()) m.aac = encodeAac(mix, m.asc);
    return hc::writeMp4(m);
}

inline bool exportClip(const ExportJob& job, const std::function<void(double)>& progress) {
    int64_t t0 = nowTicks(); double sec = double(job.end - job.start) / hc::SEC; if (sec < 0.2) return false;
    hc::SharePlan plan = job.maxBytes ? hc::sharePlan(sec, job.maxBytes) : hc::SharePlan{2160, 60, 18'000'000};
    bool gpuWorks = true; hc::Bytes out;
    for (int go = 0; go < 4; go++) {
        logf("export: %.1f s at up to %dp, %d fps, %.2f Mbit/s", sec, plan.maxHeight, plan.fps, plan.bitrate / 1e6);
        if (gpuWorks) { out = exportPass(job, plan, true, progress); if (out.empty()) { gpuWorks = false; logf("export: trying the processor instead"); } }
        if (out.empty()) out = exportPass(job, plan, false, progress);
        if (out.empty()) return false;
        if (!job.maxBytes || int64_t(out.size()) <= job.maxBytes) break;
        logf("export: %.1f MB is too big, trying again smaller", double(out.size()) / 1e6);
        plan.bitrate = std::max(150'000, int(plan.bitrate * (double(job.maxBytes) / double(out.size())) * 0.92)); out.clear();
    }
    if (out.empty()) return false;
    HANDLE f = CreateFileW(job.dst.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); if (f == INVALID_HANDLE_VALUE) { logf("export: cannot write file %lu", GetLastError()); return false; }
    DWORD n = 0; bool ok = WriteFile(f, out.data(), DWORD(out.size()), &n, nullptr) && n == out.size(); CloseHandle(f); if (!ok) DeleteFileW(job.dst.c_str());
    logf("export: %s, %.1f MB in %.1f s", ok ? "done" : "write failed", double(out.size()) / 1e6, double(nowTicks() - t0) / hc::SEC); return ok;
}
