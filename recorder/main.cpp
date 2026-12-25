// Hindcut: the app window, tray icon and hotkey around the recorder.
#include "login.h"
#include "recorder.h"
#include "webview_api.h"
#include "discord.h"
#include "exporter.h"
#include "popup.h"
#include <map>
#include <set>
#include <shobjidl.h>
#include <ctime>
#include <shellapi.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <cstdarg>
#include <cstdio>
#include <mmsystem.h>
#include <dwmapi.h>

static std::wstring gDir, gData; /* program files; settings and log */ static std::mutex gLogLock; static FILE* gLog;
void logf(const char* fmt, ...) {
    std::lock_guard g(gLogLock); if (!gLog) return;
    SYSTEMTIME t; GetLocalTime(&t); fprintf(gLog, "%02d:%02d:%02d.%03d  ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds);
    va_list a; va_start(a, fmt); vfprintf(gLog, fmt, a); va_end(a); fputc('\n', gLog); fflush(gLog);
}
static std::string utf8(const std::wstring& w) { int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), nullptr, 0, nullptr, nullptr); std::string s(size_t(n), 0); WideCharToMultiByte(CP_UTF8, 0, w.data(), int(w.size()), s.data(), n, nullptr, nullptr); return s; }
static std::wstring wide(const std::string& s) { int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0); std::wstring w(size_t(n), 0); MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), w.data(), n); return w; }

static Recorder rec; static HWND gWnd, gGameWnd; static std::wstring gGame, gKey = L"Alt+F10"; static bool gOn = true, gAlways, gPageBroken; static ULONGLONG gLastFront;
static bool gKeyOk, gCapturing, gGameInFront, gToldTray;
static std::wstring gClips; static std::atomic<int> gExport{-1};   // percent, or -1 when idle
static const UINT WM_TRAY = WM_APP + 1, WM_SAVED = WM_APP + 2, WM_PICK = WM_APP + 3, WM_EXPORTED = WM_APP + 4, WM_PERCENT = WM_APP + 5, WM_QUITAPP = WM_APP + 6, WM_LOGIN = WM_APP + 7; /* the installer sends the last one */ static UINT gTaskbarMade;
struct Saved { bool ok; std::wstring text; int seconds; bool silent; };
static Popup gNote; static bool gPopup = true;
struct Exported { bool ok, share; std::wstring file; };

// Name tag on shared clips. Corner: 0 top left, 1 top right, 2 bottom left, 3 bottom right.
static std::wstring gTag; static bool gTagOn; static int gCorner = 3;
// Discord login: only a name and a picture, kept on this PC.
static std::wstring gUser; static std::atomic<int> gLogin{0}; static std::atomic<bool> gLoginCancel{false};
// Discord status
static Discord gDiscord; static bool gDiscordOn; static std::wstring gDiscordId; static int gSavedCount; static int64_t gSince;
// Hindcut's own Discord application ID. It is public, not a secret.
static const WCHAR* DISCORD_ID = L"1585748458625835131";
// The "Get Hindcut" button on Discord. Keep this empty until the address belongs to us and the site is online:
// a link to an address nobody owns could be bought by a stranger and used for malware.
static const char* WEBSITE = "https://hindcut.org";

// ---------------- settings.ini ----------------
static std::wstring ini() { return gData + L"\\settings.ini"; }
static void put(const WCHAR* k, const std::wstring& v) { WritePrivateProfileStringW(L"hindcut", k, v.c_str(), ini().c_str()); }
static std::wstring get(const WCHAR* k, const WCHAR* d) { WCHAR b[200]; GetPrivateProfileStringW(L"hindcut", k, d, b, 200, ini().c_str()); return b; }
// Nobody logged in means: no recording, no hotkey, no clips on screen.
static bool loggedIn() { return !gUser.empty(); }
static std::wstring gKey2; static bool gKey2Ok = true; constexpr int LONG_CLIP = 120;   // the second hotkey; empty = off
static void setKeys() {
    UnregisterHotKey(gWnd, 1); UnregisterHotKey(gWnd, 2); gKeyOk = gKey2Ok = true; rec.setLong(gKey2.empty() ? 0 : LONG_CLIP); if (!loggedIn()) return;
    auto add = [](int id, const std::wstring& k) { hc::Hotkey h; bool ok = hc::parseHotkey(utf8(k), h) && RegisterHotKey(gWnd, id, h.mods | MOD_NOREPEAT, h.vk); logf("hotkey %ls: %s", k.c_str(), ok ? "ok" : "already used by another app"); return ok; };
    gKeyOk = add(1, gKey); if (!gKey2.empty()) gKey2Ok = add(2, gKey2);
}

// ---------------- the page inside the window (WebView2, part of Windows 11) ----------------
template <class A, class B> struct Callback final : IUnknown {
    ULONG refs = 0; GUID id; std::function<void(A, B)> f;
    Callback(GUID g, std::function<void(A, B)> fn) : id(g), f(std::move(fn)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, void** o) override { if (r == IID_IUnknown || r == id) { *o = this; AddRef(); return S_OK; } *o = nullptr; return E_NOINTERFACE; }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
    ULONG STDMETHODCALLTYPE Release() override { ULONG n = --refs; if (!n) delete this; return n; }
    virtual HRESULT STDMETHODCALLTYPE Invoke(A a, B b) { f(a, b); return S_OK; }
};
static const GUID ON_ENV{0x4e8a3389,0xc9d8,0x4bd2,{0xb6,0xb5,0x12,0x4f,0xee,0x6c,0xc1,0x4d}}, ON_CTL{0x6c4819f3,0xc9b7,0x4260,{0x81,0x27,0xc9,0xf5,0xbd,0xe7,0xf6,0x8c}},
    ON_MSG{0x57213f19,0x00e6,0x49fa,{0x8e,0x07,0x89,0x8e,0xa0,0x1e,0xcb,0xd2}}, ON_NAV{0x9adbe429,0xf36d,0x432b,{0x9d,0xdc,0xf8,0x88,0x1f,0xbd,0x76,0xe3}},
    ON_NEW{0xd4c185fe,0xc81c,0x4989,{0x97,0xaf,0x2d,0x3f,0xa7,0xab,0x56,0x51}}, ON_FAIL{0x79e0aea4,0x990b,0x42d9,{0xaa,0x1d,0x0f,0xcc,0x2e,0x5b,0xc7,0xf1}};
