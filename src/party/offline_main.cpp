// party_editor.exe - the Party Edition editor without the game (2026-12-06, TheSplitScreenGuy: "allow people to use the editor
// when the game is not on, on first start have it require mvc2 to be on, then after that make a exe or something
// that runs the editor and opens it up").
//
// Sits in the game folder. On start:
//   - something already answers on 127.0.0.1:8765 (the game's editor, or another copy of this) -> opens the browser;
//   - the game runs but its editor isn't up yet -> waits for it, then opens the browser;
//   - no cache yet (<game>\party_cache\editor\complete.txt, written by the DLL the first time MvC2 runs) -> asks to
//     start the game once (Steam), waits for its editor and opens it;
//   - else serves the editor itself (editsrv.cpp + offline_stubs.cpp: same pages and saves, the game picks the
//     changes up at its next start), opens the browser and stays in the tray (Open editor / Quit). It quits by
//     itself when the game starts, so the game's own editor gets the port, and when the last editor tab closes
//     (not with --keep: then only when the game starts or from the tray).
// Another program on 8765: it serves on the next free port of 8766..8775 and opens the browser there (QoL review
// 2026-12-19). The game's own editor is always on 8765.
#define NOMINMAX
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#include <cstdio>
#include <share.h>
#include <string>
#include "editsrv.h"
#include "offline.h"
#include "presets.h"
#include "fxcolors.h"
#include "stagecfg.h"
#include "stagelight.h"

namespace editsrv {
int Port();   // editsrv.cpp: the port in use (0 = not yet, -1 = none); not in editsrv.h (QoL review 2026-12-19)
}

namespace {

constexpr wchar_t kGameExe[] = L"MarvelVsCapcomFightingCollection.exe";
constexpr wchar_t kSteamRun[] = L"steam://rungameid/2634890";
constexpr wchar_t kTitle[] = L"MvC2 Party Edition editor";
constexpr UINT kTrayMsg = WM_APP + 1;
constexpr UINT kCmdOpen = 1, kCmdQuit = 2;
constexpr int kQuitAfterLastTab = 6;   // s with no open tab after one was open
constexpr int kQuitIfNoTab = 180;      // s with no tab ever (the browser didn't open it)

FILE* g_logf = nullptr;
void Log(const char* s) {
    if (!g_logf) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(g_logf, "%02d:%02d:%02d %s\n", t.wHour, t.wMinute, t.wSecond, s);
    fflush(g_logf);
}

bool g_keep = false;   // --keep: don't quit when the last editor tab closes (QoL review 2026-12-19)

// (non-blocking with a short wait: Windows takes ~2 s to give up on a closed loopback port, too slow for 11 ports)
bool PortAnswers(int port = editsrv::kPort) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(u_short(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);
    bool ok = connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0;
    if (!ok && WSAGetLastError() == WSAEWOULDBLOCK) {
        fd_set w, e;
        FD_ZERO(&w); FD_ZERO(&e);
        FD_SET(s, &w); FD_SET(s, &e);
        timeval tv{0, 400 * 1000};
        ok = select(0, nullptr, &w, &e, &tv) > 0 && FD_ISSET(s, &w) && !FD_ISSET(s, &e);
    }
    closesocket(s);
    return ok;
}

// The Party editor (the game's or a party_editor.exe) answers on that port: GET /api/mode -> {"offline":...}
bool IsPartyEditor(int port) {
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == INVALID_SOCKET) return false;
    DWORD to = 1500;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
    setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&to), sizeof(to));
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(u_short(port));
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    bool ok = false;
    if (connect(s, reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0) {
        char req[128];
        const int n = sprintf_s(req, "GET /api/mode HTTP/1.1\r\nHost: 127.0.0.1:%d\r\nConnection: close\r\n\r\n", port);
        std::string got;
        if (n > 0 && send(s, req, n, 0) == n) {
            char buf[512];
            int k;
            while (got.size() < 4096 && (k = recv(s, buf, sizeof(buf), 0)) > 0) got.append(buf, size_t(k));
        }
        ok = got.find("\"offline\":") != std::string::npos;
    }
    closesocket(s);
    return ok;
}

