// Video encoder. Tries the graphics card first, then Microsoft's processor encoder.
#pragma once
#include "core.h"
#include "win.h"

DEFINE_GUID(HC_VENDOR_ID, 0x3aecb0cc, 0x035b, 0x4bcc, 0x81,0x85,0x2b,0x8d,0x55,0x1e,0xf3,0xaf);
DEFINE_GUID(HC_FRIENDLY, 0x314ffbae, 0x5b41, 0x4c95, 0x9c,0x19,0x4e,0x7d,0x58,0x6f,0xac,0xe3);
DEFINE_GUID(HC_RATE_MODE, 0x1c0608e9, 0x370c, 0x4710, 0x8a,0x58,0xcb,0x61,0x81,0xc4,0x24,0x23);
DEFINE_GUID(HC_MEAN_RATE, 0xf7222374, 0x2144, 0x4815, 0xb5,0x50,0xa3,0x7f,0x8e,0x12,0xee,0x52);
DEFINE_GUID(HC_MAX_RATE, 0x9651eae4, 0x39b9, 0x4ebf, 0x85,0xef,0xd7,0xf4,0x44,0xec,0x74,0x65);
DEFINE_GUID(HC_GOP, 0x95f31b26, 0x95a4, 0x41aa, 0x93,0x03,0x24,0x6a,0x7f,0xc6,0xee,0xf1);
DEFINE_GUID(HC_BFRAMES, 0x8d390aac, 0xdc5c, 0x4200, 0xb5,0x7f,0x81,0x4d,0x04,0xba,0xba,0xb2);
DEFINE_GUID(HC_LOWLAT, 0x9c27891a, 0xed7a, 0x40e1, 0x88,0xe8,0xb2,0x27,0x27,0xa0,0x24,0xee);

DEFINE_GUID(HC_FORCE_KEY, 0x398c1b98, 0x8353, 0x475a, 0x9e,0xf2,0x8f,0x26,0x5d,0x26,0x03,0x45);
DEFINE_GUID(HC_SPEED, 0x98332df8, 0x03cd, 0x476b, 0x89,0xfa,0x3f,0x9e,0x44,0x2d,0xec,0x9f);

class Encoder {
public:
    std::string name; bool hardware = false; int inFlight = 0;
    hc::Bytes sps, pps;

    bool openHardware(ID3D11Device* dev, UINT vendor, int w, int h, int fps, int bitrate) {
        UINT token = 0;
        if (FAILED(MFCreateDXGIDeviceManager(&token, &manager)) || FAILED(manager->ResetDevice(dev, token))) return false;
        MFT_REGISTER_TYPE_INFO in{MFMediaType_Video, MFVideoFormat_NV12}, out{MFMediaType_Video, MFVideoFormat_H264};
        IMFActivate** list = nullptr; UINT32 n = 0;
        HRESULT hr = MFTEnumEx(MFT_CATEGORY_VIDEO_ENCODER, MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER, &in, &out, &list, &n);
        logf("graphics card encoders found: %u (0x%08lx)", n, hr);
        char want[16]; snprintf(want, sizeof want, "VEN_%04X", vendor);
        bool ok = false;
        for (UINT32 i = 0; i < n; i++) {
            std::string nm = text(list[i], HC_FRIENDLY), ven = text(list[i], HC_VENDOR_ID);
            if (!ok && (ven.empty() || ven == want)) {
                hr = list[i]->ActivateObject(__uuidof(IMFTransform), (void**)mft.ReleaseAndGetAddressOf());
                const char* step = "activate";
                if (SUCCEEDED(hr)) { hr = setup(w, h, fps, bitrate, true, step); }
                logf("  %s [%s]: %s (0x%08lx at %s)", nm.c_str(), ven.c_str(), SUCCEEDED(hr) ? "in use" : "failed", hr, step);
                if (SUCCEEDED(hr)) { ok = hardware = true; name = nm; }
                else { mft.Reset(); list[i]->ShutdownObject(); }
            } else logf("  %s [%s]: not for this card", nm.c_str(), ven.c_str());
        }
        for (UINT32 i = 0; i < n; i++) list[i]->Release();
        CoTaskMemFree(list);
        return ok;
    }

