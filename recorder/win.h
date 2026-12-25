// Windows headers plus a few newer Windows interfaces our compiler does not ship.
// Interface ids come from Microsoft's public API (checked against the MIT-licensed windows-rs).
#pragma once
#undef WINVER
#undef _WIN32_WINNT
#undef NTDDI_VERSION
#undef NOMINMAX
#define WINVER 0x0A00
#define _WIN32_WINNT 0x0A00
#define NTDDI_VERSION 0x0A000006
#define NOMINMAX
#include <windows.h>
#include <initguid.h>
#include <d3d11_4.h>
#include <dxgi1_6.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mferror.h>
#include <mftransform.h>
#include <codecapi.h>
#include <strmif.h>
#include <wmcodecdsp.h>
#include <audioclient.h>
#include <mmdeviceapi.h>
#include <roapi.h>
#include <winstring.h>
#include <inspectable.h>
#include <wrl/client.h>
using Microsoft::WRL::ComPtr;
// Takes over an object we already own. Do NOT use ComPtr::Attach here: the version in mingw-w64 11 adds one
// reference too many, so the object is never freed. tests/run.sh checks for this.
template <class T, class U> void adopt(ComPtr<T>& p, U* raw) { *p.ReleaseAndGetAddressOf() = static_cast<T*>(raw); }
__CRT_UUID_DECL(ICodecAPI, 0x901db4c7, 0x31ce, 0x41a2, 0x85,0xdc,0x8f,0xa0,0xbf,0x41,0xb8,0xda)

struct SizeI32 { int32_t w, h; };
#define IFACE(name, base) struct name; struct name : base
#define PURE_ virtual HRESULT STDMETHODCALLTYPE

IFACE(ICapItem, IInspectable) { PURE_ DisplayName(HSTRING*) = 0; PURE_ Size(SizeI32*) = 0; PURE_ Closed(void*, int64_t*) = 0; PURE_ RemoveClosed(int64_t) = 0; };
__CRT_UUID_DECL(ICapItem, 0x79c3f95b, 0x31f7, 0x4ec2, 0xa4,0x64,0x63,0x2e,0xf5,0xd3,0x07,0x60)
IFACE(ICapItemInterop, IUnknown) { PURE_ CreateForWindow(HWND, REFIID, void**) = 0; PURE_ CreateForMonitor(HMONITOR, REFIID, void**) = 0; };
__CRT_UUID_DECL(ICapItemInterop, 0x3628e81b, 0x3cac, 0x4c60, 0xb7,0xf4,0x23,0xce,0x0e,0x0c,0x33,0x56)
IFACE(ICapSession, IInspectable) { PURE_ StartCapture() = 0; };
__CRT_UUID_DECL(ICapSession, 0x814e42a9, 0xf70f, 0x4ad7, 0x93,0x9b,0xfd,0xdc,0xc6,0xeb,0x88,0x0d)
IFACE(ICapSession3, IInspectable) { PURE_ get_IsBorderRequired(boolean*) = 0; PURE_ put_IsBorderRequired(boolean) = 0; };
__CRT_UUID_DECL(ICapSession3, 0xf2cdd966, 0x22ae, 0x5ea1, 0x95,0x96,0x3a,0x28,0x93,0x44,0xc3,0xbe)
IFACE(ICapSession5, IInspectable) { PURE_ get_MinUpdateInterval(int64_t*) = 0; PURE_ put_MinUpdateInterval(int64_t) = 0; };
__CRT_UUID_DECL(ICapSession5, 0x67c0ea62, 0x1f85, 0x5061, 0x92,0x5a,0x23,0x9b,0xe0,0xac,0x09,0xcb)
IFACE(ICapFrame, IInspectable) { PURE_ Surface(IInspectable**) = 0; PURE_ SystemRelativeTime(int64_t*) = 0; PURE_ ContentSize(SizeI32*) = 0; };
__CRT_UUID_DECL(ICapFrame, 0xfa50c623, 0x38da, 0x4b32, 0xac,0xf3,0xfa,0x97,0x34,0xad,0x80,0x0e)
IFACE(ICapPool, IInspectable) {
    PURE_ Recreate(IInspectable*, int32_t, int32_t, SizeI32) = 0; PURE_ TryGetNextFrame(ICapFrame**) = 0;
    PURE_ FrameArrived(void*, int64_t*) = 0; PURE_ RemoveFrameArrived(int64_t) = 0;
    PURE_ CreateCaptureSession(ICapItem*, ICapSession**) = 0; PURE_ DispatcherQueue(void**) = 0;
};
__CRT_UUID_DECL(ICapPool, 0x24eb6d22, 0x1975, 0x422e, 0x82,0xe7,0x78,0x0d,0xbd,0x8d,0xdf,0x24)
IFACE(ICapPoolStatics2, IInspectable) { PURE_ CreateFreeThreaded(IInspectable*, int32_t, int32_t, SizeI32, ICapPool**) = 0; };
__CRT_UUID_DECL(ICapPoolStatics2, 0x589b103f, 0x6bbc, 0x5df5, 0xa9,0x91,0x02,0xe2,0x8b,0x3b,0x66,0xd5)
IFACE(IDxgiAccess, IUnknown) { PURE_ GetInterface(REFIID, void**) = 0; };
__CRT_UUID_DECL(IDxgiAccess, 0xa9b3d012, 0x3df2, 0x4ee3, 0xb8,0xd1,0x86,0x95,0xf4,0x57,0xd3,0xc1)
IFACE(IClosableX, IInspectable) { PURE_ Close() = 0; };
__CRT_UUID_DECL(IClosableX, 0x30d5a829, 0x7fa4, 0x4026, 0x83,0xbb,0xd7,0x5b,0xae,0x4e,0xa9,0x9e)
IFACE(IWinrtD3DDevice, IInspectable) { PURE_ Trim() = 0; };
__CRT_UUID_DECL(IWinrtD3DDevice, 0xa37624ab, 0x8d5f, 0x4650, 0x9d,0x3e,0x9e,0xae,0x3d,0x9b,0xc6,0x70)

// "Record only this program's sound" (Windows 10 2004 and newer)
struct ProcLoopbackParams { int type; DWORD pid; int mode; };   // type 1 = process loopback, mode 0 = this program and its children

template <class T> void closeWinrt(ComPtr<T>& p) { ComPtr<IClosableX> c; if (p && SUCCEEDED(p.As(&c))) c->Close(); p.Reset(); }

inline int64_t nowTicks() {
    static const int64_t f = []{ LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x.QuadPart; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return c.QuadPart / f * 10'000'000 + c.QuadPart % f * 10'000'000 / f;
}
// Sleep(1) can really take 16 ms on Windows. This one is accurate and does not change the PC's global timer.
inline void shortWait(int microseconds) {
    struct T { HANDLE h = CreateWaitableTimerExW(nullptr, nullptr, 2 /*high resolution*/, TIMER_ALL_ACCESS); ~T() { if (h) CloseHandle(h); } }; static thread_local T t;
    LARGE_INTEGER d; d.QuadPart = -10LL * microseconds; if (!t.h || !SetWaitableTimer(t.h, &d, 0, nullptr, nullptr, FALSE)) { Sleep(1); return; } WaitForSingleObject(t.h, 50);
}
void logf(const char* fmt, ...) __attribute__((format(gnu_printf, 1, 2)));
