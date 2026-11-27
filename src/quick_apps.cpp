#define NOMINMAX
#include "quick_apps.h"

#include <dwmapi.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <algorithm>
#include <cwctype>
#include <map>
#include <set>
#include <unordered_map>

namespace quick {
namespace {

std::wstring ToLower(std::wstring value) {
    for (wchar_t& ch : value) ch = static_cast<wchar_t>(std::towlower(ch));
    return value;
}

bool StartsWith(std::wstring_view text, std::wstring_view prefix) {
    return text.size() >= prefix.size() && text.substr(0, prefix.size()) == prefix;
}

bool Contains(std::wstring_view text, std::wstring_view needle) {
    return text.find(needle) != std::wstring_view::npos;
}

bool IsSystemCoreExe(std::wstring_view exe) {
    static constexpr std::wstring_view core[] = {
        L"explorer.exe", L"applicationframehost.exe", L"shellexperiencehost.exe",
        L"startmenuexperiencehost.exe", L"searchhost.exe", L"searchapp.exe",
        L"searchui.exe", L"textinputhost.exe", L"lockapp.exe", L"sihost.exe",
        L"taskhostw.exe", L"ctfmon.exe", L"dwm.exe", L"csrss.exe", L"conhost.exe",
        L"dllhost.exe", L"runtimebroker.exe", L"backgroundtaskhost.exe",
        L"wmiprvse.exe", L"audiodg.exe", L"fontdrvhost.exe", L"smartscreen.exe",
        L"securityhealthsystray.exe", L"securityhealthservice.exe", L"msmpeng.exe",
        L"nissrv.exe", L"widgets.exe", L"widgetservice.exe", L"werfault.exe",
        L"dashost.exe", L"spoolsv.exe", L"svchost.exe", L"lsass.exe", L"services.exe",
        L"wininit.exe", L"winlogon.exe", L"smss.exe", L"registry", L"memory compression",
        L"aggregatorhost.exe", L"mousocoreworker.exe", L"sppsvc.exe", L"upfc.exe",
        L"useroobebroker.exe", L"crossdeviceresume.exe", L"phoneexperiencehost.exe"
    };
    return std::find(std::begin(core), std::end(core), exe) != std::end(core);
}

bool IsKeptFromBatch(std::wstring_view exe, std::wstring_view path) {
    if (StartsWith(path, L"\\") || Contains(path, L"\\windows\\")) return true;
    if (Contains(path, L"\\windowsapps\\microsoft.windows")) return true;

    static constexpr std::wstring_view keptExact[] = {
        L"cmd.exe", L"powershell.exe", L"pwsh.exe", L"windowsterminal.exe",
        L"openconsole.exe", L"devenv.exe", L"code.exe", L"cursor.exe",
        L"antigravity.exe", L"onedrive.exe", L"dropbox.exe", L"googledrivefs.exe",
        L"msiexec.exe", L"tiworker.exe", L"wuauclt.exe", L"winget.exe",
        L"dism.exe", L"trustedinstaller.exe", L"rtkauduservice64.exe",
        L"nvcontainer.exe", L"nvdisplay.container.exe", L"amdrsserv.exe",
        L"igfxem.exe", L"igfxhk.exe", L"igfxtray.exe", L"syntpenh.exe",
        L"etdctrl.exe", L"taskmgr.exe"
    };
    if (std::find(std::begin(keptExact), std::end(keptExact), exe) != std::end(keptExact))
        return true;

    static constexpr std::wstring_view keptFragments[] = {
        L"installer", L"setup", L"unins", L"updater", L"security", L"defender",
        L"antivirus", L"realtek", L"nahimic", L"dolby", L"nvidia", L"radeon",
        L"logioptions", L"synaptics"
    };
    for (auto fragment : keptFragments) {
        if (Contains(exe, fragment)) return true;
    }
    return false;
}

std::vector<BYTE> CurrentUserSid() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return {};
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buffer(size);
    if (!size || !GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
        CloseHandle(token);
        return {};
    }
    CloseHandle(token);
    auto* user = reinterpret_cast<TOKEN_USER*>(buffer.data());
    const DWORD sidLen = GetLengthSid(user->User.Sid);
    std::vector<BYTE> sid(sidLen);
    if (!CopySid(sidLen, sid.data(), user->User.Sid)) return {};
    return sid;
}

bool SameUserSid(HANDLE process, PSID expected) {
    if (!expected) return false;
    HANDLE token = nullptr;
    if (!OpenProcessToken(process, TOKEN_QUERY, &token)) return false;
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    std::vector<BYTE> buffer(size);
    bool match = false;
    if (size && GetTokenInformation(token, TokenUser, buffer.data(), size, &size)) {
        auto* user = reinterpret_cast<TOKEN_USER*>(buffer.data());
        match = EqualSid(user->User.Sid, expected) != FALSE;
    }
    CloseHandle(token);
    return match;
}

std::wstring FriendlyAppName(const std::wstring& path, const std::wstring& exeName) {
    static std::unordered_map<std::wstring, std::wstring> cache;
    const std::wstring key = ToLower(path);
    if (auto it = cache.find(key); it != cache.end()) return it->second;

    std::wstring result;
    DWORD dummy = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (size) {
        std::vector<BYTE> info(size);
        if (GetFileVersionInfoW(path.c_str(), 0, size, info.data())) {
            struct Lang { WORD lang, cp; };
            Lang* langs = nullptr;
            UINT langSize = 0;
            if (VerQueryValueW(info.data(), L"\\VarFileInfo\\Translation",
                               reinterpret_cast<void**>(&langs), &langSize) && langSize >= sizeof(Lang)) {
                auto query = [&](const wchar_t* field) -> std::wstring {
                    wchar_t subBlock[64]{};
                    swprintf_s(subBlock, L"\\StringFileInfo\\%04x%04x\\%ls", langs[0].lang, langs[0].cp, field);
                    wchar_t* text = nullptr;
                    UINT chars = 0;
                    if (VerQueryValueW(info.data(), subBlock, reinterpret_cast<void**>(&text), &chars) && text && *text)
                        return text;
                    return {};
                };
                result = query(L"FileDescription");
                const std::wstring low = ToLower(result);
                if (result.empty() || Contains(low, L"host process") || result.size() > 48) {
                    const std::wstring product = query(L"ProductName");
                    if (!product.empty() && product.size() <= 48) result = product;
                }
            }
        }
    }

    if (result.empty()) {
        result = exeName;
        if (size_t dot = result.rfind(L'.'); dot != std::wstring::npos) result.resize(dot);
        if (!result.empty()) result[0] = static_cast<wchar_t>(std::towupper(result[0]));
    }
    cache.emplace(key, result);
    return result;
}

std::map<DWORD, std::vector<HWND>> EnumerateAppWindows() {
    struct State {
        std::map<DWORD, std::vector<HWND>> windows;
        DWORD selfPid = GetCurrentProcessId();
    } state;

    EnumWindows([](HWND hwnd, LPARAM data) -> BOOL {
        if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER)) return TRUE;
        const LONG_PTR ex = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        if (ex & WS_EX_TOOLWINDOW) return TRUE;
        BOOL cloaked = FALSE;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
        if (GetWindowTextLengthW(hwnd) <= 0) return TRUE;

        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        auto& state = *reinterpret_cast<State*>(data);
        if (!pid || pid == state.selfPid) return TRUE;

        wchar_t cls[64]{};
        GetClassNameW(hwnd, cls, static_cast<int>(std::size(cls)));
        if (wcscmp(cls, L"ApplicationFrameWindow") == 0) {
            struct FrameChild { DWORD framePid; DWORD appPid = 0; } child{ pid };
            EnumChildWindows(hwnd, [](HWND c, LPARAM p) -> BOOL {
                auto& fc = *reinterpret_cast<FrameChild*>(p);
                DWORD cpid = 0;
                GetWindowThreadProcessId(c, &cpid);
                if (cpid && cpid != fc.framePid) {
                    fc.appPid = cpid;
                    return FALSE;
                }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&child));
            if (child.appPid) pid = child.appPid;
        }
        state.windows[pid].push_back(hwnd);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&state));

    return state.windows;
}

