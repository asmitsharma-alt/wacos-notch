#define NOMINMAX
#include <windows.h>
#include <windowsx.h>
#include <commdlg.h>
#include <compressapi.h>
#include <d2d1.h>
#include <d2d1_1.h>
#include <dwmapi.h>
#include <dwrite.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <tlhelp32.h>

#include "../comum/vidro.h"
#include "setup_resources.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr wchar_t kAppName[] = L"WacOS Notch";
constexpr wchar_t kAppVersion[] = L"1.2.4";
constexpr wchar_t kPublisher[] = L"WacOS Notch contributors";
constexpr wchar_t kClassName[] = L"WacOSNotchSetupWindow";
constexpr wchar_t kExeName[] = L"WacOSNotch.exe";
constexpr wchar_t kSetupCopyName[] = L"WacOSNotch-Setup.exe";
constexpr wchar_t kRunValue[] = L"WacOSNotch";
constexpr wchar_t kUninstallSubkey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\WacOSNotch";
constexpr wchar_t kRunSubkey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr UINT kProgressMsg = WM_APP + 10;
constexpr UINT_PTR kAnimTimer = 1;

constexpr float kCardWidth = 460.f;
constexpr float kBaseHeight = 316.f;
constexpr float kCustomHeight = 452.f;
constexpr float kConfirmHeight = 326.f;
constexpr float kLicenseHeight = 452.f;

enum class Page { Ready, Installed, ConfirmUninstall, Progress, Done, License };
enum class ActionKind { None, Install, Uninstall };

enum HitId {
    HitNone = 0,
    HitMin,
    HitClose,
    HitPrimary,
    HitSecondary,
    HitUninstall,
    HitBrowse,
    HitOptStartup,
    HitOptShortcut,
    HitOptLaunch,
    HitOptDeleteData,
    HitLicenseLink,
    HitLicenseBack,
    HitDoneLaunch,
    HitDoneClose
};

struct ButtonDef {
    HitId id = HitNone;
    D2D1_RECT_F rect{};
    bool interactive = true;
};

struct InstallOptions {
    fs::path installDir;
    fs::path settingsDir;
    fs::path startMenuLnk;
    std::wstring uninstallRegKey;
    std::wstring runRegKey;
    std::wstring testRoot;
    bool startWithWindows = true;
    bool createShortcut = true;
    bool launchAfter = true;
    bool deleteUserData = false;
    bool silent = false;
    bool cliUninstall = false;
    bool selfDeleteSetup = false;
};

struct UiState {
    HWND hwnd = nullptr;
    UINT dpi = 96;
    Page page = Page::Ready;
    Page returnPage = Page::Ready;
    ActionKind activeAction = ActionKind::None;
    bool customizeOpen = false;
    bool highContrast = false;

    float heightDip = kBaseHeight;
    float targetHeightDip = kBaseHeight;
    float progress = 0.f;
    float visualProgress = 0.f;
    double animClock = 0.0;
    ULONGLONG lastTick = 0;

    HitId hoverId = HitNone;
    HitId pressId = HitNone;
    HitId focusId = HitNone;

    bool finishedSuccess = true;
    bool wasUpdate = false;
    bool existingInstalled = false;
    fs::path existingDir;
    std::wstring statusText = L"Dynamic Island, Quick Controls & Instant Search";
    std::wstring detailText;
    std::wstring errorText;
    std::wstring licenseText;
    int licenseScroll = 0;

    std::vector<ButtonDef> hits;

    // Software D2D surface
    HDC memDc = nullptr;
    HBITMAP dib = nullptr;
    int dibW = 0, dibH = 0;
    ID2D1Factory* d2d = nullptr;
    IDWriteFactory* dw = nullptr;
    ID2D1DCRenderTarget* rt = nullptr;
    ID2D1SolidColorBrush* br = nullptr;
    IDWriteTextFormat* tfTitle = nullptr;
    IDWriteTextFormat* tfSub = nullptr;
    IDWriteTextFormat* tfBtn = nullptr;
    IDWriteTextFormat* tfSmall = nullptr;
    IDWriteTextFormat* tfMono = nullptr;
    IDWriteTextFormat* tfIcon = nullptr;
    std::wstring fontFamily = L"Segoe UI";
    std::wstring iconFamily = L"Segoe Fluent Icons";
};

InstallOptions g_opts;
UiState g_ui;
std::atomic_bool g_workerBusy{ false };

int Px(float dip) { return static_cast<int>(std::lround(dip * g_ui.dpi / 96.f)); }
float Dip(int px) { return px * 96.f / g_ui.dpi; }

std::wstring EnvVar(const wchar_t* name) {
    wchar_t buf[32768]{};
    DWORD n = GetEnvironmentVariableW(name, buf, static_cast<DWORD>(std::size(buf)));
    return (n > 0 && n < std::size(buf)) ? std::wstring(buf, n) : std::wstring();
}

std::wstring KnownPath(const KNOWNFOLDERID& id) {
    PWSTR raw = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &raw)) && raw) {
        std::wstring p(raw);
        CoTaskMemFree(raw);
        return p;
    }
    return {};
}

std::wstring ReadRegString(HKEY root, const std::wstring& subkey, const wchar_t* valueName) {
    DWORD size = 0;
    if (RegGetValueW(root, subkey.c_str(), valueName, RRF_RT_REG_SZ, nullptr, nullptr, &size) != ERROR_SUCCESS || size < sizeof(wchar_t))
        return {};
    std::wstring buf(size / sizeof(wchar_t), L'\0');
    if (RegGetValueW(root, subkey.c_str(), valueName, RRF_RT_REG_SZ, nullptr, buf.data(), &size) != ERROR_SUCCESS)
        return {};
    while (!buf.empty() && buf.back() == L'\0') buf.pop_back();
    return buf;
}

bool WriteRegString(HKEY root, const std::wstring& subkey, const wchar_t* valueName, const std::wstring& value) {
    const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
    return RegSetKeyValueW(root, subkey.c_str(), valueName, REG_SZ, value.c_str(), bytes) == ERROR_SUCCESS;
}

void WriteRegDword(HKEY root, const std::wstring& subkey, const wchar_t* valueName, DWORD value) {
    RegSetKeyValueW(root, subkey.c_str(), valueName, REG_DWORD, &value, sizeof(value));
}

std::wstring LoadLicenseResource() {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_LICENSE), RT_RCDATA);
    if (!res) return L"MIT License - Copyright (c) WacOS Notch contributors";
    HGLOBAL mem = LoadResource(nullptr, res);
    DWORD sz = SizeofResource(nullptr, res);
    const char* data = mem ? static_cast<const char*>(LockResource(mem)) : nullptr;
    if (!data || sz == 0) return L"MIT License";
    int wn = MultiByteToWideChar(CP_UTF8, 0, data, static_cast<int>(sz), nullptr, 0);
    if (wn <= 0) return L"MIT License";
    std::wstring out(static_cast<size_t>(wn), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, data, static_cast<int>(sz), out.data(), wn);
    return out;
}

void DetectExistingInstall() {
    g_ui.existingInstalled = false;
    g_ui.existingDir.clear();

    std::wstring regLoc = ReadRegString(HKEY_CURRENT_USER, g_opts.uninstallRegKey, L"InstallLocation");
    if (!regLoc.empty()) {
        fs::path cand = fs::path(regLoc) / kExeName;
        std::error_code ec;
        if (fs::exists(cand, ec)) {
            g_ui.existingInstalled = true;
            g_ui.existingDir = fs::path(regLoc);
            g_opts.installDir = g_ui.existingDir;
            return;
        }
    }

    std::error_code ec;
    if (fs::exists(g_opts.installDir / kExeName, ec)) {
        g_ui.existingInstalled = true;
        g_ui.existingDir = g_opts.installDir;
    }
}