    bool openSoftware(int w, int h, int fps, int bitrate) {
        hardware = false; manager.Reset(); const char* step = "create";
        HRESULT hr = CoCreateInstance(CLSID_CMSH264EncoderMFT, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IMFTransform), (void**)mft.ReleaseAndGetAddressOf());
        if (SUCCEEDED(hr)) hr = setup(w, h, fps, bitrate, false, step);
        logf("processor encoder: %s (0x%08lx at %s)", SUCCEEDED(hr) ? "in use" : "failed", hr, step);
        name = "Microsoft processor encoder";
        return SUCCEEDED(hr);
    }

    // Asks for a key frame, so still screens can use fewer frames. False if the encoder cannot do that.
    bool requestKey() {
        if (!api) return false;
        VARIANT x; VariantInit(&x); x.vt = VT_UI4; x.ulVal = 1; return SUCCEEDED(api->SetValue(&HC_FORCE_KEY, &x));
    }
    bool canRequestKey() { return api && api->IsSupported(&HC_FORCE_KEY) == S_OK && requestKey(); }

    // Can the encoder take a frame now?
    bool ready() { return !hardware || credits > 0; }

    HRESULT submit(IMFSample* s) {
        HRESULT hr = mft->ProcessInput(0, s, 0);
        if (SUCCEEDED(hr)) { inFlight++; if (hardware) credits--; }
        return hr;
    }

    // Collects finished compressed frames. Never waits.
    HRESULT poll(hc::VideoRing& ring) {
        if (!hardware) { HRESULT hr; while ((hr = take(ring)) == S_OK) {} return hr == MF_E_TRANSFORM_NEED_MORE_INPUT ? S_OK : hr; }
        for (;;) {
            ComPtr<IMFMediaEvent> e;
            HRESULT hr = events->GetEvent(MF_EVENT_FLAG_NO_WAIT, &e);
            if (hr == MF_E_NO_EVENTS_AVAILABLE) return S_OK;
            if (FAILED(hr)) return hr;
            MediaEventType t; e->GetType(&t);
            if (t == METransformNeedInput) credits++;
            else if (t == METransformHaveOutput) { hr = take(ring); if (FAILED(hr) && hr != MF_E_TRANSFORM_NEED_MORE_INPUT) return hr; }
            else if (t == MEError) { HRESULT st = E_FAIL; e->GetStatus(&st); return FAILED(st) ? st : E_FAIL; }
        }
    }

    void finish(hc::VideoRing& ring) { mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0); mft->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0); poll(ring); }
    void close() {
        if (mft) {
            mft->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
            mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
            ComPtr<IMFShutdown> sd; if (SUCCEEDED(mft.As(&sd))) sd->Shutdown();
        }
        events.Reset(); api.Reset(); mft.Reset(); manager.Reset(); credits = inFlight = 0;
    }

