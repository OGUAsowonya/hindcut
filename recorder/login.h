// "Log in with Discord": the normal browser login (OAuth2 with PKCE), so no password and no secret ever touches Hindcut.
// Hindcut only reads the display name and picture, then throws the access away. Hindcut opens once somebody is logged in; after that it also works offline.
#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include "core.h"
#include "win.h"
#include <bcrypt.h>
#include <shellapi.h>
#include <winhttp.h>
#include <atomic>

struct LoginResult { int state = 2; std::string name; hc::Bytes avatar; };   // state 0 = worked, 2 = failed, 3 = cancelled

namespace login {
constexpr int PORT = 47823;
inline const char* REDIRECT = "http://127.0.0.1:47823/callback";
inline std::string random() { uint8_t b[32]; if (BCryptGenRandom(nullptr, b, 32, BCRYPT_USE_SYSTEM_PREFERRED_RNG)) return ""; return hc::base64(b, 32, true); }
inline std::string sha256(const std::string& s) {
    BCRYPT_ALG_HANDLE a; BCRYPT_HASH_HANDLE h; uint8_t o[32]{}; if (BCryptOpenAlgorithmProvider(&a, BCRYPT_SHA256_ALGORITHM, nullptr, 0)) return "";
    bool ok = !BCryptCreateHash(a, &h, nullptr, 0, nullptr, 0, 0); if (ok) { ok = !BCryptHashData(h, (PUCHAR)s.data(), ULONG(s.size()), 0) && !BCryptFinishHash(h, o, 32, 0); BCryptDestroyHash(h); }
    BCryptCloseAlgorithmProvider(a, 0); return ok ? hc::base64(o, 32, true) : "";
}
// One HTTPS request. Returns the HTTP status, or 0.
inline int https(const wchar_t* host, const wchar_t* verb, const std::wstring& path, const std::wstring& headers, const std::string& body, hc::Bytes& out) {
    out.clear(); struct H { HINTERNET h = nullptr; ~H() { if (h) WinHttpCloseHandle(h); } } s, c, r; DWORD st = 0, n = sizeof st;
    s.h = WinHttpOpen(L"Hindcut/0.14 (Windows)", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0); if (!s.h) return 0; WinHttpSetTimeouts(s.h, 8000, 8000, 8000, 8000);
    c.h = WinHttpConnect(s.h, host, INTERNET_DEFAULT_HTTPS_PORT, 0); if (!c.h) return 0;
    r.h = WinHttpOpenRequest(c.h, verb, path.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE); if (!r.h) return 0;
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER; WinHttpSetOption(r.h, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof never);
    if (!WinHttpSendRequest(r.h, headers.empty() ? nullptr : headers.c_str(), headers.empty() ? 0 : DWORD(-1), body.empty() ? nullptr : (void*)body.data(), DWORD(body.size()), DWORD(body.size()), 0) || !WinHttpReceiveResponse(r.h, nullptr)) { logf("login: connection problem %lu", GetLastError()); return 0; }
    WinHttpQueryHeaders(r.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &st, &n, nullptr);
    for (;;) { uint8_t b[8192]; DWORD got = 0; if (!WinHttpReadData(r.h, b, sizeof b, &got)) return 0; if (!got) break; out.insert(out.end(), b, b + got); if (out.size() > 2'000'000) return 0; }
    return int(st);
}
// Waits for the browser to come back to this PC with the answer.
inline int waitForBrowser(SOCKET server, const std::string& state, std::string& code, std::atomic<bool>& cancel) {
    int64_t until = nowTicks() + 180 * hc::SEC;
    while (!cancel && nowTicks() < until) {
        fd_set f; FD_ZERO(&f); FD_SET(server, &f); timeval tv{0, 250000}; if (select(0, &f, nullptr, nullptr, &tv) <= 0) continue;
        SOCKET c = accept(server, nullptr, nullptr); if (c == INVALID_SOCKET) continue;
        DWORD ms = 2000; setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (char*)&ms, sizeof ms); setsockopt(c, SOL_SOCKET, SO_SNDTIMEO, (char*)&ms, sizeof ms);
        std::string q; char b[4096]; while (q.size() < 16384 && q.find("\r\n\r\n") == std::string::npos) { int n = recv(c, b, sizeof b, 0); if (n <= 0) break; q.append(b, size_t(n)); }
        auto p = hc::parseCallback(q); bool mine = p.valid && p.state == state, good = mine && !p.code.empty();
        std::string page = std::string("<!doctype html><meta charset=utf-8><title>Hindcut</title><body style=\"background:#09080b;color:#f7f3f6;font:18px Segoe UI,sans-serif;display:grid;place-items:center;height:90vh;text-align:center\"><div><h1>") + (good ? "Almost done" : mine ? "Login cancelled" : "Nothing to see here") + "</h1><p>" + (mine ? "You can close this tab and go back to Hindcut." : "") + "</p></div>";
        std::string h = std::string(p.valid ? "HTTP/1.1 200 OK" : "HTTP/1.1 404 Not Found") + "\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\nReferrer-Policy: no-referrer\r\nConnection: close\r\nContent-Length: " + std::to_string(page.size()) + "\r\n\r\n" + page;
        send(c, h.data(), int(h.size()), 0); shutdown(c, SD_SEND); closesocket(c);
        if (good) { code = p.code; return 0; } if (mine) return 3;
    }
    return 3;
}
inline LoginResult run(const std::string& id, std::atomic<bool>& cancel) {
    LoginResult r; WSADATA w; if (WSAStartup(MAKEWORD(2, 2), &w)) return r; struct Clean { SOCKET s = INVALID_SOCKET; ~Clean() { if (s != INVALID_SOCKET) closesocket(s); WSACleanup(); } } k;
    std::string verifier = random(), state = random(), challenge = sha256(verifier); if (verifier.empty() || state.empty() || challenge.empty()) return r;
    k.s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); BOOL only = TRUE; setsockopt(k.s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (char*)&only, sizeof only);
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(PORT); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    if (bind(k.s, (sockaddr*)&a, sizeof a) || listen(k.s, 4)) { logf("login: port busy %d", WSAGetLastError()); return r; }
    std::string u = "https://discord.com/oauth2/authorize?response_type=code&scope=identify&client_id=" + id + "&state=" + state + "&redirect_uri=http%3A%2F%2F127.0.0.1%3A47823%2Fcallback&code_challenge_method=S256&code_challenge=" + challenge;
    if ((INT_PTR)ShellExecuteW(nullptr, L"open", std::wstring(u.begin(), u.end()).c_str(), nullptr, nullptr, SW_SHOWNORMAL) <= 32) { logf("login: could not open the browser"); return r; }
    std::string code; r.state = waitForBrowser(k.s, state, code, cancel); if (r.state) return r; r.state = 2;
    hc::Bytes o; const std::wstring form = L"Content-Type: application/x-www-form-urlencoded";
    int st = https(L"discord.com", L"POST", L"/api/v10/oauth2/token", form, "grant_type=authorization_code&client_id=" + id + "&code=" + hc::urlEncode(code) + "&redirect_uri=" + hc::urlEncode(REDIRECT) + "&code_verifier=" + verifier, o);
    std::string js(o.begin(), o.end()), token = hc::jsonTop(js, "access_token"); if (st != 200 || token.empty()) { logf("login: Discord answered %d %s", st, hc::jsonTop(js, "error").c_str()); return r; }
    st = https(L"discord.com", L"GET", L"/api/v10/users/@me", L"Authorization: Bearer " + std::wstring(token.begin(), token.end()), "", o); js.assign(o.begin(), o.end());
    std::string uid = hc::jsonTop(js, "id"), pic = hc::jsonTop(js, "avatar"); r.name = hc::jsonTop(js, "global_name"); if (r.name.empty()) r.name = hc::jsonTop(js, "username");
    if (st == 200 && !r.name.empty()) {
        r.state = 0; auto plain = [](const std::string& s) { return !s.empty() && s.size() < 80 && s.find_first_not_of("0123456789abcdefghijklmnopqrstuvwxyz_") == std::string::npos; };
        if (plain(uid) && plain(pic)) { std::string p = "/avatars/" + uid + "/" + pic + ".png?size=128"; if (https(L"cdn.discordapp.com", L"GET", std::wstring(p.begin(), p.end()), L"", "", o) == 200 && o.size() > 8 && !memcmp(o.data(), "\x89PNG", 4)) r.avatar = o; }
    } else logf("login: profile answered %d", st);
    https(L"discord.com", L"POST", L"/api/v10/oauth2/token/revoke", form, "client_id=" + id + "&token=" + hc::urlEncode(token) + "&token_type_hint=access_token", o);   // we do not need it any more
    return r;
}
}