void InitPathsAndArgs(const wchar_t* cmdLine) {
    g_opts.testRoot = EnvVar(L"WACOS_SETUP_TEST_ROOT");
    int argc = 0;
    LPWSTR* argv = cmdLine && *cmdLine ? CommandLineToArgvW(cmdLine, &argc) : nullptr;
    std::wstring cliDir;
    for (int i = 0; i < argc; ++i) {
        std::wstring a = argv[i];
        if (_wcsicmp(a.c_str(), L"/VERYSILENT") == 0 || _wcsicmp(a.c_str(), L"/SILENT") == 0 ||
            _wcsicmp(a.c_str(), L"--silent") == 0) {
            g_opts.silent = true;
        } else if (_wcsicmp(a.c_str(), L"--uninstall") == 0 || _wcsicmp(a.c_str(), L"/uninstall") == 0) {
            g_opts.cliUninstall = true;
        } else if (a.starts_with(L"--dir=") || a.starts_with(L"/dir=")) {
            cliDir = a.substr(a.find(L'=') + 1);
        } else if (a.starts_with(L"--test-root=")) {
            g_opts.testRoot = a.substr(12);
        } else if (_wcsicmp(a.c_str(), L"--delete-data") == 0) {
            g_opts.deleteUserData = true;
        }
    }
    if (argv) LocalFree(argv);

    if (!g_opts.testRoot.empty()) {
        fs::path root(g_opts.testRoot);
        g_opts.installDir = cliDir.empty() ? (root / L"Programs" / L"WacOS Notch") : fs::path(cliDir);
        g_opts.settingsDir = root / L"Settings" / L"StandaloneWacOSNotch";
        g_opts.startMenuLnk = root / L"StartMenu" / L"WacOS Notch.lnk";
        g_opts.uninstallRegKey = L"Software\\WacOSNotchSetupTest\\Uninstall";
        g_opts.runRegKey = L"Software\\WacOSNotchSetupTest\\Run";
    } else {
        fs::path localApp(KnownPath(FOLDERID_LocalAppData));
        fs::path programsMenu(KnownPath(FOLDERID_Programs));
        g_opts.installDir = cliDir.empty() ? (localApp / L"Programs" / L"WacOS Notch") : fs::path(cliDir);
        g_opts.settingsDir = localApp / L"StandaloneWacOSNotch";
        g_opts.startMenuLnk = programsMenu / L"WacOS Notch.lnk";
        g_opts.uninstallRegKey = kUninstallSubkey;
        g_opts.runRegKey = kRunSubkey;
    }

    DetectExistingInstall();
    if (!cliDir.empty()) g_opts.installDir = fs::path(cliDir);
}

void PostStep(float p, const wchar_t* status) {
    if (g_opts.silent || !g_ui.hwnd) return;
    wchar_t* copy = status ? _wcsdup(status) : nullptr;
    PostMessageW(g_ui.hwnd, kProgressMsg, static_cast<WPARAM>(std::lround(std::clamp(p, 0.f, 1.f) * 1000.f)),
                 reinterpret_cast<LPARAM>(copy));
}

bool StopRunningInstanceInDir(const fs::path& dir) {
    if (!g_opts.testRoot.empty()) return true;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W pe{ sizeof(pe) };
    std::vector<DWORD> pids;
    if (Process32FirstW(snap, &pe)) {
        do {
            if (_wcsicmp(pe.szExeFile, kExeName) == 0 && pe.th32ProcessID != GetCurrentProcessId())
                pids.push_back(pe.th32ProcessID);
        } while (Process32NextW(snap, &pe));
    }
    CloseHandle(snap);

    for (DWORD pid : pids) {
        if (HWND host = FindWindowW(L"StandaloneWacOSNotchHost", nullptr)) {
            DWORD wpid = 0;
            GetWindowThreadProcessId(host, &wpid);
            if (wpid == pid) PostMessageW(host, WM_CLOSE, 0, 0);
        }
    }
    if (!pids.empty()) Sleep(250);

    for (DWORD pid : pids) {
        HANDLE h = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!h) continue;
        wchar_t path[1024]{};
        DWORD len = static_cast<DWORD>(std::size(path));
        bool match = dir.empty();
        if (!match && QueryFullProcessImageNameW(h, 0, path, &len)) {
            std::wstring pStr(path, len);
            std::wstring dStr = dir.wstring();
            match = _wcsnicmp(pStr.c_str(), dStr.c_str(), dStr.size()) == 0 ||
                pStr.find(L"WacOS Notch") != std::wstring::npos;
        }
        if (match && WaitForSingleObject(h, 400) != WAIT_OBJECT_0) {
            TerminateProcess(h, 0);
            WaitForSingleObject(h, 1500);
        }
        CloseHandle(h);
    }
    Sleep(120);
    return true;
}

bool ExtractEmbeddedPayload(const fs::path& targetDir, std::wstring& errOut) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(IDR_PAYLOAD), RT_RCDATA);
    if (!res) { errOut = L"Installer payload resource missing."; return false; }
    HGLOBAL mem = LoadResource(nullptr, res);
    const DWORD totalSize = SizeofResource(nullptr, res);
    const uint8_t* ptr = mem ? static_cast<const uint8_t*>(LockResource(mem)) : nullptr;
    if (!ptr || totalSize < 8) { errOut = L"Installer payload is corrupted."; return false; }

    const uint8_t* end = ptr + totalSize;
    auto readVal = [&](auto& out) -> bool {
        if (ptr + sizeof(out) > end) return false;
        std::memcpy(&out, ptr, sizeof(out));
        ptr += sizeof(out);
        return true;
    };

    uint32_t magic = 0, count = 0;
    if (!readVal(magic) || magic != 0x50544E57u || !readVal(count) || count == 0 || count > 32) {
        errOut = L"Unsupported payload archive format.";
        return false;
    }

    DECOMPRESSOR_HANDLE decomp = nullptr;
    if (!CreateDecompressor(COMPRESS_ALGORITHM_LZMS, nullptr, &decomp)) {
        errOut = L"Could not initialize LZMS decompressor.";
        return false;
    }

    std::error_code ec;
    fs::create_directories(targetDir, ec);
    if (ec) {
        CloseDecompressor(decomp);
        errOut = L"Cannot create installation folder.";
        return false;
    }

    bool ok = true;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t nameLen = 0;
        uint64_t rawSize = 0, compSize = 0;
        if (!readVal(nameLen) || !readVal(rawSize) || !readVal(compSize) ||
            nameLen == 0 || nameLen > 512 || ptr + nameLen + compSize > end) {
            errOut = L"Payload entry header is invalid.";
            ok = false;
            break;
        }
        std::string nameUtf8(reinterpret_cast<const char*>(ptr), nameLen);
        ptr += nameLen;
        const uint8_t* compData = ptr;
        ptr += compSize;

        int wLen = MultiByteToWideChar(CP_UTF8, 0, nameUtf8.data(), static_cast<int>(nameUtf8.size()), nullptr, 0);
        std::wstring fileName(static_cast<size_t>(wLen), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, nameUtf8.data(), static_cast<int>(nameUtf8.size()), fileName.data(), wLen);
        if (fileName.find(L"..") != std::wstring::npos || fileName.find(L':') != std::wstring::npos) {
            errOut = L"Unsafe payload filename.";
            ok = false;
            break;
        }

        std::vector<uint8_t> raw(static_cast<size_t>(rawSize));
        SIZE_T outBytes = 0;
        ResetDecompressor(decomp);
        if (!Decompress(decomp, compData, static_cast<SIZE_T>(compSize), raw.data(), raw.size(), &outBytes) ||
            outBytes != rawSize) {
            errOut = L"Failed to decompress " + fileName + L".";
            ok = false;
            break;
        }

        const fs::path dest = targetDir / fileName;
        std::ofstream out(dest, std::ios::binary | std::ios::trunc);
        if (!out || (!raw.empty() && !out.write(reinterpret_cast<const char*>(raw.data()), static_cast<std::streamsize>(raw.size())))) {
            errOut = L"Could not write " + fileName + L" (is the app still running?).";
            ok = false;
            break;
        }
        out.close();
    }

    CloseDecompressor(decomp);
    return ok;
}

bool CreateShortcutLnk(const fs::path& lnkPath, const fs::path& targetExe, const std::wstring& desc) {
    std::error_code ec;
    fs::create_directories(lnkPath.parent_path(), ec);
    IShellLinkW* sl = nullptr;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sl))) || !sl)
        return false;
    sl->SetPath(targetExe.c_str());
    sl->SetWorkingDirectory(targetExe.parent_path().c_str());
    sl->SetDescription(desc.c_str());
    sl->SetIconLocation(targetExe.c_str(), 0);
    IPersistFile* pf = nullptr;
    bool saved = false;
    if (SUCCEEDED(sl->QueryInterface(IID_PPV_ARGS(&pf))) && pf) {
        saved = SUCCEEDED(pf->Save(lnkPath.c_str(), TRUE));
        pf->Release();
    }
    sl->Release();
    return saved;
}