private:
    ComPtr<IMFTransform> mft; ComPtr<ICodecAPI> api; ComPtr<IMFMediaEventGenerator> events; ComPtr<IMFDXGIDeviceManager> manager;
    int credits = 0; bool givesSamples = false; DWORD outSize = 0;

    static std::string text(IMFAttributes* a, REFGUID g) {
        WCHAR w[256] = L""; a->GetString(g, w, 256, nullptr);
        char c[512] = ""; WideCharToMultiByte(CP_UTF8, 0, w, -1, c, sizeof c, nullptr, nullptr); return c;
    }

    HRESULT setup(int w, int h, int fps, int bitrate, bool hw, const char*& step) {
        HRESULT hr;
        if (hw) {
            ComPtr<IMFAttributes> a; step = "unlock";
            if (FAILED(hr = mft->GetAttributes(&a))) return hr;
            UINT32 async = 0; a->GetUINT32(MF_TRANSFORM_ASYNC, &async); if (!async) return E_NOTIMPL;
            if (FAILED(hr = a->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE))) return hr;
            a->SetUINT32(MF_LOW_LATENCY, TRUE);
            step = "graphics device";
            if (FAILED(hr = mft->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER, (ULONG_PTR)manager.Get()))) return hr;
        }
        api.Reset(); mft.As(&api);
        auto set = [&](REFGUID g, VARTYPE vt, UINT32 v, const char* what) {
            if (!api) return;
            VARIANT x; VariantInit(&x); x.vt = vt; if (vt == VT_BOOL) x.boolVal = v ? VARIANT_TRUE : VARIANT_FALSE; else x.ulVal = v;
            HRESULT r = api->SetValue(&g, &x); if (FAILED(r)) logf("    option %s not accepted (0x%08lx)", what, r);
        };
        set(HC_RATE_MODE, VT_UI4, 1, "variable rate");
        set(HC_MEAN_RATE, VT_UI4, UINT32(bitrate), "average rate");
        set(HC_MAX_RATE, VT_UI4, UINT32(bitrate + bitrate / 2), "peak rate");
        set(HC_GOP, VT_UI4, UINT32(fps), "key frame every second");
        set(HC_BFRAMES, VT_UI4, 0, "no b-frames");
        set(HC_LOWLAT, VT_BOOL, 1, "low latency");
        set(HC_SPEED, VT_UI4, 33, "prefer speed");

        auto fill = [&](IMFMediaType* t, REFGUID sub) {
            t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video); t->SetGUID(MF_MT_SUBTYPE, sub);
            MFSetAttributeSize(t, MF_MT_FRAME_SIZE, UINT32(w), UINT32(h)); MFSetAttributeRatio(t, MF_MT_FRAME_RATE, UINT32(fps), 1);
            MFSetAttributeRatio(t, MF_MT_PIXEL_ASPECT_RATIO, 1, 1); t->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
            t->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_BT709); t->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709);
            t->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT709); t->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235);
        };
        ComPtr<IMFMediaType> o, i; MFCreateMediaType(&o); MFCreateMediaType(&i);
        fill(o.Get(), MFVideoFormat_H264); o->SetUINT32(MF_MT_AVG_BITRATE, UINT32(bitrate)); o->SetUINT32(MF_MT_MPEG2_PROFILE, 100);
        step = "output format";
        if (FAILED(hr = mft->SetOutputType(0, o.Get(), 0))) return hr;
        fill(i.Get(), MFVideoFormat_NV12); step = "input format";
        if (FAILED(hr = mft->SetInputType(0, i.Get(), 0))) return hr;
        step = "start";
        if (hw && FAILED(hr = mft.As(&events))) return hr;
        readHeader(); readStreamInfo();
        mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
        if (FAILED(hr = mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0))) return hr;
        step = "ready"; return S_OK;
    }
    void readStreamInfo() {
        MFT_OUTPUT_STREAM_INFO si{}; mft->GetOutputStreamInfo(0, &si);
        givesSamples = si.dwFlags & (MFT_OUTPUT_STREAM_PROVIDES_SAMPLES | MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES);
        outSize = std::max<DWORD>(si.cbSize, 4u << 20);
    }
    void readHeader() {
        ComPtr<IMFMediaType> t; UINT8* b = nullptr; UINT32 n = 0;
        if (SUCCEEDED(mft->GetOutputCurrentType(0, &t)) && SUCCEEDED(t->GetAllocatedBlob(MF_MT_MPEG_SEQUENCE_HEADER, &b, &n))) {
            hc::makePacket(b, n, 0, sps, pps); CoTaskMemFree(b);
        }
    }
    HRESULT take(hc::VideoRing& ring) {
        MFT_OUTPUT_DATA_BUFFER d{}; ComPtr<IMFSample> mine; DWORD st = 0;
        if (!givesSamples) {
            ComPtr<IMFMediaBuffer> b; MFCreateSample(&mine); MFCreateMemoryBuffer(outSize, &b); mine->AddBuffer(b.Get()); d.pSample = mine.Get();
        }
        HRESULT hr = mft->ProcessOutput(0, 1, &d, &st);
        if (d.pEvents) d.pEvents->Release();
        ComPtr<IMFSample> s; if (givesSamples) adopt(s, d.pSample); else s = mine;
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            ComPtr<IMFMediaType> t; if (SUCCEEDED(hr = mft->GetOutputAvailableType(0, 0, &t))) hr = mft->SetOutputType(0, t.Get(), 0);
            readHeader(); readStreamInfo(); return FAILED(hr) ? hr : S_FALSE;
        }
        if (FAILED(hr)) return hr;
        if (inFlight > 0) inFlight--;
        if (!s) return E_FAIL;
        ComPtr<IMFMediaBuffer> b; BYTE* p; DWORD n; LONGLONG t = 0; s->GetSampleTime(&t);
        if (FAILED(hr = s->ConvertToContiguousBuffer(&b)) || FAILED(hr = b->Lock(&p, nullptr, &n))) return hr;
        ring.push(hc::makePacket(p, n, t, sps, pps));
        b->Unlock(); return S_OK;
    }
};