static ComPtr<ICoreWebView2Controller> gCtl; static ComPtr<ICoreWebView2> gWeb; static bool gPageReady, gOpening; static int gOpenId; static std::string gLastClips;
static void onMessage(const std::wstring&);

static void toPage(const std::string& json) { if (gWeb && gPageReady) gWeb->PostWebMessageAsJson(wide(json).c_str()); }
static void closePage() {
    gOpenId++; gOpening = gPageReady = false; gWeb.Reset(); if (gCtl) { gCtl->Close(); gCtl.Reset(); logf("window page closed"); }
    if (gCapturing) { gCapturing = false; setKeys(); }
}
static void fitPage() { if (gCtl) { RECT r; GetClientRect(gWnd, &r); gCtl->SetBounds(r); } }
static void pageProblem(HRESULT hr) {
    logf("window page failed 0x%08lx", hr); gOpening = false; gPageBroken = true;
    MessageBoxW(gWnd, L"Hindcut is still recording and the hotkey works, but its window could not open.\n\nInstall \"Microsoft Edge WebView2 Runtime\" from Microsoft's website, then open Hindcut again. Details are in log.txt.", L"Hindcut", MB_ICONWARNING);
}
static void openPage() {
    if (gCtl || gOpening || gPageBroken) return;
    gOpening = true; int id = ++gOpenId;
    static HMODULE dll = LoadLibraryW((gDir + L"\\WebView2Loader.dll").c_str());
    auto create = dll ? (HRESULT (WINAPI*)(PCWSTR, PCWSTR, void*, IUnknown*))(void*)GetProcAddress(dll, "CreateCoreWebView2EnvironmentWithOptions") : nullptr;
    WCHAR base[MAX_PATH] = L""; SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, base);
    std::wstring data = std::wstring(base) + L"\\Hindcut"; CreateDirectoryW(data.c_str(), nullptr);
    if (!create) { pageProblem(HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND)); return; }
    HRESULT hr = create(nullptr, data.c_str(), nullptr, new Callback<HRESULT, ICoreWebView2Environment*>(ON_ENV, [id](HRESULT hr, ICoreWebView2Environment* env) {
        if (id != gOpenId) return;
        if (FAILED(hr) || !env) { pageProblem(hr); return; }
        hr = env->CreateCoreWebView2Controller(gWnd, new Callback<HRESULT, ICoreWebView2Controller*>(ON_CTL, [id](HRESULT hr, ICoreWebView2Controller* c) {
            if (id != gOpenId) { if (c) c->Close(); return; }
            if (FAILED(hr) || !c) { pageProblem(hr); return; }
            gOpening = false; gCtl = c; void* raw = nullptr; c->CoreWebView2(&raw); adopt(gWeb, (ICoreWebView2*)raw);
            ComPtr<ICoreWebView2Controller2> c2; if (SUCCEEDED(gCtl.As(&c2))) c2->SetDefaultBackgroundColor({255, 9, 8, 11});
            ComPtr<ICoreWebView2_3> w3; if (FAILED(hr = gWeb.As(&w3))) { closePage(); pageProblem(hr); return; }
            raw = nullptr; gWeb->Settings(&raw); ComPtr<ICoreWebView2Settings> s; adopt(s, (ICoreWebView2Settings*)raw);
            if (s) { s->SetAreDevToolsEnabled(FALSE); s->SetAreDefaultContextMenusEnabled(FALSE); s->SetIsStatusBarEnabled(FALSE); s->SetIsZoomControlEnabled(FALSE); s->SetAreHostObjectsAllowed(FALSE);
                ComPtr<ICoreWebView2Settings3> s3; if (SUCCEEDED(s.As(&s3))) s3->SetAreBrowserAcceleratorKeysEnabled(FALSE); }
            CreateDirectoryW(gClips.c_str(), nullptr);
            HRESULT a = w3->SetVirtualHostNameToFolderMapping(L"app.hindcut.example", (gDir + L"\\ui").c_str(), 2), b = w3->SetVirtualHostNameToFolderMapping(L"clips.hindcut.example", gClips.c_str(), 2);
            INT64 tok;
            gWeb->add_WebMessageReceived(new Callback<ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs*>(ON_MSG, [](ICoreWebView2*, ICoreWebView2WebMessageReceivedEventArgs* e) { LPWSTR t = nullptr; if (SUCCEEDED(e->TryGetWebMessageAsString(&t)) && t) { std::wstring m = t; CoTaskMemFree(t); onMessage(m); } }), &tok);
            // The window only ever shows our own page. No websites.
            gWeb->add_NavigationStarting(new Callback<ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs*>(ON_NAV, [](ICoreWebView2*, ICoreWebView2NavigationStartingEventArgs* e) { LPWSTR u = nullptr; e->Uri(&u); if (!u || wcsncmp(u, L"https://app.hindcut.example/", 28)) e->SetCancel(TRUE); CoTaskMemFree(u); }), &tok);
            gWeb->add_NewWindowRequested(new Callback<ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs*>(ON_NEW, [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* e) { e->SetHandled(TRUE); }), &tok);
            gWeb->add_ProcessFailed(new Callback<ICoreWebView2*, IUnknown*>(ON_FAIL, [](ICoreWebView2*, IUnknown*) { logf("window page crashed, reopening"); PostMessageW(gWnd, WM_APP, 0, 0); }), &tok);
            fitPage(); gCtl->SetIsVisible(TRUE); hr = gWeb->Navigate(L"https://app.hindcut.example/index.html"); gCtl->MoveFocus(0);
            logf("window page opened (0x%08lx, 0x%08lx, 0x%08lx)", a, b, hr);
        }));
        if (FAILED(hr)) pageProblem(hr);
    }));
    if (FAILED(hr)) pageProblem(hr);
}

