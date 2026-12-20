// padprobe: lists attached game controllers and prints button numbers / d-pad / stick as they change.
// Use it to fill in party.ini.   Usage: padprobe.exe [seconds]   (default 30)
#include <windows.h>
#include <cstdio>
#include <cstdlib>
#include <vector>
#include "input.h"

static void LogLine(const char* s) { printf("%s\n", s); }

int main(int argc, char** argv) {
    int seconds = argc > 1 ? atoi(argv[1]) : 30;
    if (!input::ProbeInit(GetModuleHandleW(nullptr), LogLine)) { printf("DirectInput init failed\n"); return 1; }
    int n = input::DeviceCount();
    if (n == 0) { printf("no controllers found\n"); return 0; }
    printf("watching %d controller(s) for %d s - press buttons...\n", n, seconds);
    fflush(stdout);
    std::vector<uint32_t> lastB(n, 0); std::vector<int> lastH(n, -2); std::vector<int> lastDir(n, -1);
    DWORD end = GetTickCount() + seconds * 1000;
    while (GetTickCount() < end) {
        input::PollAllForProbe();
        for (int i = 0; i < n; i++) {
            uint32_t b; int h; long x, y;
            if (!input::RawState(i, &b, &h, &x, &y)) continue;
            int dir = (x < -12000 ? 1 : x > 12000 ? 2 : 0) | (y < -12000 ? 4 : y > 12000 ? 8 : 0);
            if (b != lastB[i]) {
                uint32_t down = b & ~lastB[i];
                for (int k = 0; k < 32; k++)
                    if (down & (1u << k)) printf("#%d %-32s button %d pressed\n", i, input::DeviceName(i).c_str(), k);
                lastB[i] = b;
            }
            if (h != lastH[i]) {
                if (lastH[i] != -2) printf("#%d %-32s d-pad %s\n", i, input::DeviceName(i).c_str(),
                                           h < 0 ? "centered" : (std::to_string(h / 100) + " deg").c_str());
                lastH[i] = h;
            }
            if (dir != lastDir[i]) {
                if (lastDir[i] != -1 && dir)
                    printf("#%d %-32s stick %s%s%s%s\n", i, input::DeviceName(i).c_str(),
                           (dir & 4) ? "up " : "", (dir & 8) ? "down " : "", (dir & 1) ? "left" : "", (dir & 2) ? "right" : "");
                lastDir[i] = dir;
            }
        }
        fflush(stdout);
        Sleep(5);
    }
    printf("done\n");
    return 0;
}
