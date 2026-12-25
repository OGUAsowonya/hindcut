// Shows "Hindcut" on the user's Discord profile through the Discord app on this PC.
// Off unless the user turns it on. Never sends the game name, clip names or any video.
#pragma once
#include "core.h"
#include "win.h"
#include <atomic>
#include <condition_variable>
#include <thread>

class Discord {
public:
    enum { OFF, LOOKING, CONNECTED, BAD_ID };
    std::atomic<int> status{OFF};
    std::string website;             // set once at the start
    // What friends see. start is Unix time in seconds; recording false clears it.
    void show(bool recording, int seconds, int saved, int64_t start) {
        std::string a = recording ? hc::discordActivity(seconds, saved, start, website) : "null";
        { std::lock_guard g(m); if (a == wanted) return; wanted = a; } cv.notify_all();
    }
    void set(bool on, const std::string& id) {
        stop(); if (!on || !hc::discordId(id)) return;
        quit = false; status = LOOKING; ResetEvent(done); std::atomic<bool> up{false};
        th = std::thread([this, id, &up] { DuplicateHandle(GetCurrentProcess(), GetCurrentThread(), GetCurrentProcess(), &handle, 0, FALSE, DUPLICATE_SAME_ACCESS); up = true; run(id); });
        while (!up) Sleep(0);
    }
    void stop() {
        if (th.joinable()) { { std::lock_guard g(m); quit = true; } cv.notify_all(); for (int i = 0; i < 40 && WaitForSingleObject(done, 50) != WAIT_OBJECT_0; i++) CancelSynchronousIo(handle); th.join(); CloseHandle(handle); handle = nullptr; }
        status = OFF;
    }
    ~Discord() { stop(); }
private:
    std::thread th; std::mutex m; std::condition_variable cv; bool quit = false; std::string wanted = "null";
    HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr), handle = nullptr;

    bool rest(int ms) { std::unique_lock l(m); return !cv.wait_for(l, std::chrono::milliseconds(ms), [&] { return quit; }); }   // false when quitting
    static bool send(HANDLE p, int op, const std::string& json) { auto f = hc::rpcFrame(op, json); DWORD n; return WriteFile(p, f.data(), DWORD(f.size()), &n, nullptr) && n == f.size(); }
    // 1 got a message, 0 nothing waiting, -1 connection lost
    static int read(HANDLE p, int& op, std::string& body) {
        DWORD have = 0; uint8_t h[8]; DWORD n;
        if (!PeekNamedPipe(p, h, 8, &n, &have, nullptr)) return -1;
        if (n < 8) return 0;
        uint32_t len; memcpy(&op, h, 4); memcpy(&len, h + 4, 4); if (len > 65536) return -1; if (have < 8 + len) return 0;
        body.resize(8 + len); if (!ReadFile(p, body.data(), 8 + len, &n, nullptr) || n != 8 + len) return -1; body.erase(0, 8); return 1;
    }
    void run(std::string id) {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
        while (rest(0)) {
            HANDLE p = INVALID_HANDLE_VALUE;
            for (int i = 0; i < 10 && p == INVALID_HANDLE_VALUE; i++) p = CreateFileW((L"\\\\.\\pipe\\discord-ipc-" + std::to_wstring(i)).c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, SECURITY_SQOS_PRESENT | SECURITY_ANONYMOUS, nullptr);
            if (p != INVALID_HANDLE_VALUE) { bool bad = talk(p, id); CloseHandle(p); if (bad) { status = BAD_ID; break; } }
            status = LOOKING; if (!rest(30000)) break;       // Discord is closed: look again in half a minute
        }
        SetEvent(done);
    }
    bool talk(HANDLE p, const std::string& id) {             // true if Discord does not accept the ID
        if (!send(p, 0, "{\"v\":1,\"client_id\":\"" + id + "\"}")) return false;
        int op = 0, got = 0; std::string body, last = "null";
        for (int i = 0; i < 100 && !(got = read(p, op, body)); i++) if (!rest(100)) return false;
        if (got != 1) return false;
        if (op == 2) { logf("discord refused: %s", body.substr(0, 200).c_str()); return body.find("4000") != std::string::npos; }
        status = CONNECTED; logf("discord connected");
        for (int n = 1;; n++) {
            while ((got = read(p, op, body)) == 1) {
                if (op == 2) { logf("discord closed: %s", body.substr(0, 200).c_str()); return false; }
                if (op == 3 && !send(p, 4, body)) return false;
                if (body.find("\"evt\":\"ERROR\"") != std::string::npos) logf("discord error: %s", body.substr(0, 300).c_str());
            }
            if (got < 0) { logf("discord went away"); return false; }
            std::string w; { std::lock_guard g(m); w = wanted; }
            if (w != last) {
                if (!send(p, 1, "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(GetCurrentProcessId()) + ",\"activity\":" + w + "},\"nonce\":\"" + std::to_string(n) + "\"}")) return false;
                last = w;
            }
            if (!rest(5000)) { if (last != "null") send(p, 1, "{\"cmd\":\"SET_ACTIVITY\",\"args\":{\"pid\":" + std::to_string(GetCurrentProcessId()) + ",\"activity\":null},\"nonce\":\"bye\"}"); return false; }
        }
    }
};