static bool autoStart();
// ---------------- what the page shows ----------------
struct Clip { std::wstring file; int64_t time, size; };
// Favourites are a plain list of file names.
static std::set<std::wstring> gFav; static std::wstring favPath() { return gData + L"\\favourites.txt"; }
static void loadFavourites() { if (FILE* f = _wfopen(favPath().c_str(), L"rb")) { std::string all, l; char b[4096]; size_t n; while ((n = fread(b, 1, sizeof b, f)) > 0) all.append(b, n); fclose(f); for (char c : all) if (c == '\n') { if (!l.empty()) gFav.insert(wide(l)); l.clear(); } else if (c != '\r') l += c; } }
static void saveFavourites() { if (FILE* f = _wfopen(favPath().c_str(), L"wb")) { for (auto& n : gFav) { auto s = utf8(n) + "\n"; fwrite(s.data(), 1, s.size(), f); } fclose(f); } }
// Does the clip have game and microphone apart? The track name is near the start of the file.
static bool hasMic(const std::wstring& file, int64_t size) {
    static std::map<std::wstring, bool> seen; auto key = file + L"|" + std::to_wstring(size); auto it = seen.find(key); if (it != seen.end()) return it->second;
    bool yes = false; if (FILE* f = _wfopen((gClips + L"\\" + file).c_str(), L"rb")) { std::string b(1 << 20, 0); b.resize(fread(b.data(), 1, b.size(), f)); fclose(f); yes = b.find("Hindcut mic") != std::string::npos; } else return false;
    return seen[key] = yes;
}
static std::vector<Clip> clips() {
    std::vector<Clip> v; WIN32_FIND_DATAW d; HANDLE h = FindFirstFileW((gClips + L"\\*.mp4").c_str(), &d);
    if (h != INVALID_HANDLE_VALUE) { do { if (!(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) v.push_back({d.cFileName, ((int64_t(d.ftLastWriteTime.dwHighDateTime) << 32 | d.ftLastWriteTime.dwLowDateTime) - 116444736000000000LL) / 10000, int64_t(d.nFileSizeHigh) << 32 | d.nFileSizeLow}); } while (FindNextFileW(h, &d)); FindClose(h); }
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.time > b.time; }); return v;
}
static void sendClips(bool force) {
    std::string j = "{\"type\":\"clips\",\"clips\":[";
    if (loggedIn()) for (auto& c : clips()) { if (j.back() == '}') j += ','; j += "{\"file\":" + hc::jsonText(utf8(c.file)) + ",\"time\":" + std::to_string(c.time) + ",\"size\":" + std::to_string(c.size) + (gFav.count(c.file) ? ",\"fav\":true" : "") + (hasMic(c.file, c.size) ? ",\"apart\":true" : "") + "}"; }
    j += "]}"; if (force || j != gLastClips) toPage(j); gLastClips = j;
}
static void sendState() {
    if (!gPageReady) return;
    std::string bars; for (auto b : rec.perSecond()) bars += (bars.empty() ? "" : ",") + std::to_string(b);
    auto yes = [](bool b) { return b ? "true" : "false"; };
    toPage(std::string("{\"type\":\"state\",\"on\":") + yes(gOn) + ",\"always\":" + yes(gAlways) + ",\"quality\":" + std::to_string(int(rec.level)) + ",\"active\":" + yes(rec.active) + ",\"failed\":" + yes(rec.failed) + ",\"game\":" + hc::jsonText(utf8(gGame)) + ",\"seconds\":" + std::to_string(int(rec.seconds)) +
        ",\"sound\":\"" + (rec.sound ? "everything" : "game") + "\",\"hotkey\":" + hc::jsonText(utf8(gKey)) + ",\"hotkey2\":" + hc::jsonText(utf8(gKey2)) + ",\"hotkey2Ok\":" + yes(gKey2Ok || gCapturing) + ",\"popup\":" + yes(gPopup) + ",\"mic\":" + yes(rec.mic) + ",\"start\":" + yes(autoStart()) + ",\"folder\":" + hc::jsonText(utf8(gClips)) + ",\"builtin\":" + yes(*DISCORD_ID != 0) + ",\"login\":" + std::to_string(int(gLogin)) + ",\"tag\":" + yes(gTagOn) + ",\"name\":" + hc::jsonText(utf8(gTag)) + ",\"corner\":" + std::to_string(gCorner) + ",\"discord\":" + yes(gDiscordOn) + ",\"discordId\":" + yes(!gDiscordId.empty()) + ",\"discordStatus\":" + std::to_string(int(gDiscord.status)) + ",\"hotkeyOk\":" + yes(gKeyOk || gCapturing) + ",\"bars\":[" + bars + "]}");
}
static void toast(const std::wstring& t, bool good) { toPage("{\"type\":\"toast\",\"good\":" + std::string(good ? "true" : "false") + ",\"text\":" + hc::jsonText(utf8(t)) + "}"); }

