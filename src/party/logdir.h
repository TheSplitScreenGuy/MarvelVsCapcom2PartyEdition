#pragma once
// Where the mod writes its log and debug dumps (2026-12-19, capcom-audit: no Windows user folder compiled into the DLLs).
// <game>\party_logdir.txt, if there (the dev PC only: build.ps1 -Install writes it; the installers never ship it), holds
// one line = the folder to use (the project's logs folder there); else <game>\logs. Made once, created if missing.
// <game> = the folder of the DLL this code is in.
#define NOMINMAX
#include <windows.h>
#include <string>

namespace partylog {

inline std::wstring ModuleDir() {
    HMODULE m = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&ModuleDir), &m);
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(m, self, MAX_PATH);
    std::wstring d = self;
    size_t s = d.find_last_of(L"\\/");
    return s == std::wstring::npos ? std::wstring(L".") : d.substr(0, s);
}

inline const std::wstring& Dir() {
    static const std::wstring dir = [] {
        const std::wstring game = ModuleDir();
        std::wstring d = game + L"\\logs";
        HANDLE f = CreateFileW((game + L"\\party_logdir.txt").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            char b[1024] = {};
            DWORD n = 0;
            ReadFile(f, b, sizeof(b) - 1, &n, nullptr);
            CloseHandle(f);
            std::string t(b, n);
            if (t.size() >= 3 && (unsigned char)t[0] == 0xEF && (unsigned char)t[1] == 0xBB && (unsigned char)t[2] == 0xBF) t.erase(0, 3);
            size_t e = t.find_first_of("\r\n");
            if (e != std::string::npos) t.resize(e);
            while (!t.empty() && (t.back() == ' ' || t.back() == '\t' || t.back() == '\\' || t.back() == '/')) t.pop_back();
            while (!t.empty() && (t.front() == ' ' || t.front() == '\t')) t.erase(0, 1);
            if (!t.empty()) {
                int w = MultiByteToWideChar(CP_UTF8, 0, t.data(), (int)t.size(), nullptr, 0);
                std::wstring ws(w, L'\0');
                MultiByteToWideChar(CP_UTF8, 0, t.data(), (int)t.size(), &ws[0], w);
                if (GetFileAttributesW(ws.c_str()) != INVALID_FILE_ATTRIBUTES) d = ws;
            }
        }
        CreateDirectoryW(d.c_str(), nullptr);
        return d;
    }();
    return dir;
}

// <logs>\<rel>
inline std::wstring Path(const wchar_t* rel) { return Dir() + L"\\" + rel; }

}  // namespace partylog