bool PerformInstallSync(std::wstring& errOut) {
    PostStep(0.12f, L"Closing running WacOS Notch…");
    StopRunningInstanceInDir(g_opts.installDir);

    PostStep(0.45f, L"Extracting WacOS Notch files…");
    if (!ExtractEmbeddedPayload(g_opts.installDir, errOut)) return false;

    PostStep(0.75f, L"Configuring shortcuts and uninstaller…");
    wchar_t selfPath[MAX_PATH]{};
    DWORD selfLen = GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
    fs::path setupCopy = g_opts.installDir / kSetupCopyName;
    if (selfLen > 0) {
        std::error_code ec;
        if (fs::path(selfPath) != setupCopy) {
            fs::copy_file(selfPath, setupCopy, fs::copy_options::overwrite_existing, ec);
        }
    }

    const fs::path exePath = g_opts.installDir / kExeName;
    if (g_opts.createShortcut) {
        CreateShortcutLnk(g_opts.startMenuLnk, exePath, L"WacOS Notch");
    } else {
        std::error_code ec;
        fs::remove(g_opts.startMenuLnk, ec);
    }

    if (g_opts.startWithWindows) {
        WriteRegString(HKEY_CURRENT_USER, g_opts.runRegKey, kRunValue, L"\"" + exePath.wstring() + L"\"");
    } else {
        RegDeleteKeyValueW(HKEY_CURRENT_USER, g_opts.runRegKey.c_str(), kRunValue);
    }

    std::error_code ec;
    const uintmax_t sizeKb = fs::exists(exePath, ec) ? std::max<uintmax_t>(1024, fs::file_size(exePath, ec) / 1024) : 1200;
    WriteRegString(HKEY_CURRENT_USER, g_opts.uninstallRegKey, L"DisplayName", kAppName);
    WriteRegString(HKEY_CURRENT_USER, g_opts.uninstallRegKey, L"DisplayVersion", kAppVersion);
    WriteRegString(HKEY_CURRENT_USER, g_opts.uninstallRegKey, L"Publisher", kPublisher);
    WriteRegString(HKEY_CURRENT_USER, g_opts.uninstallRegKey, L"InstallLocation", g_opts.installDir.wstring());
    WriteRegString(HKEY_CURRENT_USER, g_opts.uninstallRegKey, L"DisplayIcon", exePath.wstring() + L",0");
    WriteRegString(HKEY_CURRENT_USER, g_opts.uninstallRegKey, L"UninstallString",
                   L"\"" + setupCopy.wstring() + L"\" --uninstall");
    WriteRegString(HKEY_CURRENT_USER, g_opts.uninstallRegKey, L"QuietUninstallString",
                   L"\"" + setupCopy.wstring() + L"\" --uninstall /VERYSILENT");
    WriteRegDword(HKEY_CURRENT_USER, g_opts.uninstallRegKey, L"NoModify", 1);
    WriteRegDword(HKEY_CURRENT_USER, g_opts.uninstallRegKey, L"NoRepair", 1);
    WriteRegDword(HKEY_CURRENT_USER, g_opts.uninstallRegKey, L"EstimatedSize", static_cast<DWORD>(sizeKb));

    PostStep(1.0f, L"Installation complete.");
    return true;
}

bool PerformUninstallSync(std::wstring& errOut) {
    PostStep(0.18f, L"Stopping WacOS Notch…");
    StopRunningInstanceInDir(g_opts.installDir);

    PostStep(0.50f, L"Removing shortcuts and registry entries…");
    std::error_code ec;
    fs::remove(g_opts.startMenuLnk, ec);
    RegDeleteKeyValueW(HKEY_CURRENT_USER, g_opts.runRegKey.c_str(), kRunValue);
    RegDeleteTreeW(HKEY_CURRENT_USER, g_opts.uninstallRegKey.c_str());

    PostStep(0.80f, L"Removing installed files…");
    fs::remove(g_opts.installDir / kExeName, ec);
    fs::remove(g_opts.installDir / L"LICENSE", ec);
    if (g_opts.deleteUserData && !g_opts.settingsDir.empty()) {
        fs::remove_all(g_opts.settingsDir, ec);
    }

    wchar_t selfPath[MAX_PATH]{};
    DWORD selfLen = GetModuleFileNameW(nullptr, selfPath, MAX_PATH);
    fs::path setupCopy = g_opts.installDir / kSetupCopyName;
    if (selfLen > 0 && _wcsicmp(fs::path(selfPath).wstring().c_str(), setupCopy.wstring().c_str()) == 0) {
        g_opts.selfDeleteSetup = true;
    } else {
        fs::remove(setupCopy, ec);
        fs::remove(g_opts.installDir, ec);
    }

    (void)errOut;
    PostStep(1.0f, L"WacOS Notch removed.");
    return true;
}

void ScheduleSelfCleanupIfNeeded() {
    if (!g_opts.selfDeleteSetup) return;
    fs::path setupCopy = g_opts.installDir / kSetupCopyName;
    std::wstring cmd = L"/c ping -n 2 127.0.0.1 >nul & del /f /q \"" + setupCopy.wstring() +
        L"\" & rmdir \"" + g_opts.installDir.wstring() + L"\"";
    ShellExecuteW(nullptr, L"open", L"cmd.exe", cmd.c_str(), nullptr, SW_HIDE);
}

void LaunchInstalledApp() {
    fs::path exePath = g_opts.installDir / kExeName;
    ShellExecuteW(nullptr, L"open", exePath.c_str(), nullptr, g_opts.installDir.c_str(), SW_SHOWNORMAL);
}

bool HasFontFamily(IDWriteFactory* dw, const wchar_t* name) {
    if (!dw) return false;
    IDWriteFontCollection* fc = nullptr;
    if (FAILED(dw->GetSystemFontCollection(&fc)) || !fc) return false;
    UINT32 idx = 0;
    BOOL ok = FALSE;
    fc->FindFamilyName(name, &idx, &ok);
    fc->Release();
    return ok != FALSE;
}

