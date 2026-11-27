#pragma once

#include <windows.h>
#include <cstddef>
#include <string>
#include <vector>

namespace quick {

struct RunningApp {
    std::wstring key;
    std::wstring name;
    std::wstring exeName;
    std::vector<DWORD> pids;
    std::vector<HWND> windows;
    size_t memoryMb = 0;
    bool hasWindow = false;
    bool killable = false;
    bool safeToKill = false;
};

struct EndResult {
    int closed = 0;
    int terminated = 0;
    int promptSkipped = 0;
    int denied = 0;
    size_t freedMb = 0;
};

std::vector<RunningApp> ListApps();
EndResult EndApp(const RunningApp& app, bool force = false);
EndResult EndSafeApps(const std::vector<RunningApp>& apps);

}