// ---------------- tray icon ----------------
static void tray(DWORD what, const WCHAR* note = nullptr) {
    NOTIFYICONDATAW n{}; n.cbSize = sizeof n; n.hWnd = gWnd; n.uID = 1; n.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP; n.uCallbackMessage = WM_TRAY;
    n.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(rec.active ? 1 : 2), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_SHARED);
    lstrcpynW(n.szTip, !loggedIn() ? L"Hindcut: log in to start" : rec.active ? L"Hindcut: recording" : gOn ? L"Hindcut: waiting for a game" : L"Hindcut: paused", 128);
    if (note) { n.uFlags |= NIF_INFO; n.dwInfoFlags = NIIF_NOSOUND; lstrcpynW(n.szInfoTitle, L"Hindcut keeps running", 64); lstrcpynW(n.szInfo, note, 256); }
    Shell_NotifyIconW(what, &n);
}
static void showWindow() { ShowWindow(gWnd, IsIconic(gWnd) ? SW_RESTORE : SW_SHOW); SetForegroundWindow(gWnd); gPageBroken = false; openPage(); }
// Records only when wanted. Without a game nothing runs, unless "Always" is chosen.
static void applyRecording() {
    bool want = loggedIn() && gOn && (gAlways || !gGame.empty()); if (want == rec.active) return;
    if (want) { rec.start(); gSince = time(nullptr); } else rec.end();
    tray(NIM_MODIFY);
}
static void togglePause() { gOn = !gOn; logf("%s by you", gOn ? "resumed" : "paused"); applyRecording(); tray(NIM_MODIFY); sendState(); }

// ---------------- saving ----------------
static void chime(bool good) {
    static std::vector<uint8_t> snd[2]; static std::mutex m; std::lock_guard g(m); auto& b = snd[good];
    if (b.empty()) {
        const int r = 44100, n = r / 4; std::vector<int16_t> s(n);
        for (int i = 0; i < n; i++) { double t = double(i) / r, f = good ? (t < 0.09 ? 660 : 990) : 220; s[size_t(i)] = int16_t(5000 * sin(6.2831853 * f * t) * std::min(1.0, t * 200) * exp(-7 * t)); }
        auto u32 = [&](uint32_t v) { for (int i = 0; i < 4; i++) b.push_back(uint8_t(v >> (8 * i))); }; auto str = [&](const char* c) { b.insert(b.end(), c, c + 4); };
        str("RIFF"); u32(uint32_t(36 + n * 2)); str("WAVE"); str("fmt "); u32(16); u32(0x10001); u32(r); u32(r * 2); u32(0x100002); str("data"); u32(uint32_t(n * 2));
        b.insert(b.end(), (uint8_t*)s.data(), (uint8_t*)s.data() + n * 2);
    }
    PlaySoundW((LPCWSTR)b.data(), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}
static void saveClip(int want) {
    if (!loggedIn()) return;
    if (!rec.active) { chime(false); toast(gOn ? L"Nothing to save yet. Recording starts when a fullscreen game opens." : L"Recording is paused. Press Resume first.", false); return; }
    int64_t t = nowTicks(); std::wstring name = gGame.empty() ? L"Clip" : gGame; bool noGame = rec.sound == int(Sound::Game) && gGame.empty();
    std::thread([t, name, noGame, want, dir = gClips] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        bool silent = false; int got = 0; std::wstring p = rec.save(t, dir, name, want, silent, got); chime(!p.empty());
        std::wstring say = p.empty() ? L"Could not save the clip. Details are in log.txt." : silent && noGame ? L"Clip saved without sound, because no game was found." : silent ? L"Clip saved. It was silent the whole time." : L"Clip saved";
        PostMessageW(gWnd, WM_SAVED, 0, (LPARAM)new Saved{!p.empty(), say, got, silent}); CoUninitialize();
    }).detach();
}