void EnsureFonts() {
    if (!g_ui.dw) DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(&g_ui.dw));
    if (!g_ui.dw) return;
    for (auto f : { L"SF Pro Text", L"Inter", L"Segoe UI Variable Text", L"Segoe UI" }) {
        if (HasFontFamily(g_ui.dw, f)) { g_ui.fontFamily = f; break; }
    }
    if (!HasFontFamily(g_ui.dw, L"Segoe Fluent Icons")) g_ui.iconFamily = L"Segoe MDL2 Assets";

    auto mk = [&](IDWriteTextFormat*& dst, const wchar_t* fam, float size, DWRITE_FONT_WEIGHT wt,
                  DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                  bool wrap = false, bool ellipsis = false) {
        if (dst) return;
        g_ui.dw->CreateTextFormat(fam, nullptr, wt, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &dst);
        if (dst) {
            dst->SetTextAlignment(align);
            dst->SetParagraphAlignment(valign);
            dst->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
            if (ellipsis) {
                IDWriteInlineObject* sign = nullptr;
                if (SUCCEEDED(g_ui.dw->CreateEllipsisTrimmingSign(dst, &sign)) && sign) {
                    DWRITE_TRIMMING trim{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
                    dst->SetTrimming(&trim, sign);
                    sign->Release();
                }
            }
        }
    };
    mk(g_ui.tfTitle, g_ui.fontFamily.c_str(), 19.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD);
    mk(g_ui.tfSub, g_ui.fontFamily.c_str(), 12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    mk(g_ui.tfBtn, g_ui.fontFamily.c_str(), 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
    mk(g_ui.tfSmall, g_ui.fontFamily.c_str(), 11.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, false, true);
    mk(g_ui.tfMono, L"Consolas", 8.8f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_NEAR, true);
    mk(g_ui.tfIcon, g_ui.iconFamily.c_str(), 13.f, DWRITE_FONT_WEIGHT_NORMAL);
}

void ReleaseSurface() {
    if (g_ui.br) { g_ui.br->Release(); g_ui.br = nullptr; }
    if (g_ui.rt) { g_ui.rt->Release(); g_ui.rt = nullptr; }
    if (g_ui.dib) { DeleteObject(g_ui.dib); g_ui.dib = nullptr; }
    if (g_ui.memDc) { DeleteDC(g_ui.memDc); g_ui.memDc = nullptr; }
    g_ui.dibW = g_ui.dibH = 0;
}

float DesiredHeightForState() {
    switch (g_ui.page) {
    case Page::Ready:
    case Page::Installed:
        return g_ui.customizeOpen ? kCustomHeight : kBaseHeight;
    case Page::ConfirmUninstall:
        return kConfirmHeight;
    case Page::License:
        return kLicenseHeight;
    default:
        return kBaseHeight;
    }
}

void SyncWindowSize(bool immediate = false) {
    g_ui.targetHeightDip = DesiredHeightForState();
    if (immediate) g_ui.heightDip = g_ui.targetHeightDip;
    if (!g_ui.hwnd) return;
    RECT wr{};
    GetWindowRect(g_ui.hwnd, &wr);
    const int newW = Px(kCardWidth);
    const int newH = Px(g_ui.heightDip);
    if (wr.right - wr.left != newW || wr.bottom - wr.top != newH) {
        SetWindowPos(g_ui.hwnd, nullptr, wr.left, wr.top, newW, newH,
                     SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    }
}

void AddHit(HitId id, D2D1_RECT_F r) {
    g_ui.hits.push_back({ id, r, true });
}

HitId HitTestDip(D2D1_POINT_2F pt) {
    for (auto it = g_ui.hits.rbegin(); it != g_ui.hits.rend(); ++it) {
        if (pt.x >= it->rect.left && pt.x < it->rect.right && pt.y >= it->rect.top && pt.y < it->rect.bottom)
            return it->id;
    }
    return HitNone;
}

void DrawGlassButton(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, HitId id, D2D1_RECT_F r,
                     const wchar_t* label, wchar_t glyph, int styleKind /*0=glass, 1=white primary, 2=danger*/) {
    AddHit(id, r);
    const bool hover = g_ui.hoverId == id;
    const bool press = g_ui.pressId == id;
    const bool focused = g_ui.focusId == id;
    const float h = r.bottom - r.top;
    const float rad = h / 2.f;
    const auto rr = D2D1::RoundedRect(r, rad, rad);

    if (styleKind == 1) {
        const float v = press ? 0.86f : hover ? 1.0f : 0.94f;
        br->SetColor(D2D1::ColorF(v, v, v, 1.f));
        rt->FillRoundedRectangle(rr, br);
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.35f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect({ r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f }, rad - 0.5f, rad - 0.5f), br, 1.f);
    } else if (styleKind == 2) {
        br->SetColor(D2D1::ColorF(0.90f, 0.25f, 0.23f, press ? 0.36f : hover ? 0.28f : 0.18f));
        rt->FillRoundedRectangle(rr, br);
        br->SetColor(D2D1::ColorF(1.f, 0.44f, 0.40f, press || hover ? 0.72f : 0.45f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect({ r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f }, rad - 0.5f, rad - 0.5f), br, 1.f);
    } else {
        const float a = press ? 0.22f : hover ? 0.16f : 0.09f;
        br->SetColor(D2D1::ColorF(1, 1, 1, a));
        rt->FillRoundedRectangle(rr, br);
        vidro::Borda(rt, r, rad, 1.f, true, 0.65f, true, hover || press ? 1.f : 0.35f);
    }

    if (focused) {
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.55f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect({ r.left - 2.f, r.top - 2.f, r.right + 2.f, r.bottom + 2.f }, rad + 2.f, rad + 2.f), br, 1.f);
    }

    const D2D1_COLOR_F ink = styleKind == 1 ? D2D1::ColorF(0.05f, 0.05f, 0.07f, 1.f)
        : styleKind == 2 ? D2D1::ColorF(1.f, 0.85f, 0.84f, 1.f)
        : D2D1::ColorF(1, 1, 1, 0.96f);

    if (glyph && g_ui.tfIcon && g_ui.tfBtn && label && *label) {
        IDWriteTextLayout* tl = nullptr;
        float textW = 60.f;
        if (SUCCEEDED(g_ui.dw->CreateTextLayout(label, static_cast<UINT32>(wcslen(label)), g_ui.tfBtn, 300.f, h, &tl))) {
            DWRITE_TEXT_METRICS tm{};
            tl->GetMetrics(&tm);
            textW = tm.widthIncludingTrailingWhitespace;
            tl->Release();
        }
        const float iw = 14.f, gap = 6.f;
        const float total = iw + gap + textW;
        const float x0 = r.left + std::max(10.f, (r.right - r.left - total) / 2.f);
        const wchar_t gs[2]{ glyph, 0 };
        br->SetColor(ink);
        g_ui.tfIcon->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        rt->DrawText(gs, 1, g_ui.tfIcon, { x0, r.top, x0 + iw, r.bottom }, br);
        g_ui.tfBtn->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        rt->DrawText(label, static_cast<UINT32>(wcslen(label)), g_ui.tfBtn,
                     { x0 + iw + gap, r.top, r.right - 8.f, r.bottom }, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    } else if (glyph && g_ui.tfIcon && (!label || !*label)) {
        const wchar_t gs[2]{ glyph, 0 };
        br->SetColor(ink);
        g_ui.tfIcon->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        rt->DrawText(gs, 1, g_ui.tfIcon, r, br);
    } else if (g_ui.tfBtn && label) {
        br->SetColor(ink);
        g_ui.tfBtn->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        rt->DrawText(label, static_cast<UINT32>(wcslen(label)), g_ui.tfBtn,
                     { r.left + 8.f, r.top, r.right - 8.f, r.bottom }, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

void DrawGlassCheckbox(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, HitId id, D2D1_POINT_2F pos, float width,
                       bool checked, const wchar_t* label) {
    const D2D1_RECT_F row{ pos.x, pos.y, pos.x + width, pos.y + 24.f };
    AddHit(id, row);
    const bool hover = g_ui.hoverId == id;
    const bool focused = g_ui.focusId == id;
    const D2D1_RECT_F box{ pos.x, pos.y + 4.f, pos.x + 16.f, pos.y + 20.f };
    const float rad = 4.5f;

    if (checked) {
        br->SetColor(D2D1::ColorF(1, 1, 1, hover ? 0.96f : 0.88f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(box, rad, rad), br);
        ID2D1PathGeometry* path = nullptr;
        if (SUCCEEDED(g_ui.d2d->CreatePathGeometry(&path))) {
            ID2D1GeometrySink* s = nullptr;
            if (SUCCEEDED(path->Open(&s))) {
                s->BeginFigure({ box.left + 3.6f, box.top + 8.4f }, D2D1_FIGURE_BEGIN_HOLLOW);
                s->AddLine({ box.left + 6.8f, box.top + 11.5f });
                s->AddLine({ box.left + 12.4f, box.top + 4.8f });
                s->EndFigure(D2D1_FIGURE_END_OPEN);
                s->Close();
                s->Release();
            }
            br->SetColor(D2D1::ColorF(0.06f, 0.06f, 0.08f, 1.f));
            rt->DrawGeometry(path, br, 1.9f);
            path->Release();
        }
    } else {
        br->SetColor(D2D1::ColorF(1, 1, 1, hover ? 0.16f : 0.09f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(box, rad, rad), br);
        br->SetColor(D2D1::ColorF(1, 1, 1, hover ? 0.42f : 0.25f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect({ box.left + 0.5f, box.top + 0.5f, box.right - 0.5f, box.bottom - 0.5f }, rad, rad), br, 1.f);
    }

    if (focused) {
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.45f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect({ box.left - 2.f, box.top - 2.f, box.right + 2.f, box.bottom + 2.f }, rad + 1.5f, rad + 1.5f), br, 1.f);
    }

    if (g_ui.tfSub && label) {
        br->SetColor(D2D1::ColorF(1, 1, 1, hover ? 0.96f : 0.85f));
        g_ui.tfSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        g_ui.tfSub->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        rt->DrawText(label, static_cast<UINT32>(wcslen(label)), g_ui.tfSub,
                     { box.right + 10.f, row.top, row.right, row.bottom }, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

void DrawNotchHero(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* br, float cx, float top) {
    const float w = g_ui.page == Page::Progress || g_ui.page == Page::Done ? 228.f : 206.f;
    const float h = 34.f;
    const float rad = h / 2.f;
    const D2D1_RECT_F pill{ cx - w / 2.f, top, cx + w / 2.f, top + h };

    // Soft glow behind notch pill
    const bool isOk = g_ui.page == Page::Done && g_ui.finishedSuccess;
    const bool isWarn = g_ui.page == Page::ConfirmUninstall || (g_ui.page == Page::Done && !g_ui.finishedSuccess);
    D2D1_COLOR_F accent = isOk ? D2D1::ColorF(0.20f, 0.84f, 0.44f, 0.20f)
        : isWarn ? D2D1::ColorF(0.95f, 0.34f, 0.30f, 0.20f)
        : D2D1::ColorF(0.32f, 0.62f, 1.f, 0.16f);
    for (int i = 3; i >= 1; --i) {
        float e = i * 4.f;
        br->SetColor(D2D1::ColorF(accent.r, accent.g, accent.b, accent.a / i));
        rt->FillRoundedRectangle(D2D1::RoundedRect({ pill.left - e, pill.top - e * 0.4f, pill.right + e, pill.bottom + e * 0.6f }, rad + e, rad + e), br);
    }

    br->SetColor(D2D1::ColorF(0.02f, 0.02f, 0.03f, 1.f));
    rt->FillRoundedRectangle(D2D1::RoundedRect(pill, rad, rad), br);
    vidro::Borda(rt, pill, rad, 1.f, true, 0.78f, true, 0.65f);

    // Left badge dot / icon
    const D2D1_POINT_2F dotC{ pill.left + 18.f, (pill.top + pill.bottom) / 2.f };
    if (isOk) {
        br->SetColor(D2D1::ColorF(0.24f, 0.86f, 0.46f, 1.f));
        rt->FillEllipse(D2D1::Ellipse(dotC, 7.f, 7.f), br);
    } else if (isWarn) {
        br->SetColor(D2D1::ColorF(0.96f, 0.34f, 0.30f, 1.f));
        rt->FillEllipse(D2D1::Ellipse(dotC, 6.f, 6.f), br);
    } else {
        br->SetColor(D2D1::ColorF(0.36f, 0.68f, 1.f, 0.95f));
        rt->FillEllipse(D2D1::Ellipse(dotC, 5.f, 5.f), br);
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.40f));
        rt->DrawEllipse(D2D1::Ellipse(dotC, 8.f, 8.f), br, 1.f);
    }

    // Hero label inside the Dynamic Island pill
    const wchar_t* heroLabel = L"Dynamic Island";
    if (g_ui.page == Page::Installed) heroLabel = L"Installed · v1.2.4";
    else if (g_ui.page == Page::ConfirmUninstall) heroLabel = L"Uninstall WacOS Notch";
    else if (g_ui.page == Page::Progress) heroLabel = g_ui.activeAction == ActionKind::Uninstall ? L"Removing…" : L"Installing…";
    else if (g_ui.page == Page::Done) heroLabel = g_ui.activeAction == ActionKind::Uninstall ? L"Removed" : L"Ready to launch";
    else if (g_ui.page == Page::License) heroLabel = L"MIT License";

    if (g_ui.tfSmall) {
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.90f));
        g_ui.tfSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        rt->DrawText(heroLabel, static_cast<UINT32>(wcslen(heroLabel)), g_ui.tfSmall,
                     { pill.left + 28.f, pill.top, pill.right - 34.f, pill.bottom }, br);
    }

    // Animated equalizer bars on the right side of the notch pill
    const float barW = 2.4f, barGap = 2.6f;
    const float barsRight = pill.right - 14.f;
    const float barBaseY = (pill.top + pill.bottom) / 2.f;
    D2D1_COLOR_F barCol = isOk ? D2D1::ColorF(0.24f, 0.86f, 0.46f, 0.95f)
        : isWarn ? D2D1::ColorF(0.96f, 0.34f, 0.30f, 0.90f)
        : D2D1::ColorF(0.45f, 0.75f, 1.f, 0.92f);
    br->SetColor(barCol);
    for (int i = 0; i < 4; ++i) {
        const float wave = 0.5f + 0.5f * std::sin(static_cast<float>(g_ui.animClock) * 5.2f + i * 1.15f);
        const float bh = (g_ui.page == Page::Progress ? (4.f + 10.f * wave) : (3.f + 7.f * wave));
        const float bx = barsRight - (3 - i) * (barW + barGap) - barW;
        rt->FillRoundedRectangle(D2D1::RoundedRect({ bx, barBaseY - bh / 2.f, bx + barW, barBaseY + bh / 2.f }, barW / 2.f, barW / 2.f), br);
    }
}

void Paint() {
    if (!g_ui.hwnd) return;
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(g_ui.hwnd, &ps);
    RECT client{};
    GetClientRect(g_ui.hwnd, &client);
    const int wPx = std::max<int>(1, client.right - client.left);
    const int hPx = std::max<int>(1, client.bottom - client.top);

    EnsureFonts();
    if (!g_ui.d2d) D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, &g_ui.d2d);
    if (!g_ui.memDc) g_ui.memDc = CreateCompatibleDC(nullptr);
    if (wPx != g_ui.dibW || hPx != g_ui.dibH || !g_ui.dib) {
        if (g_ui.dib) DeleteObject(g_ui.dib);
        BITMAPINFO bi{};
        bi.bmiHeader = { sizeof(BITMAPINFOHEADER), wPx, -hPx, 1, 32, BI_RGB };
        void* bits = nullptr;
        g_ui.dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (g_ui.dib) SelectObject(g_ui.memDc, g_ui.dib);
        g_ui.dibW = wPx;
        g_ui.dibH = hPx;
    }
    if (!g_ui.rt && g_ui.d2d) {
        auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(g_ui.dpi), static_cast<float>(g_ui.dpi));
        g_ui.d2d->CreateDCRenderTarget(&props, &g_ui.rt);
        if (g_ui.rt) g_ui.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    }

    if (!g_ui.rt || !g_ui.dib) {
        EndPaint(g_ui.hwnd, &ps);
        return;
    }
    if (!g_ui.br) g_ui.rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &g_ui.br);

    RECT bindRc{ 0, 0, wPx, hPx };
    g_ui.rt->BindDC(g_ui.memDc, &bindRc);
    g_ui.rt->SetDpi(static_cast<float>(g_ui.dpi), static_cast<float>(g_ui.dpi));
    g_ui.rt->SetTransform(D2D1::Matrix3x2F::Identity());
    g_ui.rt->BeginDraw();

    const float W = Dip(wPx);
    const float H = Dip(hPx);
    auto* rt = g_ui.rt;
    auto* br = g_ui.br;

    g_ui.hits.clear();
    rt->Clear(D2D1::ColorF(0.055f, 0.055f, 0.068f, 1.f));

    // Top subtle ambient Tahoe sheen
    {
        D2D1_GRADIENT_STOP stops[2]{
            { 0.f, D2D1::ColorF(0.16f, 0.21f, 0.30f, 0.38f) },
            { 1.f, D2D1::ColorF(0.055f, 0.055f, 0.068f, 0.f) }
        };
        ID2D1GradientStopCollection* gsc = nullptr;
        if (SUCCEEDED(rt->CreateGradientStopCollection(stops, 2, &gsc))) {
            ID2D1LinearGradientBrush* lg = nullptr;
            if (SUCCEEDED(rt->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({ W / 2.f, 0.f }, { W / 2.f, 160.f }), gsc, &lg))) {
                rt->FillRectangle({ 0.f, 0.f, W, 160.f }, lg);
                lg->Release();
            }
            gsc->Release();
        }
    }

    // Specular window rim
    vidro::Borda(rt, { 0.5f, 0.5f, W - 0.5f, H - 0.5f }, 12.f, 1.f, true, 0.72f, true, 0.55f);

    // Top-right window controls (Minimize / Close)
    auto drawSysBtn = [&](HitId id, D2D1_RECT_F r, bool isClose) {
        AddHit(id, r);
        const bool hover = g_ui.hoverId == id;
        const bool press = g_ui.pressId == id;
        if (hover || press) {
            br->SetColor(isClose
                ? D2D1::ColorF(0.90f, 0.25f, 0.24f, press ? 0.90f : 0.75f)
                : D2D1::ColorF(1, 1, 1, press ? 0.20f : 0.12f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(r, 12.f, 12.f), br);
        }
        br->SetColor(D2D1::ColorF(1, 1, 1, hover ? 0.95f : 0.60f));
        const float cx = (r.left + r.right) / 2.f, cy = (r.top + r.bottom) / 2.f;
        if (isClose) {
            rt->DrawLine({ cx - 4.f, cy - 4.f }, { cx + 4.f, cy + 4.f }, br, 1.4f);
            rt->DrawLine({ cx + 4.f, cy - 4.f }, { cx - 4.f, cy + 4.f }, br, 1.4f);
        } else {
            rt->DrawLine({ cx - 4.5f, cy }, { cx + 4.5f, cy }, br, 1.4f);
        }
    };
    drawSysBtn(HitMin, { W - 66.f, 12.f, W - 42.f, 36.f }, false);
    drawSysBtn(HitClose, { W - 36.f, 12.f, W - 12.f, 36.f }, true);

    // Hero Dynamic Island & Title
    DrawNotchHero(rt, br, W / 2.f, 24.f);

    const wchar_t* heading = kAppName;
    std::wstring sub = L"Dynamic Island, Quick Controls & Instant Search";
    if (g_ui.page == Page::Installed) {
        heading = L"WacOS Notch is installed";
        sub = L"Update to v1.2.4, customize path, or uninstall";
    } else if (g_ui.page == Page::ConfirmUninstall) {
        heading = L"Uninstall WacOS Notch?";
        sub = L"Removes app files, Start Menu shortcut, and auto-start entry";
    } else if (g_ui.page == Page::Progress) {
        heading = g_ui.activeAction == ActionKind::Uninstall ? L"Uninstalling WacOS Notch" : L"Installing WacOS Notch";
        sub = g_ui.statusText;
    } else if (g_ui.page == Page::Done) {
        heading = g_ui.finishedSuccess
            ? (g_ui.activeAction == ActionKind::Uninstall ? L"Uninstalled" : L"All set")
            : L"Something went wrong";
        sub = g_ui.finishedSuccess ? g_ui.statusText : g_ui.errorText;
    } else if (g_ui.page == Page::License) {
        heading = L"WacOS Notch License";
        sub = L"MIT License";
    }

    if (g_ui.tfTitle) {
        br->SetColor(D2D1::ColorF(1, 1, 1, 1));
        g_ui.tfTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        rt->DrawText(heading, static_cast<UINT32>(wcslen(heading)), g_ui.tfTitle, { 28.f, 72.f, W - 28.f, 102.f }, br);
    }
    if (g_ui.tfSub) {
        br->SetColor(D2D1::ColorF(1, 1, 1, g_ui.finishedSuccess ? 0.64f : 0.85f));
        g_ui.tfSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        g_ui.tfSub->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        rt->DrawText(sub.c_str(), static_cast<UINT32>(sub.size()), g_ui.tfSub, { 28.f, 106.f, W - 28.f, 144.f }, br,
                     D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

    // Body content by page
    if (g_ui.page == Page::Ready || g_ui.page == Page::Installed) {
        // Destination / info strip card
        const D2D1_RECT_F infoCard{ 28.f, 140.f, W - 28.f, 184.f };
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.055f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(infoCard, 12.f, 12.f), br);
        vidro::Borda(rt, infoCard, 12.f, 1.f, true, 0.45f, true, 0.25f);

        std::wstring pathStr = g_opts.installDir.wstring();
        std::wstring meta = g_ui.page == Page::Installed
            ? L"Current install · App size ~1.2 MB · Settings preserved"
            : L"User install · No administrator prompt · ~1.2 MB";
        if (g_ui.tfSmall) {
            g_ui.tfSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.88f));
            rt->DrawText(pathStr.c_str(), static_cast<UINT32>(pathStr.size()), g_ui.tfSmall,
                         { infoCard.left + 12.f, infoCard.top + 5.f, infoCard.right - 12.f, infoCard.top + 23.f }, br,
                         D2D1_DRAW_TEXT_OPTIONS_CLIP);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.48f));
            rt->DrawText(meta.c_str(), static_cast<UINT32>(meta.size()), g_ui.tfSmall,
                         { infoCard.left + 12.f, infoCard.top + 22.f, infoCard.right - 12.f, infoCard.bottom - 4.f }, br,
                         D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }

        // Action row
        const float btnY = 198.f, btnH = 36.f;
        if (g_ui.page == Page::Installed) {
            DrawGlassButton(rt, br, HitPrimary, { 28.f, btnY, 178.f, btnY + btnH }, L"Update", 0xE896, 1);
            DrawGlassButton(rt, br, HitSecondary, { 186.f, btnY, 306.f, btnY + btnH },
                            g_ui.customizeOpen ? L"Hide options" : L"Customize", 0xE713, 0);
            DrawGlassButton(rt, br, HitUninstall, { 314.f, btnY, W - 28.f, btnY + btnH }, L"Uninstall", 0xE74D, 2);
        } else {
            DrawGlassButton(rt, br, HitPrimary, { 28.f, btnY, 274.f, btnY + btnH }, L"Install", 0xE896, 1);
            DrawGlassButton(rt, br, HitSecondary, { 284.f, btnY, W - 28.f, btnY + btnH },
                            g_ui.customizeOpen ? L"Hide options" : L"Customize", 0xE713, 0);
        }

        if (g_ui.customizeOpen) {
            // Options drawer below action row
            const D2D1_RECT_F drawer{ 28.f, 250.f, W - 28.f, 398.f };
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.045f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(drawer, 12.f, 12.f), br);
            vidro::Borda(rt, drawer, 12.f, 1.f, true, 0.45f, true, 0.25f);

            if (g_ui.tfSmall) {
                br->SetColor(D2D1::ColorF(1, 1, 1, 0.65f));
                g_ui.tfSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                rt->DrawText(L"Install folder", 14, g_ui.tfSmall,
                             { drawer.left + 12.f, drawer.top + 8.f, drawer.right - 120.f, drawer.top + 26.f }, br,
                             D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            DrawGlassButton(rt, br, HitBrowse, { drawer.right - 112.f, drawer.top + 10.f, drawer.right - 12.f, drawer.top + 38.f },
                            L"Browse…", 0xE8B7, 0);
            if (g_ui.tfSmall) {
                br->SetColor(D2D1::ColorF(1, 1, 1, 0.85f));
                rt->DrawText(pathStr.c_str(), static_cast<UINT32>(pathStr.size()), g_ui.tfSmall,
                             { drawer.left + 12.f, drawer.top + 24.f, drawer.right - 120.f, drawer.top + 42.f }, br,
                             D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }

            DrawGlassCheckbox(rt, br, HitOptStartup, { drawer.left + 12.f, drawer.top + 52.f }, 360.f,
                              g_opts.startWithWindows, L"Start WacOS Notch automatically with Windows");
            DrawGlassCheckbox(rt, br, HitOptShortcut, { drawer.left + 12.f, drawer.top + 80.f }, 360.f,
                              g_opts.createShortcut, L"Add Start Menu shortcut");
            DrawGlassCheckbox(rt, br, HitOptLaunch, { drawer.left + 12.f, drawer.top + 108.f }, 360.f,
                              g_opts.launchAfter, L"Launch WacOS Notch when finished");
        }

        // Bottom subtle License link
        const float footY = H - 38.f;
        const D2D1_RECT_F licRect{ W / 2.f - 54.f, footY, W / 2.f + 54.f, footY + 22.f };
        AddHit(HitLicenseLink, licRect);
        if (g_ui.tfSmall) {
            br->SetColor(D2D1::ColorF(1, 1, 1, g_ui.hoverId == HitLicenseLink ? 0.88f : 0.45f));
            g_ui.tfSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawText(L"View MIT License", 16, g_ui.tfSmall, licRect, br);
        }
    } else if (g_ui.page == Page::ConfirmUninstall) {
        const D2D1_RECT_F card{ 28.f, 142.f, W - 28.f, 224.f };
        br->SetColor(D2D1::ColorF(0.95f, 0.30f, 0.28f, 0.08f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(card, 12.f, 12.f), br);
        br->SetColor(D2D1::ColorF(1.f, 0.44f, 0.40f, 0.26f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect({ card.left + 0.5f, card.top + 0.5f, card.right - 0.5f, card.bottom - 0.5f }, 11.5f, 11.5f), br, 1.f);

        std::wstring targetLine = L"Folder: " + g_opts.installDir.wstring();
        if (g_ui.tfSmall) {
            g_ui.tfSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.84f));
            rt->DrawText(targetLine.c_str(), static_cast<UINT32>(targetLine.size()), g_ui.tfSmall,
                         { card.left + 14.f, card.top + 12.f, card.right - 14.f, card.top + 32.f }, br,
                         D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
        DrawGlassCheckbox(rt, br, HitOptDeleteData, { card.left + 14.f, card.top + 42.f }, 370.f,
                          g_opts.deleteUserData, L"Also delete saved settings & preferences");

        const float btnY = 248.f, btnH = 36.f;
        DrawGlassButton(rt, br, HitUninstall, { 28.f, btnY, 240.f, btnY + btnH }, L"Uninstall now", 0xE74D, 2);
        DrawGlassButton(rt, br, HitSecondary, { 250.f, btnY, W - 28.f, btnY + btnH }, L"Cancel", 0, 0);
    } else if (g_ui.page == Page::Progress) {
        const D2D1_RECT_F track{ 36.f, 176.f, W - 36.f, 186.f };
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.12f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(track, 5.f, 5.f), br);

        const float p = std::clamp(g_ui.visualProgress, 0.04f, 1.f);
        const D2D1_RECT_F fill{ track.left, track.top, track.left + (track.right - track.left) * p, track.bottom };
        br->SetColor(g_ui.activeAction == ActionKind::Uninstall
            ? D2D1::ColorF(0.95f, 0.36f, 0.34f, 0.95f)
            : D2D1::ColorF(1, 1, 1, 0.94f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(fill, 5.f, 5.f), br);

        if (g_ui.tfSmall) {
            const int pct = static_cast<int>(std::lround(g_ui.visualProgress * 100.f));
            std::wstring pctText = std::to_wstring(pct) + L"%";
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.56f));
            g_ui.tfSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            rt->DrawText(pctText.c_str(), static_cast<UINT32>(pctText.size()), g_ui.tfSmall,
                         { 36.f, 200.f, W - 36.f, 222.f }, br);
        }
    } else if (g_ui.page == Page::Done) {
        const float btnY = 198.f, btnH = 36.f;
        if (g_ui.finishedSuccess && g_ui.activeAction == ActionKind::Install) {
            DrawGlassButton(rt, br, HitDoneLaunch, { 28.f, btnY, 274.f, btnY + btnH }, L"Launch WacOS Notch", 0xE768, 1);
            DrawGlassButton(rt, br, HitDoneClose, { 284.f, btnY, W - 28.f, btnY + btnH }, L"Done", 0, 0);
        } else {
            DrawGlassButton(rt, br, HitDoneClose, { 110.f, btnY, W - 110.f, btnY + btnH }, L"Close", 0, 1);
        }
    } else if (g_ui.page == Page::License) {
        const D2D1_RECT_F box{ 28.f, 134.f, W - 28.f, H - 64.f };
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.045f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(box, 12.f, 12.f), br);
        vidro::Borda(rt, box, 12.f, 1.f, true, 0.45f, true, 0.25f);
        if (g_ui.tfMono) {
            rt->PushAxisAlignedClip({ box.left + 12.f, box.top + 10.f, box.right - 12.f, box.bottom - 10.f }, D2D1_ANTIALIAS_MODE_ALIASED);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.82f));
            rt->DrawText(g_ui.licenseText.c_str(), static_cast<UINT32>(g_ui.licenseText.size()), g_ui.tfMono,
                         { box.left + 12.f, box.top + 10.f - g_ui.licenseScroll, box.right - 12.f, box.bottom + 400.f }, br);
            rt->PopAxisAlignedClip();
        }
        DrawGlassButton(rt, br, HitLicenseBack, { W / 2.f - 70.f, H - 50.f, W / 2.f + 70.f, H - 14.f }, L"Back", 0, 0);
    }

    const HRESULT hr = rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        ReleaseSurface();
    } else if (SUCCEEDED(hr)) {
        BitBlt(hdc, 0, 0, wPx, hPx, g_ui.memDc, 0, 0, SRCCOPY);
    }
    EndPaint(g_ui.hwnd, &ps);
}

