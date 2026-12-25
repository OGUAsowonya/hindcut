// Records the screen and sound into rolling buffers, and saves clips from them.
#pragma once
#include "encoder.h"
#include <atomic>
#include <cmath>
#include <functional>
#include <string>
#include <thread>
#include <psapi.h>

enum class Sound { Game, Everything };

class Recorder {
public:
    std::atomic<bool> active{false}, failed{false};
    std::atomic<int> sound{int(Sound::Game)}, seconds{30}, level{2};
    std::atomic<DWORD> gamePid{0};
    std::atomic<HMONITOR> monitor{nullptr};
    std::atomic<bool> mic{false};
    std::string encoderName() { std::lock_guard g(infoLock); return encName; }

    void start() {
        if (active) return;
        ring.setLength(kept() * hc::SEC); ring.clear(); for (auto a : {&audio, &voice}) { a->resize(kept() + 5); a->reset(nowTicks()); }
        active = true; failed = false; stop = false;
        vt = std::thread([this]{ videoThread(); }); at = std::thread([this]{ audioThread(); }); mt = std::thread([this]{ micThread(); });
        logf("recording started");
    }
    void end() {   // stops capture completely; the buffer is emptied
        if (!active) return;
        stop = true; if (vt.joinable()) vt.join(); if (at.joinable()) at.join(); if (mt.joinable()) mt.join();
        ring.clear(); audio.resize(1); voice.resize(1); active = false; logf("recording stopped");
    }
    std::atomic<int> longest{0};   // extra seconds kept for the second hotkey, 0 = off
    int kept() const { return std::max<int>(seconds, longest); }
    void setLong(int s) { longest = s; setLength(seconds); }
    void setLength(int s) { seconds = s; ring.setLength(kept() * hc::SEC); for (auto a : {&audio, &voice}) a->resize(active ? kept() + 5 : 1); }
    double ready() { return std::min(ring.seconds(), double(seconds)); }
    std::vector<uint32_t> perSecond() { return ring.perSecond(); }

    // Returns the file name, or an empty string if it did not work. `silent` says whether the clip has no sound.
    std::wstring save(int64_t pressed, const std::wstring& clipDir, const std::wstring& name, int want, bool& silent, int& got) {
        std::lock_guard g(saveLock);
        int64_t t0 = nowTicks();
        Sleep(DWORD(std::clamp<int64_t>((pressed + 150 * 10000 - t0) / 10000, 0, 150)));   // let the last sound and picture arrive
        hc::Mp4Input m; m.video = ring.snapshot();
        while (!m.video.empty() && m.video.back()->time > pressed) m.video.pop_back();
        hc::keepLast(m.video, pressed, want * hc::SEC);
        { std::lock_guard g2(infoLock); m.sps = sps; m.pps = pps; m.width = outW; m.height = outH; m.endTime = m.video.empty() ? 0 : std::clamp(pressed, m.video.back()->time + hc::SEC / fps, m.video.back()->time + hc::SEC / 2); }
        if (m.video.empty()) { logf("save: nothing in the buffer yet"); return L""; }
        auto pcm = audio.read(m.video.front()->time, m.endTime);
        if (mic) {
            auto say = voice.read(m.video.front()->time, m.endTime); bool any = false; for (auto s : say) if (s > 40 || s < -40) { any = true; break; }
            if (any) { hc::Bytes same; m.extra = {{"Hindcut game", encodeAac(pcm, same)}, {"Hindcut mic", encodeAac(say, same)}}; }   // apart, for the volume sliders
            hc::mixInto(pcm, say);
        }
        int peak = 0; for (auto s : pcm) peak = std::max(peak, std::abs(int(s)));
        silent = peak == 0; got = int((m.endTime - m.video.front()->time + hc::SEC / 2) / hc::SEC); m.aac = encodeAac(pcm, m.asc);
        hc::Bytes file = hc::writeMp4(m);
        if (file.empty()) { logf("save: could not build the video"); return L""; }
        SYSTEMTIME st; GetLocalTime(&st); WCHAR n[120];
        swprintf(n, 120, L"\\%ls %04d-%02d-%02d %02d-%02d-%02d", name.c_str(), st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
        CreateDirectoryW(clipDir.c_str(), nullptr);
        std::wstring path = clipDir + n, tmp = path + L".part"; path += L".mp4";
        HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr); DWORD wr = 0;
        bool ok = f != INVALID_HANDLE_VALUE && WriteFile(f, file.data(), DWORD(file.size()), &wr, nullptr) && wr == file.size();
        DWORD err = GetLastError(); if (f != INVALID_HANDLE_VALUE) CloseHandle(f);
        ok = ok && MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
        if (!ok) { DeleteFileW(tmp.c_str()); logf("save: could not write the file (%lu)", err); return L""; }
        logf("SAVED %.1f s, %zu frames, %.1f MB, sound frames %zu, loudest %d/32767, took %lld ms", double(m.endTime - m.video.front()->time) / hc::SEC, m.video.size(), double(file.size()) / 1e6, m.aac.size(), peak, (long long)(nowTicks() - pressed) / 10000);
        return path;
    }

private:
    hc::VideoRing ring; hc::AudioRing audio{1}, voice{1};
    std::thread vt, at, mt; std::atomic<bool> stop{false};
    std::mutex saveLock, infoLock; hc::Bytes sps, pps; int outW = 0, outH = 0, fps = 60; std::string encName;