// Compresses the clip's sound to AAC when saving.
inline std::vector<hc::Bytes> encodeAac(const std::vector<int16_t>& pcm, hc::Bytes& asc) {
    std::vector<hc::Bytes> out; asc = {0x11, 0x90};
    ComPtr<IMFTransform> m;
    HRESULT hr = CoCreateInstance(CLSID_AACMFTEncoder, nullptr, CLSCTX_INPROC_SERVER, __uuidof(IMFTransform), (void**)m.GetAddressOf());
    if (FAILED(hr)) { logf("sound encoder missing (0x%08lx)", hr); return out; }
    auto type = [&](REFGUID sub, UINT32 avg) {
        ComPtr<IMFMediaType> t; MFCreateMediaType(&t);
        t->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio); t->SetGUID(MF_MT_SUBTYPE, sub); t->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
        t->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, hc::RATE); t->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, hc::CH); t->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, avg);
        return t;
    };
    auto it = type(MFAudioFormat_PCM, hc::RATE * 4); it->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    if (FAILED(hr = m->SetOutputType(0, type(MFAudioFormat_AAC, 20000).Get(), 0)) || FAILED(hr = m->SetInputType(0, it.Get(), 0))) { logf("sound encoder setup failed (0x%08lx)", hr); return out; }
    ComPtr<IMFMediaType> cur; UINT8* ud = nullptr; UINT32 un = 0;
    if (SUCCEEDED(m->GetOutputCurrentType(0, &cur)) && SUCCEEDED(cur->GetAllocatedBlob(MF_MT_USER_DATA, &ud, &un))) { if (un > 12) asc.assign(ud + 12, ud + un); CoTaskMemFree(ud); }
    m->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0); m->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    auto drainOut = [&] {
        for (;;) {
            ComPtr<IMFSample> s; ComPtr<IMFMediaBuffer> b; MFCreateSample(&s); MFCreateMemoryBuffer(8192, &b); s->AddBuffer(b.Get());
            MFT_OUTPUT_DATA_BUFFER d{}; d.pSample = s.Get(); DWORD st;
            HRESULT r = m->ProcessOutput(0, 1, &d, &st); if (d.pEvents) d.pEvents->Release();
            if (FAILED(r)) return;
            BYTE* p; DWORD n; if (SUCCEEDED(b->Lock(&p, nullptr, &n))) { if (n) out.push_back(hc::Bytes(p, p + n)); b->Unlock(); }
        }
    };
    const size_t step = 4096 * hc::CH;
    for (size_t i = 0; i < pcm.size(); i += step) {
        size_t n = std::min(step, pcm.size() - i); ComPtr<IMFSample> s; ComPtr<IMFMediaBuffer> b; BYTE* p;
        MFCreateSample(&s); MFCreateMemoryBuffer(DWORD(n * 2), &b); b->Lock(&p, nullptr, nullptr); memcpy(p, &pcm[i], n * 2); b->Unlock(); b->SetCurrentLength(DWORD(n * 2)); s->AddBuffer(b.Get());
        s->SetSampleTime(LONGLONG(i / hc::CH) * hc::SEC / hc::RATE); s->SetSampleDuration(LONGLONG(n / hc::CH) * hc::SEC / hc::RATE);
        if (FAILED(hr = m->ProcessInput(0, s.Get(), 0))) { logf("sound encoder input failed (0x%08lx)", hr); break; }
        drainOut();
    }
    m->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0); m->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0); drainOut();
    return out;
}