void StartOperation(ActionKind kind) {
    if (g_workerBusy.exchange(true)) return;
    g_ui.activeAction = kind;
    g_ui.page = Page::Progress;
    g_ui.progress = 0.06f;
    g_ui.visualProgress = 0.06f;
    g_ui.wasUpdate = g_ui.existingInstalled;
    g_ui.statusText = kind == ActionKind::Uninstall ? L"Preparing to uninstall…" : L"Starting installation…";
    g_ui.errorText.clear();
    SyncWindowSize();
    InvalidateRect(g_ui.hwnd, nullptr, FALSE);

    std::thread([kind] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        std::wstring err;
        const bool ok = kind == ActionKind::Uninstall ? PerformUninstallSync(err) : PerformInstallSync(err);
        CoUninitialize();
        g_ui.finishedSuccess = ok;
        g_ui.errorText = err;
        g_workerBusy = false;
        if (g_ui.hwnd) PostMessageW(g_ui.hwnd, kProgressMsg, ok ? 1001 : 1002, 0);
    }).detach();
}

void BrowseFolder() {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))) || !dlg)
        return;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    dlg->SetTitle(L"Choose install folder for WacOS Notch");
    if (SUCCEEDED(dlg->Show(g_ui.hwnd))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dlg->GetResult(&item)) && item) {
            PWSTR psz = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &psz)) && psz) {
                fs::path chosen(psz);
                if (_wcsicmp(chosen.filename().wstring().c_str(), L"WacOS Notch") != 0)
                    chosen /= L"WacOS Notch";
                g_opts.installDir = std::move(chosen);
                CoTaskMemFree(psz);
            }
            item->Release();
        }
    }
    dlg->Release();
    InvalidateRect(g_ui.hwnd, nullptr, FALSE);
}