// The port of a Party editor already up (8765..8775), 0 = none. All 11 ports are tried at once (300 ms in all).
int FindEditorPort() {
    constexpr int kN = 11;
    SOCKET ss[kN];
    bool up[kN] = {};
    for (int i = 0; i < kN; i++) {
        ss[i] = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (ss[i] == INVALID_SOCKET) continue;
        u_long nb = 1;
        ioctlsocket(ss[i], FIONBIO, &nb);
        sockaddr_in a{};
        a.sin_family = AF_INET;
        a.sin_port = htons(u_short(editsrv::kPort + i));
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        up[i] = connect(ss[i], reinterpret_cast<sockaddr*>(&a), sizeof(a)) == 0;
    }
    const DWORD t0 = GetTickCount();
    for (;;) {
        fd_set w;
        FD_ZERO(&w);
        for (int i = 0; i < kN; i++) if (ss[i] != INVALID_SOCKET && !up[i]) FD_SET(ss[i], &w);
        const DWORD gone = GetTickCount() - t0;
        if (!w.fd_count || gone >= 300) break;
        timeval tv{0, long(300 - gone) * 1000};
        if (select(0, nullptr, &w, nullptr, &tv) <= 0) break;
        for (int i = 0; i < kN; i++) if (ss[i] != INVALID_SOCKET && FD_ISSET(ss[i], &w)) up[i] = true;
    }
    for (int i = 0; i < kN; i++) if (ss[i] != INVALID_SOCKET) closesocket(ss[i]);
    for (int i = 0; i < kN; i++) if (up[i] && IsPartyEditor(editsrv::kPort + i)) return editsrv::kPort + i;
    return 0;
}

void OpenUrl(int port) {
    wchar_t url[64];
    swprintf_s(url, L"http://127.0.0.1:%d/", port);
    ShellExecuteW(nullptr, L"open", url, nullptr, nullptr, SW_SHOWNORMAL);
}

bool GameRunning() {
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{sizeof(pe)};
    bool found = false;
    for (BOOL ok = Process32FirstW(snap, &pe); ok && !found; ok = Process32NextW(snap, &pe))
        found = _wcsicmp(pe.szExeFile, kGameExe) == 0;
    CloseHandle(snap);
    return found;
}

void OpenBrowser() { editsrv::OpenInBrowser(); }

// Another copy of this editor already serving (TheSplitScreenGuy 2026-12-10: "if i bring up a new session, it asks me if i want to
// kill any existing sessions and then reconnect"): close it - its window gets WM_CLOSE (tray icon removed, port let
// go), a copy that doesn't go within 5 s is ended - then wait for the port to be free. False = it is still up.
bool CloseOtherEditors(int port) {
    const DWORD me = GetCurrentProcessId();
    int asked = 0;
    for (HWND w = FindWindowW(L"PartyEditorOffline", nullptr); w; w = FindWindowExW(nullptr, w, L"PartyEditorOffline", nullptr)) {
        DWORD pid = 0; GetWindowThreadProcessId(w, &pid);
        if (pid && pid != me) { PostMessageW(w, WM_CLOSE, 0, 0); asked++; }
    }
    char line[96]; sprintf_s(line, "closing %d running editor(s)", asked); Log(line);
    for (int i = 0; i < 50 && PortAnswers(port); i++) Sleep(100);
    if (PortAnswers(port)) {   // still up: end every other party_editor.exe
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap != INVALID_HANDLE_VALUE) {
            wchar_t self[MAX_PATH]; GetModuleFileNameW(nullptr, self, MAX_PATH);
            const wchar_t* base = wcsrchr(self, L'\\'); base = base ? base + 1 : self;
            PROCESSENTRY32W pe{sizeof(pe)};
            for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe))
                if (pe.th32ProcessID != me && _wcsicmp(pe.szExeFile, base) == 0)
                    if (HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, pe.th32ProcessID)) {
                        TerminateProcess(h, 0); WaitForSingleObject(h, 3000); CloseHandle(h);
                        Log("an editor did not close - ended it");
                    }
            CloseHandle(snap);
        }
        for (int i = 0; i < 30 && PortAnswers(port); i++) Sleep(100);
    }
    return !PortAnswers(port);
}