// ---------------- which game is in front? Public window info only, never the game's process. ----------------
static void setGame(HWND w, DWORD pid, const std::wstring& name) { gGameWnd = w; gGame = name; rec.gamePid = pid; }
static void findGame() {
    // After you leave or close the game, keep the last seconds for one more minute so you can still save them.
    if (!gGame.empty() && GetTickCount64() - gLastFront > 60000 && !(gAlways && IsWindow(gGameWnd))) { logf("no game in front for a minute"); setGame(nullptr, 0, L""); }
    gGameInFront = false;
    HWND f = GetForegroundWindow(); if (!f || f == gWnd) return;
    DWORD pid = 0; GetWindowThreadProcessId(f, &pid); if (!pid || pid == GetCurrentProcessId()) return;
    WCHAR cls[64] = L"", title[200] = L""; GetClassNameW(f, cls, 64);
    for (auto x : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"XamlExplorerHostIslandWindow", L"ForegroundStaging", L"Windows.UI.Core.CoreWindow", L"MozillaWindowClass", L"Chrome_WidgetWin_1", L"XamlWindow"}) if (!wcscmp(cls, x)) return;   // desktop parts and browsers
    RECT r; GetWindowRect(f, &r); HMONITOR m = MonitorFromWindow(f, MONITOR_DEFAULTTONEAREST); MONITORINFO mi{}; mi.cbSize = sizeof mi; GetMonitorInfoW(m, &mi);
    if (IsZoomed(f) && (GetWindowLongW(f, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return;       // a normal maximised window
    if (r.left > mi.rcMonitor.left || r.top > mi.rcMonitor.top || r.right < mi.rcMonitor.right || r.bottom < mi.rcMonitor.bottom) return;
    if (!wcscmp(cls, L"ApplicationFrameWindow")) {   // Microsoft Store apps: the real program sits inside this frame
        HWND in = FindWindowExW(f, nullptr, L"Windows.UI.Core.CoreWindow", nullptr); if (!in) return; GetWindowThreadProcessId(in, &pid);
    }
    gGameInFront = true; gLastFront = GetTickCount64(); rec.monitor = m; if (f == gGameWnd && pid == rec.gamePid) return;
    GetWindowTextW(f, title, 200); std::wstring name = hc::cleanName(title);
    logf("fullscreen game: %ls (class %ls, window %ldx%ld)", name.c_str(), cls, r.right - r.left, r.bottom - r.top); setGame(f, pid, name);
}

// ---------------- start with Windows ----------------
static const WCHAR* RUN = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
static std::wstring runLine() { WCHAR p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH); return L"\"" + std::wstring(p) + L"\" --hidden"; }
static bool autoStart() { WCHAR b[600] = L""; DWORD n = sizeof b; return RegGetValueW(HKEY_CURRENT_USER, RUN, L"Hindcut", RRF_RT_REG_SZ, nullptr, b, &n) == ERROR_SUCCESS && runLine() == b; }
static void setAutoStart(bool on) {
    std::wstring v = runLine(); LSTATUS e = on ? RegSetKeyValueW(HKEY_CURRENT_USER, RUN, L"Hindcut", REG_SZ, v.c_str(), DWORD((v.size() + 1) * 2)) : RegDeleteKeyValueW(HKEY_CURRENT_USER, RUN, L"Hindcut");
    logf("start with Windows %s: %ld", on ? "on" : "off", e);
}

// ---------------- log in with Discord ----------------
static std::wstring avatarPath() { return gData + L"\\avatar.png"; }
static void sendUser() {
    hc::Bytes b; if (!gUser.empty()) if (FILE* f = _wfopen(avatarPath().c_str(), L"rb")) { b.resize(1'500'000); b.resize(fread(b.data(), 1, b.size(), f)); fclose(f); }
    toPage("{\"type\":\"user\",\"name\":" + hc::jsonText(utf8(gUser)) + ",\"avatar\":\"" + (b.empty() ? "" : "data:image/png;base64," + hc::base64(b.data(), b.size(), false)) + "\"}");
}
static void startLogin() {
    if (gLogin == 1 || !hc::discordId(utf8(gDiscordId))) return;
    gLogin = 1; gLoginCancel = false; logf("login started");
    std::thread([id = utf8(gDiscordId)] { auto r = new LoginResult(login::run(id, gLoginCancel)); PostMessageW(gWnd, WM_LOGIN, 0, (LPARAM)r); }).detach();
}
static void finishLogin(LoginResult* r) {
    logf("login finished: %s", r->state == 0 ? "ok" : r->state == 3 ? "cancelled" : "failed"); gLogin = gLoginCancel ? 0 : r->state;
    if (r->state == 0) {
        gUser = hc::cleanTag(wide(r->name)); put(L"user", hc::iniPack(gUser)); DeleteFileW(avatarPath().c_str());
        if (!r->avatar.empty()) if (FILE* f = _wfopen(avatarPath().c_str(), L"wb")) { fwrite(r->avatar.data(), 1, r->avatar.size(), f); fclose(f); }
        if (gTag.empty()) { gTag = gUser; put(L"name", hc::iniPack(gTag)); }
        setKeys(); applyRecording(); tray(NIM_MODIFY); sendUser(); sendClips(true); toast(L"Logged in as " + gUser, false); showWindow();
    }
    delete r; sendState();
}

// ---------------- trim and share ----------------
static std::wstring shareDir() { WCHAR t[MAX_PATH]; GetTempPathW(MAX_PATH, t); std::wstring d = std::wstring(t) + L"Hindcut"; CreateDirectoryW(d.c_str(), nullptr); return d; }
// Copies made for Discord are temporary. Ones older than a day are removed when Hindcut starts.
static void cleanShares() {
    std::wstring d = shareDir(); WIN32_FIND_DATAW f; HANDLE h = FindFirstFileW((d + L"\\*.mp4").c_str(), &f); if (h == INVALID_HANDLE_VALUE) return;
    FILETIME n; GetSystemTimeAsFileTime(&n); auto v = [](FILETIME x) { return int64_t(x.dwHighDateTime) << 32 | x.dwLowDateTime; };
    do if (v(n) - v(f.ftLastWriteTime) > 86400 * hc::SEC) DeleteFileW((d + L"\\" + f.cFileName).c_str()); while (FindNextFileW(h, &f)); FindClose(h);
}
static bool copyFile(const std::wstring& p) {      // same as Ctrl+C on the file in Explorer
    size_t n = sizeof(DROPFILES) + (p.size() + 2) * 2; HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, n), e = GlobalAlloc(GMEM_MOVEABLE, 4); if (!g || !e) return false;
    auto d = (DROPFILES*)GlobalLock(g); d->pFiles = sizeof(DROPFILES); d->fWide = TRUE; memcpy(d + 1, p.c_str(), p.size() * 2); GlobalUnlock(g); *(DWORD*)GlobalLock(e) = DROPEFFECT_COPY; GlobalUnlock(e);
    bool open = false; for (int i = 0; i < 10 && !(open = OpenClipboard(gWnd)); i++) Sleep(20);
    if (!open) { GlobalFree(g); GlobalFree(e); return false; }
    EmptyClipboard(); bool ok = SetClipboardData(CF_HDROP, g); if (!ok) GlobalFree(g); if (!SetClipboardData(RegisterClipboardFormatW(L"Preferred DropEffect"), e)) GlobalFree(e); CloseClipboard(); return ok;
}
static void startExport(bool share, double from, double to, const std::wstring& file, int game, int mic, int crop) {
    if (gExport >= 0) { toast(L"Still working on the last one", false); return; }
    std::wstring stem = file.substr(0, file.rfind(L'.')); ExportJob j; j.src = gClips + L"\\" + file; j.start = int64_t(from * 1e7); j.end = int64_t(to * 1e7); j.maxBytes = share ? hc::DISCORD_BYTES : 0; j.game = game; j.mic = mic; j.crop = crop; if (gTagOn) { j.tag = gTag; j.corner = gCorner; }
    if (share) j.dst = shareDir() + L"\\" + stem + L".mp4";
    else { SYSTEMTIME s; GetLocalTime(&s); WCHAR n[40]; swprintf(n, 40, L" %04d-%02d-%02d %02d-%02d-%02d", s.wYear, s.wMonth, s.wDay, s.wHour, s.wMinute, s.wSecond); size_t cut = stem.size() > 20 && stem[stem.size() - 20] == L' ' ? stem.size() - 20 : stem.size(); j.dst = gClips + L"\\" + stem.substr(0, cut) + n + L".mp4"; }
    gExport = 0;
    std::thread([j, share] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED); SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        bool ok = exportClip(j, [](double p) { int v = int(p * 100); if (v != gExport) { gExport = v; PostMessageW(gWnd, WM_PERCENT, WPARAM(v), 0); } });
        PostMessageW(gWnd, WM_EXPORTED, 0, (LPARAM)new Exported{ok, share, j.dst}); CoUninitialize();
    }).detach();
}
static void pickFolder() {
    ComPtr<IFileOpenDialog> d; if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d)))) return;
    d->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST); d->SetTitle(L"Where should Hindcut save clips?"); if (d->Show(gWnd) != S_OK) return;
    ComPtr<IShellItem> i; LPWSTR p = nullptr; if (FAILED(d->GetResult(&i)) || FAILED(i->GetDisplayName(SIGDN_FILESYSPATH, &p))) return;
    gClips = p; CoTaskMemFree(p); while (gClips.size() > 3 && gClips.back() == L'\\') gClips.pop_back();
    WritePrivateProfileStringW(L"hindcut", L"folder", hc::iniPack(gClips).c_str(), ini().c_str()); logf("save folder changed"); PostMessageW(gWnd, WM_APP, 0, 0);
}