void TriggerHit(HitId id) {
    switch (id) {
    case HitMin:
        ShowWindow(g_ui.hwnd, SW_MINIMIZE);
        break;
    case HitClose:
    case HitDoneClose:
        DestroyWindow(g_ui.hwnd);
        break;
    case HitPrimary:
        if (g_ui.page == Page::Ready || g_ui.page == Page::Installed) StartOperation(ActionKind::Install);
        break;
    case HitSecondary:
        if (g_ui.page == Page::Ready || g_ui.page == Page::Installed) {
            g_ui.customizeOpen = !g_ui.customizeOpen;
            SyncWindowSize();
        } else if (g_ui.page == Page::ConfirmUninstall) {
            if (g_opts.cliUninstall) { DestroyWindow(g_ui.hwnd); return; }
            g_ui.page = g_ui.existingInstalled ? Page::Installed : Page::Ready;
            SyncWindowSize();
        }
        break;
    case HitUninstall:
        if (g_ui.page == Page::Installed) {
            g_ui.page = Page::ConfirmUninstall;
            SyncWindowSize();
        } else if (g_ui.page == Page::ConfirmUninstall) {
            StartOperation(ActionKind::Uninstall);
        }
        break;
    case HitBrowse:
        BrowseFolder();
        break;
    case HitOptStartup:
        g_opts.startWithWindows = !g_opts.startWithWindows;
        break;
    case HitOptShortcut:
        g_opts.createShortcut = !g_opts.createShortcut;
        break;
    case HitOptLaunch:
        g_opts.launchAfter = !g_opts.launchAfter;
        break;
    case HitOptDeleteData:
        g_opts.deleteUserData = !g_opts.deleteUserData;
        break;
    case HitLicenseLink:
        if (g_ui.licenseText.empty()) g_ui.licenseText = LoadLicenseResource();
        g_ui.returnPage = g_ui.page;
        g_ui.page = Page::License;
        SyncWindowSize();
        break;
    case HitLicenseBack:
        g_ui.page = g_ui.returnPage;
        SyncWindowSize();
        break;
    case HitDoneLaunch:
        LaunchInstalledApp();
        DestroyWindow(g_ui.hwnd);
        break;
    default:
        break;
    }
    InvalidateRect(g_ui.hwnd, nullptr, FALSE);
}