// Waits (up to `seconds`) for the game's editor (8765) to answer, then opens it. False if it never came up.
bool WaitAndOpen(int seconds) {
    for (int i = 0; i < seconds * 2; i++) {
        if (PortAnswers() && IsPartyEditor(editsrv::kPort)) { Sleep(500); OpenUrl(editsrv::kPort); return true; }
        Sleep(500);
    }
    return false;
}

NOTIFYICONDATAW g_nid{};

LRESULT CALLBACK WndProc(HWND w, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case kTrayMsg:
        if (LOWORD(lp) == WM_LBUTTONDBLCLK || LOWORD(lp) == NIN_SELECT || LOWORD(lp) == WM_LBUTTONUP) { OpenBrowser(); return 0; }
        if (LOWORD(lp) == WM_RBUTTONUP || LOWORD(lp) == WM_CONTEXTMENU) {
            HMENU menu = CreatePopupMenu();
            AppendMenuW(menu, MF_STRING, kCmdOpen, L"Open the editor");
            AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_STRING, kCmdQuit, L"Quit (offline editor)");
            SetMenuDefaultItem(menu, kCmdOpen, FALSE);
            POINT p;
            GetCursorPos(&p);
            SetForegroundWindow(w);
            UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, w, nullptr);
            DestroyMenu(menu);
            if (cmd == kCmdOpen) OpenBrowser();
            if (cmd == kCmdQuit) DestroyWindow(w);
        }
        return 0;
    case WM_TIMER: {
        if (GameRunning()) {   // the game's own editor takes over (it retries the port until this one lets go)
            Log("the game started - quitting so its editor gets the port");
            DestroyWindow(w);
            return 0;
        }
        // quit when the last editor tab is closed (TheSplitScreenGuy 2026-12-06: "make it so that the editor quits fine and not
        // run in the tray always"). Tabs say bye when they close; a reload pings again at once, hence the grace.
        // A tab that stops pinging without a bye (frozen / sleeping) counts as closed after 10 min.
        if (g_keep) return 0;   // --keep: stays until the game starts or Quit (QoL review 2026-12-19)
        static int s_noTabs = 0;
        bool seen = false;
        const int open = editsrv::OpenTabs(10 * 60 * 1000, &seen);
        s_noTabs = open ? 0 : s_noTabs + 1;
        if ((seen && s_noTabs >= kQuitAfterLastTab) || (!seen && s_noTabs >= kQuitIfNoTab)) {
            Log(seen ? "the last editor tab closed - quitting" : "no editor tab came up - quitting");
            DestroyWindow(w);
        }
        return 0;
    }
    case WM_DESTROY:
        Shell_NotifyIconW(NIM_DELETE, &g_nid);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring game = exe;
    game = game.substr(0, game.find_last_of(L"\\/"));
    offline::g_game = game;
    offline::g_cache = game + L"\\party_cache\\editor";
    g_logf = _wfsopen((game + L"\\party_editor_offline.log").c_str(), L"w", _SH_DENYNO);   // readable while it runs

    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);
    if (GetFileAttributesW((game + L"\\party_editor\\index.html").c_str()) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxW(nullptr, L"Put party_editor.exe in the game's folder (next to MarvelVsCapcomFightingCollection.exe, "
                             L"with the Party Edition installed).", kTitle, MB_ICONWARNING);
        return 1;
    }
    g_keep = wcsstr(GetCommandLineW(), L"--keep") != nullptr;
    // the game's editor (or another copy of this one) is already up: just open it
    if (const int other = FindEditorPort()) {
        // the game's own editor: just open it (closing it would mean closing the game)
        if (GameRunning()) { Log("the game's editor answers - opening it"); OpenUrl(other); return 0; }
        const int r = MessageBoxW(nullptr,
            L"The editor is already running.\n\n"
            L"Yes: close it and start a new one (open editor tabs reconnect to the new one).\n"
            L"No: just open the one that is running.",
            kTitle, MB_YESNOCANCEL | MB_ICONQUESTION | MB_DEFBUTTON1);
        if (r == IDCANCEL) return 0;
        if (r == IDNO) { Log("an editor already answers - opening it"); OpenUrl(other); return 0; }
        if (!CloseOtherEditors(other)) {
            Log("the running editor would not close - opening it");
            MessageBoxW(nullptr, L"The running editor didn't close - opening it instead.", kTitle, MB_ICONWARNING);
            OpenUrl(other);
            return 0;
        }
        Log("closed the running editor - starting a new one");
    }
    if (GameRunning()) {
        Log("the game runs - waiting for its editor");
        if (!WaitAndOpen(90))
            MessageBoxW(nullptr, L"The game is running, but its editor didn't answer. Is the Party Edition installed?", kTitle, MB_ICONWARNING);
        return 0;
    }
    // first start: the cache comes from the game (the DLL writes it while MvC2 runs)
    if (GetFileAttributesW((offline::g_cache + L"\\complete.txt").c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log("no cache yet - asking to start the game once");
        int r = MessageBoxW(nullptr,
            L"The first time, the editor needs Marvel vs. Capcom 2 to run once, so it can copy the game data it uses.\n\n"
            L"Start the game now? Then pick MARVEL vs. CAPCOM 2 in the collection - the editor opens in your browser.\n"
            L"After that, this works without the game.",
            kTitle, MB_YESNO | MB_ICONINFORMATION);
        if (r != IDYES) return 0;
        ShellExecuteW(nullptr, L"open", kSteamRun, nullptr, nullptr, SW_SHOWNORMAL);
        if (!WaitAndOpen(300))
            MessageBoxW(nullptr, L"The game's editor didn't come up. Start the game, then open this again.", kTitle, MB_ICONWARNING);
        return 0;
    }

    // offline: serve the editor from the cache
    const std::wstring ini = game + L"\\party.ini";
    fxcolors::SetFile(game + L"\\party_fxcolors.json");
    presets::SetPath(game + L"\\party_presets.json");
    presets::SetLog(Log);
    stagelight::SetLog(Log);
    stagelight::SetFile(game + L"\\party_lights.json");
    stagecfg::SetLog(Log);
    stagecfg::Load(ini);
    editsrv::SetOffline(true);
    editsrv::Start(game + L"\\party_editor", game + L"\\party_palettes", Log);
    int port = 0;
    for (int i = 0; i < 50 && (port = editsrv::Port()) == 0; i++) Sleep(100);
    if (port <= 0 || !PortAnswers(port)) {
        MessageBoxW(nullptr, L"The editor couldn't start (ports 8765 to 8775 are in use by other programs).", kTitle, MB_ICONWARNING);
        return 1;
    }
    char upMsg[96];
    sprintf_s(upMsg, "offline editor up on http://127.0.0.1:%d/%s%s", port, port != editsrv::kPort ? " (8765 is taken by another program)" : "",
              g_keep ? " (--keep)" : "");
    Log(upMsg);

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = inst;
    wc.lpszClassName = L"PartyEditorOffline";
    RegisterClassW(&wc);
    // a hidden top-level window (not message-only: the tray menu needs a window that can come to the front)
    HWND w = CreateWindowW(wc.lpszClassName, kTitle, WS_OVERLAPPED, 0, 0, 0, 0, nullptr, nullptr, inst, nullptr);
    g_nid.cbSize = sizeof(g_nid);
    g_nid.hWnd = w;
    g_nid.uID = 1;
    g_nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    g_nid.uCallbackMessage = kTrayMsg;
    g_nid.hIcon = ExtractIconW(inst, (game + L"\\" + kGameExe).c_str(), 0);
    if (!g_nid.hIcon || g_nid.hIcon == reinterpret_cast<HICON>(1)) g_nid.hIcon = LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    wcscpy_s(g_nid.szTip, L"MvC2 Party editor (offline) - click to open, right-click to quit");
    Shell_NotifyIconW(NIM_ADD, &g_nid);
    SetTimer(w, 1, 1000, nullptr);
    if (!wcsstr(GetCommandLineW(), L"--no-browser")) OpenBrowser();   // (--no-browser: tests open it themselves)
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    Log("quit");
    return 0;
}