// ---------------- buttons on the page ----------------
static bool known(const std::wstring& f) { for (auto& c : clips()) if (c.file == f) return true; return false; }
static void onMessage(const std::wstring& m) {
    size_t c = m.find(L':'); std::wstring k = m.substr(0, c), a = c == std::wstring::npos ? L"" : m.substr(c + 1);
    if (!loggedIn() && k != L"ready" && k != L"login" && k != L"logout" && k != L"discordid") return;
    if (k == L"ready") { gPageReady = true; sendUser(); sendClips(true); }
    else if (k == L"save") { saveClip(rec.seconds); return; }
    else if (k == L"pause") { togglePause(); return; }
    else if (k == L"folder") { CreateDirectoryW(gClips.c_str(), nullptr); ShellExecuteW(nullptr, L"open", gClips.c_str(), nullptr, nullptr, SW_SHOW); }
    else if (k == L"sound") { rec.sound = a == L"everything"; put(L"sound", rec.sound ? L"everything" : L"game"); logf("sound setting: %ls", a.c_str()); }
    else if (k == L"length") { int s = hc::cleanLength(_wtoi(a.c_str())); rec.setLength(s); put(L"seconds", std::to_wstring(s)); logf("clip length: %d s", s); }
    else if (k == L"when") { gAlways = a == L"always"; put(L"record", gAlways ? L"always" : L"games"); logf("record: %ls", a.c_str()); applyRecording(); }
    else if (k == L"quality") { rec.level = std::clamp(_wtoi(a.c_str()), 0, 2); put(L"quality", std::to_wstring(int(rec.level))); logf("quality: %ls", a.c_str()); }
    else if (k == L"mic") { rec.mic = a == L"on"; put(L"mic", a); logf("microphone: %ls", a.c_str()); }
    else if (k == L"login") startLogin();
    else if (k == L"logout") {
        if (gLogin == 1) gLoginCancel = true;
        else { gUser.clear(); put(L"user", L""); DeleteFileW(avatarPath().c_str()); gLogin = 0; logf("logged out"); setKeys(); applyRecording(); tray(NIM_MODIFY); sendUser(); sendClips(true); }
    }
    else if (k == L"tag") { gTagOn = a == L"on"; put(L"name_tag", a); }
    else if (k == L"name") { gTag = hc::cleanTag(a); put(L"name", hc::iniPack(gTag)); }
    else if (k == L"corner") { gCorner = std::clamp(_wtoi(a.c_str()), 0, 3); put(L"name_corner", std::to_wstring(gCorner)); }
    else if (k == L"rename") {
        size_t p = a.find(L'|'); std::wstring f = a.substr(0, p), to = f; if (p == std::wstring::npos || !known(f)) return;
        std::wstring stem = f.substr(0, f.rfind(L'.')), date = stem.size() > 20 && stem[stem.size() - 20] == L' ' && stem[stem.size() - 15] == L'-' ? stem.substr(stem.size() - 20) : L"", want = hc::cleanName(a.substr(p + 1)) + date + L".mp4";
        if (want != f) { bool ok = false; for (int i = 0; i < 20 && !(ok = MoveFileExW((gClips + L"\\" + f).c_str(), (gClips + L"\\" + want).c_str(), 0)); i++) { if (GetLastError() == ERROR_ALREADY_EXISTS) break; Sleep(50); }
            if (ok) { to = want; if (gFav.erase(f)) { gFav.insert(to); saveFavourites(); } } else { logf("rename failed %lu", GetLastError()); toast(L"Could not rename the clip. That name may be taken.", false); } }
        toPage("{\"type\":\"renamed\",\"from\":" + hc::jsonText(utf8(f)) + ",\"file\":" + hc::jsonText(utf8(to)) + "}"); sendClips(true);
    }
    else if (k == L"start") setAutoStart(a == L"on");
    else if (k == L"pick") { PostMessageW(gWnd, WM_PICK, 0, 0); return; }
    else if (k == L"share" || k == L"cut") {
        // from | to | file | game volume | microphone volume | crop position (-1 = whole picture)
        std::vector<std::wstring> v(1); for (wchar_t ch : a) if (ch == L'|') v.emplace_back(); else v.back() += ch;
        if (v.size() != 6 || !known(v[2])) return;
        double from = wcstod(v[0].c_str(), nullptr), to = wcstod(v[1].c_str(), nullptr); auto num = [&](size_t i, int lo, int hi) { return std::clamp(_wtoi(v[i].c_str()), lo, hi); };
        if (from >= 0 && to > from && to < 100000) startExport(k == L"share", from, to, v[2], num(3, 0, 200), num(4, 0, 200), num(5, -1, 1000));
        return;
    }
    else if (k == L"discord") { gDiscordOn = a == L"on"; put(L"discord", gDiscordOn ? L"on" : L"off"); logf("discord status: %ls", a.c_str()); gDiscord.set(gDiscordOn, utf8(gDiscordId)); }
    else if (k == L"discordid" && !*DISCORD_ID && hc::discordId(utf8(a))) { gDiscordId = a; put(L"discord_id", a); gDiscord.set(gDiscordOn, utf8(a)); }
    else if (k == L"capture") { gCapturing = a == L"1"; if (gCapturing) { UnregisterHotKey(gWnd, 1); UnregisterHotKey(gWnd, 2); } else setKeys(); }
    else if (k == L"hotkey") { hc::Hotkey h; if (hc::parseHotkey(utf8(a), h)) { gKey = a; setKeys(); put(L"hotkey", a); } }
    else if (k == L"hotkey2") { hc::Hotkey h; if (a.empty() || hc::parseHotkey(utf8(a), h)) { gKey2 = a; setKeys(); put(L"hotkey2", a); } }
    else if (k == L"popup") { gPopup = a == L"on"; put(L"popup", a); if (gPopup) gNote.show(MonitorFromWindow(gWnd, MONITOR_DEFAULTTOPRIMARY), L"Clip saved", L"This is how it looks", true); }
    else if (k == L"fav") { size_t p = a.find(L'|'); std::wstring f = p == std::wstring::npos ? L"" : a.substr(p + 1); if (!known(f)) return; if (a[0] == L'1') gFav.insert(f); else gFav.erase(f); saveFavourites(); sendClips(true); }
    else if (k == L"show" && known(a)) { PIDLIST_ABSOLUTE p = ILCreateFromPathW((gClips + L"\\" + a).c_str()); if (p) { SHOpenFolderAndSelectItems(p, 0, nullptr, 0); ILFree(p); } }
    else if (k == L"delete" && known(a)) {
        std::wstring p = gClips + L"\\" + a; p.push_back(0); SHFILEOPSTRUCTW o{}; o.hwnd = gWnd; o.wFunc = FO_DELETE; o.pFrom = p.c_str(); o.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_WANTNUKEWARNING;
        int e = SHFileOperationW(&o); bool ok = !e && !o.fAnyOperationsAborted; if (ok && gFav.erase(a)) saveFavourites(); toast(ok ? L"Clip moved to the Recycle Bin" : L"Could not delete the clip. Close it in other apps first.", false); sendClips(false);
    }
    sendState();
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM w, LPARAM l) {
    static int tick, inGame;
    if (m == gTaskbarMade && m) { tray(NIM_ADD); return 0; }
    switch (m) {
    case WM_HOTKEY: logf("hotkey %d pressed", int(w)); saveClip(w == 2 ? LONG_CLIP : int(rec.seconds)); return 0;
    case WM_APP: closePage(); if (IsWindowVisible(h) && !IsIconic(h)) openPage(); return 0;
    case WM_QUITAPP: DestroyWindow(h); return 0;
    case WM_LOGIN: finishLogin((LoginResult*)l); return 0;
    case WM_PICK: pickFolder(); return 0;
    case WM_PERCENT: toPage("{\"type\":\"export\",\"percent\":" + std::to_string(int(w)) + "}"); return 0;
    case WM_EXPORTED: {
        auto e = (Exported*)l; gExport = -1; bool ok = e->ok && (!e->share || copyFile(e->file)); toPage("{\"type\":\"export\",\"percent\":-1}"); if (!e->share) sendClips(false);
        toast(ok ? e->share ? L"Copied. Press Ctrl+V in Discord." : L"Saved as a new clip" : e->ok ? L"The clip is ready, but another app is blocking the clipboard. Try again." : L"That did not work. Details are in log.txt.", false); delete e; return 0; }
    case WM_SAVED: { auto s = (Saved*)l; gSavedCount += s->ok;
        if (gPopup && GetForegroundWindow() != h) { HMONITOR m = rec.monitor; if (!m) m = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY); gNote.show(m, s->ok ? L"Clip saved" : L"Clip not saved", !s->ok ? L"Details are in log.txt" : std::to_wstring(s->seconds) + (s->silent ? L" seconds, without sound" : L" seconds"), s->ok); }
        sendClips(false); toast(s->text, s->ok); delete s; return 0; }
    case WM_TIMER:   // once a second
        findGame(); applyRecording(); tick++; if (gDiscordOn) gDiscord.show(rec.active, rec.seconds, gSavedCount, gSince);
        if (gGameInFront) { if (++inGame == 5) closePage(); }          // the window's page is closed while you play
        else { inGame = 0; if (IsWindowVisible(h) && !IsIconic(h)) openPage(); sendState(); if (tick % 3 == 0 && gPageReady) sendClips(false); }
        return 0;
    case WM_SIZE: if (w == SIZE_MINIMIZED) closePage(); else if (IsWindowVisible(h)) { openPage(); fitPage(); } return 0;
    case WM_SETFOCUS: if (gCtl) gCtl->MoveFocus(0); return 0;
    case WM_ERASEBKGND: { RECT r; GetClientRect(h, &r); static HBRUSH b = CreateSolidBrush(RGB(9,8,11)); FillRect((HDC)w, &r, b); return 1; }
    case WM_GETMINMAXINFO: { int d = int(GetDpiForWindow(h)); if (!d) d = 96; ((MINMAXINFO*)l)->ptMinTrackSize = {MulDiv(740, d, 96), MulDiv(560, d, 96)}; return 0; }
    case WM_DPICHANGED: { auto r = (RECT*)l; SetWindowPos(h, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER | SWP_NOACTIVATE); return 0; }
    case WM_TRAY:
        if (LOWORD(l) == WM_LBUTTONUP) showWindow();
        else if (LOWORD(l) == WM_RBUTTONUP) {
            HMENU p = CreatePopupMenu(); AppendMenuW(p, 0, 1, L"Open Hindcut"); AppendMenuW(p, rec.active ? 0 : MF_GRAYED, 2, L"Save clip"); AppendMenuW(p, loggedIn() ? 0 : MF_GRAYED, 3, gOn ? L"Pause recording" : L"Resume recording"); AppendMenuW(p, MF_SEPARATOR, 0, nullptr); AppendMenuW(p, 0, 4, L"Quit Hindcut"); SetMenuDefaultItem(p, 1, FALSE);
            POINT c; GetCursorPos(&c); SetForegroundWindow(h); int x = TrackPopupMenu(p, TPM_RETURNCMD | TPM_RIGHTBUTTON, c.x, c.y, 0, h, nullptr); DestroyMenu(p);
            if (x == 1) showWindow(); if (x == 2) saveClip(rec.seconds); if (x == 3) togglePause(); if (x == 4) DestroyWindow(h);
        }
        return 0;
    case WM_CLOSE: ShowWindow(h, SW_HIDE); closePage(); if (!gToldTray) { gToldTray = true; tray(NIM_MODIFY, L"It is next to the clock. Right-click it to pause or quit."); } return 0;
    case WM_DESTROY: closePage(); tray(NIM_DELETE); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR args, int) {
    WCHAR p[MAX_PATH]; GetModuleFileNameW(nullptr, p, MAX_PATH); gDir = p; gDir.resize(gDir.rfind(L'\\'));
    CreateMutexW(nullptr, TRUE, L"HindcutApp");
    if (GetLastError() == ERROR_ALREADY_EXISTS) { if (HWND o = FindWindowW(L"HindcutApp", nullptr)) { AllowSetForegroundWindow(ASFW_ANY); PostMessageW(o, WM_TRAY, 0, WM_LBUTTONUP); } return 0; }
    // One place for settings and the login, whichever copy of Hindcut is opened: the user's app data. Clips go to Videos.
    std::wstring clipHome = gDir + L"\\Clips"; gData = gDir;
    { WCHAR a[MAX_PATH] = L"", v[MAX_PATH] = L""; SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, a); SHGetFolderPathW(nullptr, CSIDL_MYVIDEO, nullptr, 0, v);
      if (*a) { gData = std::wstring(a) + L"\\Hindcut"; CreateDirectoryW(gData.c_str(), nullptr); } if (*v) clipHome = std::wstring(v) + L"\\Hindcut";
      // First start on this PC with an older copy's settings next to the program: take them over once.
      std::wstring old = gDir + L"\\settings.ini"; if (gData != gDir && GetFileAttributesW(old.c_str()) != INVALID_FILE_ATTRIBUTES && CopyFileW(old.c_str(), ini().c_str(), TRUE)) CopyFileW((gDir + L"\\avatar.png").c_str(), (gData + L"\\avatar.png").c_str(), TRUE); }
    gLog = _wfopen((gData + L"\\log.txt").c_str(), L"w");
    OleInitialize(nullptr); HRESULT mf = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    OSVERSIONINFOW v{}; v.dwOSVersionInfoSize = sizeof v; if (auto f = (LONG (WINAPI*)(OSVERSIONINFOW*))(void*)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")) f(&v);
    logf("Hindcut 0.14.1, Windows build %lu, media system 0x%08lx", v.dwBuildNumber, mf);
    if (FAILED(mf)) { MessageBoxW(nullptr, L"Windows media features are missing. If you have Windows \"N\", install the Media Feature Pack.", L"Hindcut", MB_ICONERROR); return 1; }
    { WCHAR b[600]; GetPrivateProfileStringW(L"hindcut", L"folder", clipHome.c_str(), b, 600, ini().c_str()); gClips = hc::iniUnpack(b); }
    gUser = hc::cleanTag(hc::iniUnpack(get(L"user", L"")));
    gTag = hc::cleanTag(hc::iniUnpack(get(L"name", L""))); gTagOn = get(L"name_tag", L"off") == L"on"; gCorner = std::clamp(_wtoi(get(L"name_corner", L"3").c_str()), 0, 3); rec.mic = get(L"mic", L"off") == L"on"; cleanShares(); rec.sound = get(L"sound", L"game") == L"everything"; rec.setLength(hc::cleanLength(_wtoi(get(L"seconds", L"30").c_str())));
    rec.level = std::clamp(_wtoi(get(L"quality", L"2").c_str()), 0, 2); gAlways = get(L"record", L"games") == L"always";
    gDiscordId = *DISCORD_ID ? DISCORD_ID : get(L"discord_id", L""); gDiscordOn = get(L"discord", L"off") == L"on"; gDiscord.website = WEBSITE; gDiscord.set(gDiscordOn, utf8(gDiscordId));
    gTaskbarMade = RegisterWindowMessageW(L"TaskbarCreated");
    WNDCLASSW wc{}; wc.lpfnWndProc = proc; wc.hInstance = inst; wc.lpszClassName = L"HindcutApp"; wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1)); wc.hCursor = LoadCursorW(nullptr, IDC_ARROW); RegisterClassW(&wc);
    int d = int(GetDpiForSystem());
    gWnd = CreateWindowW(L"HindcutApp", L"Hindcut", WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, MulDiv(1060, d, 96), MulDiv(740, d, 96), nullptr, nullptr, inst, nullptr);
    BOOL dark = TRUE; COLORREF bar = RGB(9,8,11), ink = RGB(165,157,171); DwmSetWindowAttribute(gWnd, 20, &dark, sizeof dark); DwmSetWindowAttribute(gWnd, 35, &bar, sizeof bar); DwmSetWindowAttribute(gWnd, 36, &ink, sizeof ink);
    logf("still logged in from last time: %s", loggedIn() ? "yes" : "no");
    gKey = get(L"hotkey", L"Alt+F10"); gKey2 = get(L"hotkey2", L""); gPopup = get(L"popup", L"on") == L"on"; loadFavourites(); setKeys(); tray(NIM_ADD); applyRecording(); if (!loggedIn() || !wcsstr(args, L"--hidden")) showWindow(); SetTimer(gWnd, 1, 1000, nullptr);
    MSG m; while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
    gLoginCancel = true; gNote.close(); gDiscord.stop(); rec.end(); logf("closed"); MFShutdown(); return 0;
}