bool ProcessAlive(DWORD pid) {
    HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
    if (!h) return false;
    const bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
    CloseHandle(h);
    return alive;
}

bool HasModalSavePrompt(const std::vector<HWND>& windows) {
    for (HWND hwnd : windows) {
        if (!IsWindow(hwnd)) continue;
        if (!IsWindowEnabled(hwnd)) return true;
        HWND popup = GetLastActivePopup(hwnd);
        if (popup && popup != hwnd && IsWindowVisible(popup)) return true;
    }
    return false;
}

bool TerminatePid(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, pid);
    if (!h) return false;
    const BOOL ok = TerminateProcess(h, 1);
    CloseHandle(h);
    return ok != FALSE;
}

}  // namespace

std::vector<RunningApp> ListApps() {
    const DWORD selfPid = GetCurrentProcessId();
    DWORD selfSession = 0;
    ProcessIdToSessionId(selfPid, &selfSession);
    std::vector<BYTE> sidBuf = CurrentUserSid();
    PSID selfSid = sidBuf.empty() ? nullptr : reinterpret_cast<PSID>(sidBuf.data());

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return {};

    std::unordered_map<DWORD, DWORD> parentOf;
    struct ProcEntry { DWORD pid; std::wstring exe; };
    std::vector<ProcEntry> procs;
    PROCESSENTRY32W entry{ sizeof(entry) };
    if (Process32FirstW(snap, &entry)) {
        do {
            parentOf[entry.th32ProcessID] = entry.th32ParentProcessID;
            procs.push_back({ entry.th32ProcessID, entry.szExeFile });
        } while (Process32NextW(snap, &entry));
    }
    CloseHandle(snap);

    std::set<DWORD> ancestors;
    for (DWORD cur = selfPid, depth = 0; depth < 16; ++depth) {
        auto it = parentOf.find(cur);
        if (it == parentOf.end() || !it->second || it->second == cur || ancestors.contains(it->second)) break;
        ancestors.insert(it->second);
        cur = it->second;
    }

    auto windowMap = EnumerateAppWindows();
    std::wstring windowsDir(MAX_PATH, L'\0');
    const UINT winLen = GetWindowsDirectoryW(windowsDir.data(), MAX_PATH);
    windowsDir.resize(winLen);
    const std::wstring winDirLower = ToLower(windowsDir);

    struct Group {
        RunningApp app;
        size_t bytes = 0;
        bool allKillable = true;
        bool hasAncestor = false;
    };
    std::map<std::wstring, Group> grouped;

    for (const auto& proc : procs) {
        if (proc.pid == 0 || proc.pid == 4 || proc.pid == selfPid) continue;
        DWORD sid = 0;
        if (!ProcessIdToSessionId(proc.pid, &sid) || sid != selfSession) continue;

        const std::wstring exeLower = ToLower(proc.exe);
        if (IsSystemCoreExe(exeLower)) continue;

        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, proc.pid);
        if (!h) continue;
        if (!SameUserSid(h, selfSid)) {
            CloseHandle(h);
            continue;
        }

        wchar_t pathBuf[1024]{};
        DWORD pathLen = static_cast<DWORD>(std::size(pathBuf));
        const bool hasPath = QueryFullProcessImageNameW(h, 0, pathBuf, &pathLen) != FALSE;

        PROCESS_MEMORY_COUNTERS pmc{};
        pmc.cb = sizeof(pmc);
        const size_t memBytes = K32GetProcessMemoryInfo(h, &pmc, sizeof(pmc)) ? pmc.WorkingSetSize : 0;
        CloseHandle(h);

        if (!hasPath) continue;
        const std::wstring path(pathBuf, pathLen);
        const std::wstring pathLower = ToLower(path);
        const auto winIt = windowMap.find(proc.pid);
        const bool hasWin = winIt != windowMap.end() && !winIt->second.empty();

        const bool inWindowsDir = !winDirLower.empty() && StartsWith(pathLower, winDirLower + L"\\");
        if (inWindowsDir && !hasWin) continue;
        if (Contains(pathLower, L"\\systemapps\\") && !hasWin) continue;

        HANDLE term = OpenProcess(PROCESS_TERMINATE, FALSE, proc.pid);
        const bool canTerm = term != nullptr;
        if (term) CloseHandle(term);

        auto& g = grouped[pathLower];
        if (g.app.key.empty()) {
            g.app.key = pathLower;
            g.app.exeName = proc.exe;
            g.app.name = FriendlyAppName(path, proc.exe);
        }
        g.app.pids.push_back(proc.pid);
        if (hasWin) {
            g.app.hasWindow = true;
            g.app.windows.insert(g.app.windows.end(), winIt->second.begin(), winIt->second.end());
        }
        g.bytes += memBytes;
        g.allKillable &= canTerm;
        g.hasAncestor |= ancestors.contains(proc.pid);
    }

    std::vector<RunningApp> out;
    out.reserve(grouped.size());
    for (auto& [key, g] : grouped) {
        g.app.memoryMb = g.bytes / (1024 * 1024);
        g.app.killable = g.allKillable;
        g.app.safeToKill = g.app.killable && !g.hasAncestor &&
            !IsKeptFromBatch(ToLower(g.app.exeName), g.app.key);
        out.push_back(std::move(g.app));
    }

    std::stable_sort(out.begin(), out.end(), [](const RunningApp& a, const RunningApp& b) {
        if (a.hasWindow != b.hasWindow) return a.hasWindow;
        if (a.safeToKill != b.safeToKill) return a.safeToKill;
        if (a.memoryMb != b.memoryMb) return a.memoryMb > b.memoryMb;
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return out;
}

EndResult EndApp(const RunningApp& app, bool force) {
    EndResult res;
    if (!app.killable) {
        res.denied = 1;
        return res;
    }
    if (app.hasWindow && !force) {
        for (HWND hwnd : app.windows) {
            if (IsWindow(hwnd)) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }
        for (int attempt = 0; attempt < 12; ++attempt) {
            const bool anyAlive = std::any_of(app.pids.begin(), app.pids.end(), ProcessAlive);
            if (!anyAlive) {
                res.closed = 1;
                res.freedMb = app.memoryMb;
                return res;
            }
            Sleep(50);
        }
        if (HasModalSavePrompt(app.windows)) {
            res.promptSkipped = 1;
            return res;
        }
    }

    bool anyTerminated = false;
    bool anyDenied = false;
    for (DWORD pid : app.pids) {
        if (!ProcessAlive(pid)) continue;
        if (TerminatePid(pid)) anyTerminated = true;
        else anyDenied = true;
    }
    if (anyTerminated) {
        res.terminated = 1;
        res.freedMb = app.memoryMb;
    } else if (anyDenied) {
        res.denied = 1;
    } else {
        res.closed = 1;
        res.freedMb = app.memoryMb;
    }
    return res;
}

EndResult EndSafeApps(const std::vector<RunningApp>& apps) {
    EndResult total;
    std::vector<RunningApp> targets;
    for (const auto& app : apps) {
        if (app.safeToKill && app.killable) targets.push_back(app);
    }
    if (targets.empty()) return total;

    for (const auto& app : targets) {
        if (!app.hasWindow) continue;
        for (HWND hwnd : app.windows) {
            if (IsWindow(hwnd)) PostMessageW(hwnd, WM_CLOSE, 0, 0);
        }
    }

    const bool anyWindowed = std::any_of(targets.begin(), targets.end(),
                                         [](const RunningApp& a) { return a.hasWindow; });
    if (anyWindowed) {
        for (int attempt = 0; attempt < 12; ++attempt) {
            const bool anyStillAlive = std::any_of(targets.begin(), targets.end(), [](const RunningApp& a) {
                return a.hasWindow && std::any_of(a.pids.begin(), a.pids.end(), ProcessAlive);
            });
            if (!anyStillAlive) break;
            Sleep(50);
        }
    }

    for (const auto& app : targets) {
        const bool alive = std::any_of(app.pids.begin(), app.pids.end(), ProcessAlive);
        if (!alive) {
            ++total.closed;
            total.freedMb += app.memoryMb;
            continue;
        }
        if (app.hasWindow && HasModalSavePrompt(app.windows)) {
            ++total.promptSkipped;
            continue;
        }
        bool terminated = false;
        bool denied = false;
        for (DWORD pid : app.pids) {
            if (!ProcessAlive(pid)) continue;
            if (TerminatePid(pid)) terminated = true;
            else denied = true;
        }
        if (terminated) {
            ++total.terminated;
            total.freedMb += app.memoryMb;
        } else if (denied) {
            ++total.denied;
        }
    }
    return total;
}

}