    void videoThread() {
        RoInitialize(RO_INIT_MULTITHREADED);
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
        while (!stop) {
            HMONITOR mon = monitor; if (!mon) mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
            const char* why = capture(mon);
            if (stop) break;
            logf("capture restarting: %s", why); ring.clear();
            if (strcmp(why, "screen changed")) { failed = true; for (int i = 0; i < 20 && !stop; i++) Sleep(100); }
        }
        RoUninitialize();
    }

    const char* capture(HMONITOR mon) {
        HRESULT hr; ComPtr<IDXGIFactory1> fac; ComPtr<IDXGIAdapter1> ad, pick; ComPtr<ID3D11Device> dev; ComPtr<ID3D11DeviceContext> ctx;
        if (FAILED(CreateDXGIFactory1(__uuidof(IDXGIFactory1), (void**)fac.GetAddressOf()))) return "no graphics system";
        for (UINT i = 0; !pick && fac->EnumAdapters1(i, ad.ReleaseAndGetAddressOf()) == S_OK; i++) {
            ComPtr<IDXGIOutput> o; for (UINT j = 0; ad->EnumOutputs(j, o.ReleaseAndGetAddressOf()) == S_OK; j++) { DXGI_OUTPUT_DESC d; o->GetDesc(&d); if (d.Monitor == mon) pick = ad; }
        }
        if (!pick) fac->EnumAdapters1(0, &pick);
        if (!pick) return "no graphics card found";
        DXGI_ADAPTER_DESC1 desc; pick->GetDesc1(&desc);
        hr = D3D11CreateDevice(pick.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx);
        logf("graphics card: %ls (0x%08lx)", desc.Description, hr);
        if (FAILED(hr)) return "graphics card could not be opened";
        ComPtr<ID3D10Multithread> mt; if (SUCCEEDED(dev.As(&mt))) mt->SetMultithreadProtected(TRUE);

        // --- Windows Graphics Capture: the normal, official way to record the screen ---
        ComPtr<IDXGIDevice> dxgi; dev.As(&dxgi); ComPtr<IInspectable> wdev, tmp;
        auto make = (HRESULT (WINAPI*)(IDXGIDevice*, IInspectable**))(void*)GetProcAddress(LoadLibraryW(L"d3d11.dll"), "CreateDirect3D11DeviceFromDXGIDevice");
        if (!make || FAILED(hr = make(dxgi.Get(), &tmp))) return "this Windows version is too old for screen capture";
        ComPtr<IWinrtD3DDevice> wd; if (FAILED(tmp.As(&wd))) return "no capture device"; wdev = wd;
        auto factory = [](const WCHAR* n, REFIID id, void** out) { HSTRING h; WindowsCreateString(n, UINT32(wcslen(n)), &h); HRESULT r = RoGetActivationFactory(h, id, out); WindowsDeleteString(h); return r; };
        ComPtr<ICapItemInterop> interop; ComPtr<ICapPoolStatics2> pools; ComPtr<ICapItem> item; ComPtr<ICapPool> pool; ComPtr<ICapSession> session;
        if (FAILED(hr = factory(L"Windows.Graphics.Capture.GraphicsCaptureItem", __uuidof(ICapItemInterop), (void**)interop.GetAddressOf())) ||
            FAILED(hr = factory(L"Windows.Graphics.Capture.Direct3D11CaptureFramePool", __uuidof(ICapPoolStatics2), (void**)pools.GetAddressOf()))) { logf("capture factory 0x%08lx", hr); return "screen capture is not available on this Windows version"; }
        if (FAILED(hr = interop->CreateForMonitor(mon, __uuidof(ICapItem), (void**)item.GetAddressOf()))) { logf("capture item 0x%08lx", hr); return "this screen cannot be captured"; }
        SizeI32 size{}; item->Size(&size);
        if (size.w < 16 || size.h < 16) return "screen size unknown";
        if (FAILED(hr = pools->CreateFreeThreaded(wdev.Get(), 87, 2, size, &pool)) || FAILED(hr = pool->CreateCaptureSession(item.Get(), &session))) { logf("capture pool 0x%08lx", hr); return "screen capture could not start"; }
        ComPtr<ICapSession3> s3; if (SUCCEEDED(session.As(&s3))) logf("yellow border off: 0x%08lx", s3->put_IsBorderRequired(FALSE)); else logf("yellow border cannot be turned off on this Windows version");

        // --- Encoder ---
        Encoder enc; int w = size.w, h = size.h; const int lv = level; const hc::Quality ql = hc::quality(lv);
        auto fit = [&](int maxH) { if (h > maxH) { w = int(int64_t(w) * maxH / h); h = maxH; } w &= ~1; h &= ~1; };
        fit(ql.maxHeight); int rate = ql.fps;
        int bits = int(ql.bitrate * std::max(0.4, double(w) * h / (ql.maxHeight * ql.maxHeight * 16.0 / 9)));
        struct Cleanup { std::function<void()> f; ~Cleanup() { f(); } } clean{[&]{ closeWinrt(session); closeWinrt(pool); enc.close(); }};
        if (!enc.openHardware(dev.Get(), desc.VendorId, w, h, rate, bits)) {
            enc.close(); fit(720); rate = 30; bits = 6'000'000;      // gentler settings when the processor has to do the work
            if (!enc.openSoftware(w, h, rate, bits)) return "no video encoder works on this PC";
        }
        { std::lock_guard g(infoLock); outW = w; outH = h; fps = rate; encName = enc.name; sps = enc.sps; pps = enc.pps; }
        logf("screen %dx%d -> clip %dx%d at %d fps, %.0f Mbit/s", size.w, size.h, w, h, rate, bits / 1e6);

        { ComPtr<ICapSession5> s5; HRESULT r = session.As(&s5); if (SUCCEEDED(r)) r = s5->put_MinUpdateInterval(hc::SEC / rate - hc::SEC / 600); logf("capture limited to what the clip needs: 0x%08lx", r); }
        hc::Pacer pace; pace.skipStill = enc.canRequestKey(); logf("skip work on still screens: %s", pace.skipStill ? "yes" : "no");

        // --- Shrinking and colour conversion, done on the graphics card ---
        ComPtr<ID3D11VideoDevice> vd; ComPtr<ID3D11VideoContext> vc; if (FAILED(dev.As(&vd)) || FAILED(ctx.As(&vc))) return "graphics card has no video support";
        ComPtr<ID3D11VideoProcessorEnumerator> ve; ComPtr<ID3D11VideoProcessor> vp;
        constexpr int N = 8; ComPtr<ID3D11Texture2D> nv[N], staging; ComPtr<ID3D11VideoProcessorOutputView> ov[N];
        D3D11_TEXTURE2D_DESC td{}; td.Width = UINT(w); td.Height = UINT(h); td.MipLevels = td.ArraySize = 1; td.Format = DXGI_FORMAT_NV12; td.SampleDesc.Count = 1;
        for (auto& t : nv) {
            td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_VIDEO_ENCODER;
            if (FAILED(dev->CreateTexture2D(&td, nullptr, &t))) { td.BindFlags = D3D11_BIND_RENDER_TARGET; if (FAILED(hr = dev->CreateTexture2D(&td, nullptr, &t))) { logf("texture 0x%08lx", hr); return "graphics memory problem"; } }
        }
        if (!enc.hardware) { auto sd = td; sd.BindFlags = 0; sd.Usage = D3D11_USAGE_STAGING; sd.CPUAccessFlags = D3D11_CPU_ACCESS_READ; if (FAILED(dev->CreateTexture2D(&sd, nullptr, &staging))) return "graphics memory problem"; }
        auto converter = [&]() -> HRESULT {
            D3D11_VIDEO_PROCESSOR_CONTENT_DESC c{}; c.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE; c.InputFrameRate = c.OutputFrameRate = {UINT(rate), 1};
            c.InputWidth = UINT(size.w); c.InputHeight = UINT(size.h); c.OutputWidth = UINT(w); c.OutputHeight = UINT(h); c.Usage = D3D11_VIDEO_USAGE_OPTIMAL_SPEED;
            HRESULT r = vd->CreateVideoProcessorEnumerator(&c, ve.ReleaseAndGetAddressOf()); if (FAILED(r)) return r;
            if (FAILED(r = vd->CreateVideoProcessor(ve.Get(), 0, vp.ReleaseAndGetAddressOf()))) return r;
            D3D11_VIDEO_PROCESSOR_COLOR_SPACE in{}, out{}; in.Nominal_Range = 2; out.YCbCr_Matrix = 1; out.Nominal_Range = 1;
            vc->VideoProcessorSetStreamColorSpace(vp.Get(), 0, &in); vc->VideoProcessorSetOutputColorSpace(vp.Get(), &out);
            vc->VideoProcessorSetStreamAutoProcessingMode(vp.Get(), 0, FALSE);
            vc->VideoProcessorSetStreamFrameFormat(vp.Get(), 0, D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE);
            for (int i = 0; i < N; i++) { D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC d{}; d.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D; if (FAILED(r = vd->CreateVideoProcessorOutputView(nv[i].Get(), ve.Get(), &d, ov[i].ReleaseAndGetAddressOf()))) return r; }
            return S_OK;
        };
        if (FAILED(hr = converter())) { logf("converter 0x%08lx", hr); return "graphics card cannot convert video"; }
        ComPtr<ID3D11Texture2D> copy;   // only used if the driver refuses to read captured frames directly
        if (FAILED(hr = session->StartCapture())) { logf("start 0x%08lx", hr); return "screen capture could not start"; }

        // --- Main loop: exactly `rate` frames a second ---
        HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 2 /*high resolution*/, TIMER_ALL_ACCESS);
        if (!timer) timer = CreateWaitableTimerW(nullptr, FALSE, nullptr);
        struct TimerClose { HANDLE h; ~TimerClose() { CloseHandle(h); } } tc{timer};
        const int64_t t0 = nowTicks(); int64_t n = 0, lastLog = t0; int slot = 0, last = -1, seen = 0;
        int sent = 0, fresh = 0, idle = 0, skipped = 0, late = 0, mismatch = 0; int64_t worst = 0, cpu0 = cpuTime();
        while (!stop) {
            int64_t due = t0 + (++n) * hc::SEC / rate, now = nowTicks();
            if (due > now) { LARGE_INTEGER d; d.QuadPart = now - due; SetWaitableTimer(timer, &d, 0, nullptr, nullptr, FALSE); WaitForSingleObject(timer, 100); }
            else if (now - due > hc::SEC / rate) { int64_t jump = (now - due) * rate / hc::SEC; n += jump; late += int(jump); due = t0 + n * hc::SEC / rate; }
            int64_t work = nowTicks();
            if (FAILED(hr = enc.poll(ring))) { logf("encoder 0x%08lx", hr); return "the video encoder stopped"; }
            for (int i = 0; i < 12 && !enc.ready(); i++) { shortWait(500); if (FAILED(hr = enc.poll(ring))) { logf("encoder 0x%08lx", hr); return "the video encoder stopped"; } }
            if (n % rate == 1 && enc.sps.size()) { std::lock_guard g(infoLock); sps = enc.sps; pps = enc.pps; }

            // newest captured frame
            ComPtr<ICapFrame> f, g; bool resize = false; SizeI32 cs{};
            while (SUCCEEDED(pool->TryGetNextFrame(g.ReleaseAndGetAddressOf())) && g) { closeWinrt(f); f = g; }
            if (f) { f->ContentSize(&cs); resize = cs.w != size.w || cs.h != size.h; }
            bool ready = enc.ready() && enc.inFlight < N - 3;
            if (f && !resize && ready) {
                ComPtr<IInspectable> surf; ComPtr<IDxgiAccess> acc; ComPtr<ID3D11Texture2D> tex;
                if (SUCCEEDED(f->Surface(&surf)) && SUCCEEDED(surf.As(&acc)) && SUCCEEDED(acc->GetInterface(__uuidof(ID3D11Texture2D), (void**)tex.GetAddressOf()))) {
                    ComPtr<ID3D11VideoProcessorInputView> iv; D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC d{}; d.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
                    if (copy || FAILED(vd->CreateVideoProcessorInputView(tex.Get(), ve.Get(), &d, &iv))) {
                        if (!copy) { D3D11_TEXTURE2D_DESC c; tex->GetDesc(&c); c.BindFlags = D3D11_BIND_RENDER_TARGET; c.MiscFlags = 0; c.Usage = D3D11_USAGE_DEFAULT; c.CPUAccessFlags = 0; dev->CreateTexture2D(&c, nullptr, &copy); logf("using an extra copy step"); }
                        if (copy) { ctx->CopyResource(copy.Get(), tex.Get()); hr = vd->CreateVideoProcessorInputView(copy.Get(), ve.Get(), &d, iv.ReleaseAndGetAddressOf()); }
                    }
                    if (iv) {
                        int next = (slot + 1) % N; D3D11_VIDEO_PROCESSOR_STREAM st{}; st.Enable = TRUE; st.pInputSurface = iv.Get();
                        hr = vc->VideoProcessorBlt(vp.Get(), ov[next].Get(), 0, 1, &st);
                        if (SUCCEEDED(hr)) { slot = last = next; fresh++; } else { logf("convert 0x%08lx", hr); return "graphics card cannot convert video"; }
                    } else { logf("input view 0x%08lx", hr); return "graphics card cannot read the captured picture"; }
                }
            }
            closeWinrt(f);
            if (resize) {   // the game changed the screen resolution
                logf("screen is now %dx%d", cs.w, cs.h); size = cs; copy.Reset();
                if (size.w < 16 || size.h < 16 || FAILED(pool->Recreate(wdev.Get(), 87, 2, size)) || FAILED(converter())) return "screen changed";
            }
            if (last < 0) continue;
            bool isNew = fresh != seen; if (ready) seen = fresh;
            if (!ready) { skipped++; }
            else if (!pace.send(isNew, due)) idle++;
            else {
                ComPtr<IMFSample> s; ComPtr<IMFMediaBuffer> b; MFCreateSample(&s);
                if (enc.hardware) { hr = MFCreateDXGISurfaceBuffer(__uuidof(ID3D11Texture2D), nv[last].Get(), 0, FALSE, &b); if (SUCCEEDED(hr)) { DWORD len = 0; ComPtr<IMF2DBuffer> b2; if (SUCCEEDED(b.As(&b2))) b2->GetContiguousLength(&len); b->SetCurrentLength(len); } }
                else {
                    DWORD len = DWORD(w * h * 3 / 2); BYTE* p; D3D11_MAPPED_SUBRESOURCE m; ctx->CopyResource(staging.Get(), nv[last].Get());
                    hr = MFCreateMemoryBuffer(len, &b);
                    if (SUCCEEDED(hr) && SUCCEEDED(hr = ctx->Map(staging.Get(), 0, D3D11_MAP_READ, 0, &m))) {
                        b->Lock(&p, nullptr, nullptr);
                        for (int y = 0; y < h * 3 / 2; y++) memcpy(p + y * w, (BYTE*)m.pData + size_t(y) * m.RowPitch, size_t(w));
                        b->Unlock(); b->SetCurrentLength(len); ctx->Unmap(staging.Get(), 0);
                    }
                }
                if (FAILED(hr)) { logf("frame 0x%08lx", hr); return "could not hand a frame to the encoder"; }
                s->AddBuffer(b.Get()); s->SetSampleTime(due); s->SetSampleDuration(hc::SEC / rate);
                bool key = pace.wantKey(due); if (key && pace.skipStill) enc.requestKey();
                hr = enc.submit(s.Get()); if (SUCCEEDED(hr)) pace.sent(due, key);
                if (hr == MF_E_NOTACCEPTING) skipped++; else if (FAILED(hr)) { logf("submit 0x%08lx", hr); return "the video encoder refused a frame"; }
                else { sent++; failed = false; }
            }
            if (level != lv) return "screen changed";
            now = nowTicks(); worst = std::max(worst, now - work);
            if (now - lastLog > 60 * hc::SEC) {
                hr = dev->GetDeviceRemovedReason(); if (FAILED(hr)) { logf("device 0x%08lx", hr); return "the graphics driver restarted"; }
                int64_t c = cpuTime(); SYSTEM_INFO si; GetSystemInfo(&si); PROCESS_MEMORY_COUNTERS_EX pm{}; pm.cb = sizeof pm; GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&pm, sizeof pm);
                logf("stats: encoded %d (new %d), saved work on %d, skipped %d, late %d, slowest step %.1f ms, processor %.2f%%, buffer %.1f s / %.0f MB, memory %.0f MB", sent, fresh, idle, skipped, late, worst / 1e4, 100.0 * double(c - cpu0) / double(now - lastLog) / si.dwNumberOfProcessors, ring.seconds(), double(ring.bytes()) / 1e6, double(pm.PrivateUsage) / 1e6);
                cpu0 = c; lastLog = now; sent = fresh = seen = idle = skipped = late = 0; worst = 0;
                MONITORINFO mi{}; mi.cbSize = sizeof mi;
                if (!GetMonitorInfoW(mon, &mi)) return "screen changed";
                mismatch = (mi.rcMonitor.right - mi.rcMonitor.left != size.w || mi.rcMonitor.bottom - mi.rcMonitor.top != size.h) ? mismatch + 1 : 0;
                HMONITOR want = monitor; if (mismatch > 1 || (want && want != mon)) return "screen changed";
            }
        }
        return "stopped";
    }
    static int64_t cpuTime() { FILETIME a, b, k, u; GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u); auto v = [](FILETIME f) { return int64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime; }; return v(k) + v(u); }

    // ---------------- Sound ----------------
    struct Activated : IActivateAudioInterfaceCompletionHandler, IAgileObject {
        std::atomic<ULONG> refs{1}; HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        virtual ~Activated() { CloseHandle(done); }
        HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, void** o) override {
            if (r == __uuidof(IAgileObject)) *o = static_cast<IAgileObject*>(this);
            else if (r == __uuidof(IUnknown) || r == __uuidof(IActivateAudioInterfaceCompletionHandler)) *o = static_cast<IActivateAudioInterfaceCompletionHandler*>(this);
            else { *o = nullptr; return E_NOINTERFACE; }
            AddRef(); return S_OK;
        }
        ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
        ULONG STDMETHODCALLTYPE Release() override { ULONG r = --refs; if (!r) delete this; return r; }
        HRESULT STDMETHODCALLTYPE ActivateCompleted(IActivateAudioInterfaceAsyncOperation*) override { SetEvent(done); return S_OK; }
    };
    HRESULT openGameSound(DWORD pid, ComPtr<IAudioClient>& c) {
        auto act = (HRESULT (WINAPI*)(LPCWSTR, REFIID, PROPVARIANT*, IActivateAudioInterfaceCompletionHandler*, IActivateAudioInterfaceAsyncOperation**))(void*)GetProcAddress(LoadLibraryW(L"mmdevapi.dll"), "ActivateAudioInterfaceAsync");
        if (!act) return E_NOTIMPL;
        ProcLoopbackParams p{1, pid, 0}; PROPVARIANT v{}; v.vt = VT_BLOB; v.blob.cbSize = sizeof p; v.blob.pBlobData = (BYTE*)&p;
        ComPtr<Activated> h; adopt(h, new Activated); ComPtr<IActivateAudioInterfaceAsyncOperation> op;
        HRESULT hr = act(L"VAD\\Process_Loopback", __uuidof(IAudioClient), &v, h.Get(), &op), res = E_FAIL; if (FAILED(hr)) return hr;
        if (WaitForSingleObject(h->done, 3000) != WAIT_OBJECT_0) return HRESULT_FROM_WIN32(ERROR_TIMEOUT);
        ComPtr<IUnknown> u; if (FAILED(hr = op->GetActivateResult(&res, &u))) return hr;
        return FAILED(res) ? res : u.As(&c);
    }
    void audioThread() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        HRESULT lastErr = S_OK;
        while (!stop) {
            bool all = sound == int(Sound::Everything); DWORD pid = gamePid;
            if (!all && !pid) { Sleep(100); continue; }
            HRESULT hr = listen(all, pid);
            if (FAILED(hr) && hr != lastErr) logf("sound problem 0x%08lx (%s), trying again", hr, all ? "everything" : "game only");
            lastErr = hr;
            for (int i = 0; FAILED(hr) && i < 20 && !stop; i++) Sleep(100);
        }
        CoUninitialize();
    }
    void micThread() {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED); HRESULT lastErr = S_OK;
        while (!stop) {
            if (!mic) { Sleep(200); continue; }
            HRESULT hr = listen(true, 0, true); if (FAILED(hr) && hr != lastErr) logf("microphone problem 0x%08lx, trying again", hr);
            lastErr = hr; for (int i = 0; FAILED(hr) && i < 20 && !stop; i++) Sleep(100);
        }
        CoUninitialize();
    }
    HRESULT listen(bool all, DWORD pid, bool voiceIn = false) {
        const EDataFlow flow = voiceIn ? eCapture : eRender; hc::AudioRing& into = voiceIn ? voice : audio;
        HRESULT hr; ComPtr<IAudioClient> c; ComPtr<IMMDeviceEnumerator> en; ComPtr<IMMDevice> dev; LPWSTR id = nullptr; std::wstring openId;
        if (all) {
            if (FAILED(hr = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), (void**)en.GetAddressOf()))) return hr;
            if (FAILED(hr = en->GetDefaultAudioEndpoint(flow, eConsole, &dev))) return hr;
            if (SUCCEEDED(dev->GetId(&id))) { openId = id; CoTaskMemFree(id); }
            hr = dev->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, (void**)c.GetAddressOf());
        } else hr = openGameSound(pid, c);
        if (FAILED(hr)) return hr;
        WAVEFORMATEX f{}; f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = hc::CH; f.nSamplesPerSec = hc::RATE; f.wBitsPerSample = 16; f.nBlockAlign = 4; f.nAvgBytesPerSec = hc::RATE * 4;
        DWORD flags = (voiceIn ? 0 : 0x00020000) /*loopback*/ | (all ? 0x80000000u | 0x08000000u /*convert*/ : 0x00040000u /*event*/);
        if (FAILED(hr = c->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 200 * 10000, 0, &f, nullptr))) return hr;
        HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr); struct EvClose { HANDLE h; ~EvClose() { CloseHandle(h); } } ec{ev};
        if (!all && FAILED(hr = c->SetEventHandle(ev))) return hr;
        ComPtr<IAudioCaptureClient> cap; if (FAILED(hr = c->GetService(__uuidof(IAudioCaptureClient), (void**)cap.GetAddressOf()))) return hr;
        if (FAILED(hr = c->Start())) return hr;
        logf("sound: listening to %s", voiceIn ? "the microphone" : all ? "everything on the PC" : "the game only");
        int64_t check = nowTicks(); bool first = true;
        while (!stop) {
            Sleep(40);
            UINT32 n = 0;
            while (SUCCEEDED(hr = cap->GetNextPacketSize(&n)) && n) {
                BYTE* p; UINT32 got; DWORD fl; UINT64 pos, qpc = 0;
                if (FAILED(hr = cap->GetBuffer(&p, &got, &fl, &pos, &qpc)) || hr == AUDCLNT_S_BUFFER_EMPTY) break;
                int64_t t = qpc ? int64_t(qpc) : nowTicks() - int64_t(got) * hc::SEC / hc::RATE;
                if (first) { first = false; logf("sound: first data, delay %.1f ms, clock %s", double(nowTicks() - t) / 1e4, qpc ? "from Windows" : "estimated"); }
                into.write(fl & AUDCLNT_BUFFERFLAGS_SILENT ? nullptr : (const int16_t*)p, got, t);
                cap->ReleaseBuffer(got);
            }
            if (FAILED(hr)) return hr;
            if (voiceIn) { if (!mic) break; }
            else if (all != (sound == int(Sound::Everything)) || (!all && pid != gamePid)) break;
            if (all && nowTicks() - check > 2 * hc::SEC) {   // headphones plugged in or default device changed
                check = nowTicks(); ComPtr<IMMDevice> d; LPWSTR x = nullptr;
                if (SUCCEEDED(en->GetDefaultAudioEndpoint(flow, eConsole, &d)) && SUCCEEDED(d->GetId(&x))) { bool same = openId == x; CoTaskMemFree(x); if (!same) break; }
            }
        }
        c->Stop(); return S_OK;
    }
};
