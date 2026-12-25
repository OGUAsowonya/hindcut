// The small "Clip saved" note in the corner. Windows keeps it out of every recording and screenshot.
// It never takes the focus or the mouse, and it is a normal window: nothing is put into the game.
#pragma once
#include "win.h"
#include <string>

class Popup {
public:
    void show(HMONITOR mon, const std::wstring& title, const std::wstring& line, bool good) {
        if (!make()) return;
        head = title; text = line; ok = good; alpha = 255; UINT dx = 96, dy = 96; GetDpiForMon(mon, dx, dy); dpi = int(dx);
        MONITORINFO mi{}; mi.cbSize = sizeof mi; if (!GetMonitorInfoW(mon, &mi)) return; int w = S(286), h = S(66), gap = S(22);
        SetWindowPos(wnd, HWND_TOPMOST, mi.rcMonitor.right - w - gap, mi.rcMonitor.top + gap, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        SetLayeredWindowAttributes(wnd, 0, alpha, LWA_ALPHA); InvalidateRect(wnd, nullptr, TRUE); KillTimer(wnd, 2); SetTimer(wnd, 1, 2000, nullptr);
    }
    void close() { if (wnd) DestroyWindow(wnd); wnd = nullptr; }
private:
    HWND wnd = nullptr; bool broken = false, ok = true; int dpi = 96; BYTE alpha = 255; std::wstring head, text;
    int S(int v) const { return MulDiv(v, dpi, 96); }
    static void GetDpiForMon(HMONITOR m, UINT& x, UINT& y) { auto f = (HRESULT (WINAPI*)(HMONITOR, int, UINT*, UINT*))(void*)GetProcAddress(LoadLibraryW(L"shcore.dll"), "GetDpiForMonitor"); if (f) f(m, 0, &x, &y); }
    bool make() {
        if (wnd) return true; if (broken) return false;
        static ATOM cls = [] { WNDCLASSW c{}; c.lpfnWndProc = proc; c.hInstance = GetModuleHandleW(nullptr); c.lpszClassName = L"HindcutPopup"; return RegisterClassW(&c); }(); (void)cls;
        wnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT, L"HindcutPopup", L"", WS_POPUP, 0, 0, 10, 10, nullptr, nullptr, GetModuleHandleW(nullptr), this);
        if (wnd && !SetWindowDisplayAffinity(wnd, 0x11 /* never captured, Windows 10 2004 and newer */)) { logf("popup off: it cannot be kept out of recordings here (%lu)", GetLastError()); DestroyWindow(wnd); wnd = nullptr; }
        if (!wnd) { broken = true; return false; }
        int round = 2; auto f = (HRESULT (WINAPI*)(HWND, DWORD, LPCVOID, DWORD))(void*)GetProcAddress(LoadLibraryW(L"dwmapi.dll"), "DwmSetWindowAttribute"); if (f) f(wnd, 33, &round, sizeof round);
        return true;
    }
    void line(HDC d, const std::wstring& t, int y, int px, int weight, COLORREF c) {
        HFONT f = CreateFontW(-S(px), 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI"); auto o = SelectObject(d, f); SetTextColor(d, c); SetBkMode(d, TRANSPARENT);
        RECT r{S(64), S(y), S(274), S(y + 24)}; DrawTextW(d, t.c_str(), -1, &r, DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX); SelectObject(d, o); DeleteObject(f);
    }
    void paint() {
        PAINTSTRUCT ps; HDC d = BeginPaint(wnd, &ps); RECT r; GetClientRect(wnd, &r); auto fill = [&](RECT q, COLORREF c) { HBRUSH b = CreateSolidBrush(c); FillRect(d, &q, b); DeleteObject(b); };
        fill(r, RGB(30, 27, 36)); const int h[4] = {11, 17, 29, 21};
        for (int i = 0; i < 4; i++) fill({S(20 + i * 8), S(48 - h[i]), S(25 + i * 8), S(48)}, !ok ? RGB(255, 196, 107) : i < 2 ? RGB(106, 96, 115) : RGB(255, 169, 192));
        line(d, head, 10, 15, 600, RGB(247, 243, 246)); line(d, text, 31, 13, 400, RGB(165, 157, 171)); EndPaint(wnd, &ps);
    }
    static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
        if (m == WM_NCCREATE) SetWindowLongPtrW(h, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
        auto p = (Popup*)GetWindowLongPtrW(h, GWLP_USERDATA);
        if (p && m == WM_PAINT && p->wnd) { p->paint(); return 0; }
        if (m == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
        if (p && m == WM_TIMER) {
            if (w == 1) { KillTimer(h, 1); SetTimer(h, 2, 30, nullptr); }
            else if (p->alpha > 40) { p->alpha = BYTE(p->alpha - 40); SetLayeredWindowAttributes(h, 0, p->alpha, LWA_ALPHA); }
            else { KillTimer(h, 2); ShowWindow(h, SW_HIDE); }
            return 0;
        }
        return DefWindowProcW(h, m, w, l);
    }
};