void AdvanceFocus(bool reverse) {
    std::vector<HitId> tabOrder;
    for (const auto& h : g_ui.hits) {
        if (h.id != HitMin && h.id != HitClose) tabOrder.push_back(h.id);
    }
    if (tabOrder.empty()) { g_ui.focusId = HitNone; return; }
    auto it = std::find(tabOrder.begin(), tabOrder.end(), g_ui.focusId);
    if (it == tabOrder.end()) {
        g_ui.focusId = reverse ? tabOrder.back() : tabOrder.front();
    } else {
        size_t idx = static_cast<size_t>(it - tabOrder.begin());
        idx = reverse ? (idx == 0 ? tabOrder.size() - 1 : idx - 1) : (idx + 1) % tabOrder.size();
        g_ui.focusId = tabOrder[idx];
    }
    InvalidateRect(g_ui.hwnd, nullptr, FALSE);
}

LRESULT CALLBACK SetupProc(HWND hwnd, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_CREATE:
        g_ui.hwnd = hwnd;
        g_ui.dpi = GetDpiForWindow(hwnd);
        if (!g_ui.dpi) g_ui.dpi = 96;
        g_ui.lastTick = GetTickCount64();
        {
            const BOOL darkMode = TRUE;
            DwmSetWindowAttribute(hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &darkMode, sizeof(darkMode));
            const DWORD cornerPref = 2; // DWMWCP_ROUND
            DwmSetWindowAttribute(hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &cornerPref, sizeof(cornerPref));
            const COLORREF border = RGB(52, 54, 62);
            DwmSetWindowAttribute(hwnd, 34 /*DWMWA_BORDER_COLOR*/, &border, sizeof(border));
        }
        SetTimer(hwnd, kAnimTimer, 16, nullptr);
        return 0;
    case WM_PAINT:
        Paint();
        return 0;
    case WM_DPICHANGED: {
        g_ui.dpi = HIWORD(w) ? HIWORD(w) : 96;
        const RECT* suggested = reinterpret_cast<const RECT*>(l);
        if (suggested) SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                                    Px(kCardWidth), Px(g_ui.heightDip), SWP_NOZORDER | SWP_NOACTIVATE);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_NCHITTEST: {
        POINT pt{ GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        ScreenToClient(hwnd, &pt);
        if (HitTestDip({ Dip(pt.x), Dip(pt.y) }) == HitNone) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_MOUSEMOVE: {
        TRACKMOUSEEVENT tme{ sizeof(tme), TME_LEAVE, hwnd, 0 };
        TrackMouseEvent(&tme);
        const HitId hit = HitTestDip({ Dip(GET_X_LPARAM(l)), Dip(GET_Y_LPARAM(l)) });
        if (hit != g_ui.hoverId) {
            g_ui.hoverId = hit;
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_ui.hoverId != HitNone) {
            g_ui.hoverId = HitNone;
            InvalidateRect(g_ui.hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_MOUSEWHEEL:
        if (g_ui.page == Page::License) {
            const int delta = GET_WHEEL_DELTA_WPARAM(w);
            g_ui.licenseScroll = std::clamp(g_ui.licenseScroll - delta / 4, 0, 140);
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case WM_LBUTTONDOWN:
        SetFocus(hwnd);
        g_ui.pressId = HitTestDip({ Dip(GET_X_LPARAM(l)), Dip(GET_Y_LPARAM(l)) });
        if (g_ui.pressId != HitNone) SetCapture(hwnd);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP: {
        const HitId pressed = g_ui.pressId;
        g_ui.pressId = HitNone;
        if (GetCapture() == hwnd) ReleaseCapture();
        const HitId released = HitTestDip({ Dip(GET_X_LPARAM(l)), Dip(GET_Y_LPARAM(l)) });
        if (pressed != HitNone && pressed == released) TriggerHit(released);
        else InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_KEYDOWN:
        if (w == VK_TAB) {
            AdvanceFocus((GetKeyState(VK_SHIFT) & 0x8000) != 0);
            return 0;
        }
        if (w == VK_SPACE && g_ui.focusId != HitNone) {
            TriggerHit(g_ui.focusId);
            return 0;
        }
        if (w == VK_RETURN) {
            if (g_ui.focusId != HitNone) TriggerHit(g_ui.focusId);
            else if (g_ui.page == Page::Ready || g_ui.page == Page::Installed) TriggerHit(HitPrimary);
            else if (g_ui.page == Page::ConfirmUninstall) TriggerHit(HitUninstall);
            else if (g_ui.page == Page::Done) TriggerHit(g_ui.finishedSuccess && g_ui.activeAction == ActionKind::Install ? HitDoneLaunch : HitDoneClose);
            else if (g_ui.page == Page::License) TriggerHit(HitLicenseBack);
            return 0;
        }
        if (w == VK_ESCAPE) {
            if (g_ui.page == Page::License) TriggerHit(HitLicenseBack);
            else if (g_ui.page == Page::ConfirmUninstall) TriggerHit(HitSecondary);
            else if (g_ui.customizeOpen) TriggerHit(HitSecondary);
            else if (!g_workerBusy) DestroyWindow(hwnd);
            return 0;
        }
        return 0;
    case WM_TIMER:
        if (w == kAnimTimer) {
            const ULONGLONG now = GetTickCount64();
            const float dt = std::clamp(static_cast<float>(now - g_ui.lastTick) / 1000.f, 0.001f, 0.05f);
            g_ui.lastTick = now;
            g_ui.animClock += dt;

            if (std::fabs(g_ui.heightDip - g_ui.targetHeightDip) > 0.4f) {
                g_ui.heightDip += (g_ui.targetHeightDip - g_ui.heightDip) * std::min(1.f, dt * 16.f);
                SyncWindowSize(false);
            } else if (g_ui.heightDip != g_ui.targetHeightDip) {
                g_ui.heightDip = g_ui.targetHeightDip;
                SyncWindowSize(false);
            }

            if (g_ui.page == Page::Progress) {
                g_ui.visualProgress += (g_ui.progress - g_ui.visualProgress) * std::min(1.f, dt * 10.f);
            }
            InvalidateRect(hwnd, nullptr, FALSE);
        }
        return 0;
    case kProgressMsg: {
        wchar_t* msg = reinterpret_cast<wchar_t*>(l);
        if (w <= 1000) {
            g_ui.progress = static_cast<float>(w) / 1000.f;
            if (msg) g_ui.statusText = msg;
        } else {
            g_ui.progress = 1.f;
            g_ui.visualProgress = 1.f;
            g_ui.page = Page::Done;
            if (g_ui.finishedSuccess) {
                if (g_ui.activeAction == ActionKind::Uninstall) {
                    g_ui.statusText = L"WacOS Notch has been removed from this PC.";
                } else {
                    g_ui.statusText = g_ui.wasUpdate ? L"WacOS Notch updated successfully." : L"Installed to " + g_opts.installDir.wstring();
                    if (g_opts.launchAfter) LaunchInstalledApp();
                }
            }
            SyncWindowSize();
        }
        if (msg) free(msg);
        InvalidateRect(hwnd, nullptr, FALSE);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_DESTROY:
        KillTimer(hwnd, kAnimTimer);
        ReleaseSurface();
        ScheduleSelfCleanupIfNeeded();
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, message, w, l);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR cmdLine, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    InitPathsAndArgs(cmdLine);

    if (g_opts.silent) {
        std::wstring err;
        const bool ok = g_opts.cliUninstall ? PerformUninstallSync(err) : PerformInstallSync(err);
        ScheduleSelfCleanupIfNeeded();
        CoUninitialize();
        return ok ? 0 : 1;
    }

    if (g_opts.cliUninstall) g_ui.page = Page::ConfirmUninstall;
    else if (g_ui.existingInstalled) g_ui.page = Page::Installed;
    else g_ui.page = Page::Ready;

    g_ui.heightDip = DesiredHeightForState();
    g_ui.targetHeightDip = g_ui.heightDip;

    WNDCLASSEXW cls{ sizeof(cls) };
    cls.hInstance = instance;
    cls.lpfnWndProc = SetupProc;
    cls.lpszClassName = kClassName;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    if (!RegisterClassExW(&cls)) { CoUninitialize(); return 1; }

    const int initDpi = GetDpiForSystem() ? GetDpiForSystem() : 96;
    g_ui.dpi = initDpi;
    const int winW = Px(kCardWidth);
    const int winH = Px(g_ui.heightDip);
    RECT workArea{};
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &workArea, 0);
    const int x = workArea.left + (workArea.right - workArea.left - winW) / 2;
    const int y = workArea.top + (workArea.bottom - workArea.top - winH) / 2;

    HWND hwnd = CreateWindowExW(WS_EX_APPWINDOW, kClassName, L"WacOS Notch Setup",
                                WS_POPUP | WS_VISIBLE | WS_MINIMIZEBOX | WS_SYSMENU,
                                x, y, winW, winH, nullptr, nullptr, instance, nullptr);
    if (!hwnd) { CoUninitialize(); return 1; }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CoUninitialize();
    return 0;
}
