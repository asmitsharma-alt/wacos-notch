#include "shell/shell.h"
#include "comum/simbolos.h"
#include "settings_resources.h"
#include "quick_controls.h"
#include "quick_search.h"
#include <shlobj.h>
#include <shellscalingapi.h>
#include <shellapi.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mmsystem.h>
#include <wtsapi32.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.UI.Notifications.Management.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <set>

namespace {
constexpr UINT TrayMessage = WM_APP + 1;
constexpr UINT ToastMessage = WM_APP + 2;
constexpr UINT EndpointChanged = WM_APP + 3;
constexpr UINT VolumeChanged = WM_APP + 4;
constexpr UINT AltHideMessage = WM_APP + 5;
constexpr UINT TrayId = 1;
constexpr int ToggleVisibilityHotkey = 1;
constexpr int SearchHotkeyId = 2;
constexpr int SearchHotkeyAlternateId = 3;
int activeSearchHotkeyId = SearchHotkeyId;
constexpr wchar_t StartupKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t StartupValue[] = L"WacOSNotch";
enum MenuCommand { NotchStyle = 1, PillStyle, ActivityStyle, Sequoia, Tahoe, Golden, Leopard,
                   Hover, Volume, Notifications, ShowLyrics, StartWithWindows, HideOff, Hide10, Hide20, HideCustom,
                   TransToggle, Trans0, Trans25, Trans50, Trans75, Trans100, ToggleClickThrough,
                   ToggleVisibility, OpenQuick, OpenSearchCmd, Exit };

HWND host;
std::wstring config;
bool locked;
bool capsHeld;
bool leftAltHeld;
bool rightAltHeld;
bool altHidden;
bool visibilityHotkeyRegistered;
UINT searchHotkeyMod = MOD_ALT;
UINT searchHotkeyVk = VK_SPACE;
bool searchHotkeyRegistered = false;
HHOOK keyboard;
winrt::com_ptr<IMMDeviceEnumerator> audio;
winrt::com_ptr<IAudioEndpointVolume> endpoint;
std::wstring audioId;
std::wstring audioName;
bool watchDevices, watchVolume;
float lastVolume = -1;
BOOL lastMute;
ULONGLONG nextAudioCheck;

struct AudioEvents : winrt::implements<AudioEvents, IMMNotificationClient, IAudioEndpointVolumeCallback> {
    explicit AudioEvents(HWND target) : window(target) {}
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) noexcept override {
        if (flow == eRender && role == eConsole) PostMessageW(window, EndpointChanged, 0, 0);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) noexcept override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnNotify(PAUDIO_VOLUME_NOTIFICATION_DATA) noexcept override {
        PostMessageW(window, VolumeChanged, 0, 0);
        return S_OK;
    }
    HWND window;
};
winrt::com_ptr<AudioEvents> audioEvents;

struct Toast { std::wstring app, title, text, id; };

bool OpenApp(const std::wstring& id, const std::wstring& args = {}) {
    if (id.empty()) return false;
    auto target = L"shell:AppsFolder\\" + id;
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", target.c_str(),
        args.empty() ? nullptr : args.c_str(), nullptr, SW_SHOWNORMAL)) > 32;
}

// Keep the current notification list in sync. Windows may deny access for a desktop process.
winrt::fire_and_forget WatchNotifications(HWND window) {
    namespace notifications = winrt::Windows::UI::Notifications;
    namespace management = notifications::Management;
    try {
        auto listener = management::UserNotificationListener::Current();
        auto access = listener.GetAccessStatus();
        if (access == management::UserNotificationListenerAccessStatus::Unspecified)
            access = co_await listener.RequestAccessAsync();
        if (access != management::UserNotificationListenerAccessStatus::Allowed) co_return;
        co_await winrt::resume_background();
        std::set<uint32_t> seen;
        bool first = true;
        while (IsWindow(window)) {
            auto list = co_await listener.GetNotificationsAsync(notifications::NotificationKinds::Toast);
            std::set<uint32_t> next;
            notifications::UserNotification newest{nullptr};
            for (auto const& notification : list) {
                next.insert(notification.Id());
                if (!first && !seen.contains(notification.Id()) &&
                    (!newest || newest.CreationTime() < notification.CreationTime())) newest = notification;
            }
            first = false;
            seen.swap(next);
            if (newest) {
                auto toast = std::make_unique<Toast>();
                auto info = newest.AppInfo();
                toast->app = info.DisplayInfo().DisplayName().c_str();
                toast->id = info.AppUserModelId().c_str();
                auto binding = newest.Notification().Visual().GetBinding(notifications::KnownNotificationBindings::ToastGeneric());
                if (binding) {
                    for (auto const& element : binding.GetTextElements()) {
                        std::wstring entry = element.Text().c_str();
                        if (entry.empty()) continue;
                        if (toast->title.empty()) toast->title = entry;
                        else {
                            if (!toast->text.empty()) toast->text += L" ";
                            toast->text += entry;
                        }
                    }
                }
                if (PostMessageW(window, ToastMessage, 0, reinterpret_cast<LPARAM>(toast.get()))) toast.release();
            }
            co_await winrt::resume_after(std::chrono::seconds(1));
        }
    } catch (const winrt::hresult_error& error) {
        Log(L"notification listener: %ls", error.message().c_str());
    } catch (...) {
        Log(L"notification listener stopped");
    }
}

void Set(const wchar_t* key, const wchar_t* value) {
    WritePrivateProfileStringW(L"Notch", key, value, config.c_str());
}

bool StartsWithWindows() {
    DWORD size = 0;
    return RegGetValueW(HKEY_CURRENT_USER, StartupKey, StartupValue, RRF_RT_REG_SZ, nullptr,
                        nullptr, &size) == ERROR_SUCCESS && size > sizeof(wchar_t);
}

bool SetStartWithWindows(bool enabled) {
    if (!enabled) {
        LSTATUS result = RegDeleteKeyValueW(HKEY_CURRENT_USER, StartupKey, StartupValue);
        return result == ERROR_SUCCESS || result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND;
    }

    wchar_t executable[32768];
    DWORD length = GetModuleFileNameW(nullptr, executable, _countof(executable));
    // Windows limits a Run entry to 260 characters, including the quotes around paths with spaces.
    if (!length || length + 2 > MAX_PATH) return false;
    std::wstring command = L"\"" + std::wstring(executable, length) + L"\"";
    return RegSetKeyValueW(HKEY_CURRENT_USER, StartupKey, StartupValue, REG_SZ, command.c_str(),
                          static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t))) == ERROR_SUCCESS;
}

void SetTheme(bool glass, bool golden, bool leopard) {
    Set(L"liquid_glass", glass ? L"1" : L"0");
    Set(L"golden_gate", golden ? L"1" : L"0");
    Set(L"leopard", leopard ? L"1" : L"0");
}

void ReadVolume() {
    float level;
    BOOL muted;
    if (!endpoint || FAILED(endpoint->GetMasterVolumeLevelScalar(&level)) || FAILED(endpoint->GetMute(&muted))) return;
    if (lastVolume >= 0 && (std::fabs(lastVolume - level) > 0.001f || lastMute != muted) &&
        !quick::InUse() && !quick::Focused())
        ilha::Volume(muted ? 0.f : level, muted != FALSE);
    lastVolume = level;
    lastMute = muted;
}

void DisconnectVolume() {
    if (watchVolume) endpoint->UnregisterControlChangeNotify(audioEvents.as<IAudioEndpointVolumeCallback>().get());
    watchVolume = false;
    endpoint = nullptr;
    audioId.clear();
    audioName.clear();
    lastVolume = -1;
}

void BindAudio() {
    if (!audio) return;
    nextAudioCheck = GetTickCount64() + 1500;
    winrt::com_ptr<IMMDevice> device;
    if (FAILED(audio->GetDefaultAudioEndpoint(eRender, eConsole, device.put()))) {
        DisconnectVolume();
        return;
    }
    PWSTR id = nullptr;
    if (FAILED(device->GetId(&id))) return;
    std::wstring current(id);
    CoTaskMemFree(id);
    if (!endpoint || current != audioId) {
        DisconnectVolume();
        audioId = std::move(current);
        winrt::com_ptr<IPropertyStore> properties;
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, properties.put()))) {
            PROPVARIANT name{};
            if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR && name.pwszVal)
                audioName = name.pwszVal;
            PropVariantClear(&name);
        }
        device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_ALL, nullptr, endpoint.put_void());
        ReadVolume();
    }
    if (endpoint && !watchVolume)
        watchVolume = SUCCEEDED(endpoint->RegisterControlChangeNotify(audioEvents.as<IAudioEndpointVolumeCallback>().get()));
}

LRESULT CALLBACK CapsHook(int code, WPARAM message, LPARAM detail) {
    if (code == HC_ACTION) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(detail);
        const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
        const bool up = message == WM_KEYUP || message == WM_SYSKEYUP;
        if (kb->vkCode == VK_CAPITAL) {
            if (down && !capsHeld) ilha::CapsLock();
            capsHeld = down;
        } else if (kb->vkCode == VK_LMENU || kb->vkCode == VK_RMENU || kb->vkCode == VK_MENU) {
            if (kb->vkCode == VK_LMENU) {
                if (down) leftAltHeld = true;
                else if (up) leftAltHeld = false;
            } else if (kb->vkCode == VK_RMENU) {
                if (down) rightAltHeld = true;
                else if (up) rightAltHeld = false;
            } else {
                if (down) leftAltHeld = true;
                else if (up) leftAltHeld = rightAltHeld = false;
            }
            const bool next = leftAltHeld || rightAltHeld;
            if (next != altHidden && host) {
                altHidden = next;
                PostMessageW(host, AltHideMessage, next ? 1 : 0, 0);
            }
        }
    }
    return CallNextHookEx(nullptr, code, message, detail);
}

UINT WinTrayCreated() {
    static UINT message = RegisterWindowMessageW(L"TaskbarCreated");
    return message;
}

void UpdateTrayIcon(DWORD command) {
    NOTIFYICONDATAW icon{sizeof(icon)};
    icon.hWnd = host;
    icon.uID = TrayId;
    icon.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    icon.uCallbackMessage = TrayMessage;
    icon.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(icon.szTip, L"WacOS Notch");
    Shell_NotifyIconW(command, &icon);
}

INT_PTR CALLBACK AutoHideDialog(HWND dialog, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_INITDIALOG) {
        SendDlgItemMessageW(dialog, IDC_AUTO_HIDE_SECONDS, EM_SETLIMITTEXT, 4, 0);
        SetDlgItemInt(dialog, IDC_AUTO_HIDE_SECONDS, l > 0 ? static_cast<UINT>(l) : 10, FALSE);
        return TRUE;
    }
    if (message != WM_COMMAND) return FALSE;
    if (LOWORD(w) == IDCANCEL) {
        EndDialog(dialog, 0);
        return TRUE;
    }
    if (LOWORD(w) != IDOK) return FALSE;
    BOOL parsed = FALSE;
    UINT seconds = GetDlgItemInt(dialog, IDC_AUTO_HIDE_SECONDS, &parsed, FALSE);
    if (!parsed || seconds < 1 || seconds > ilha::MaxAutoHideSeconds) {
        MessageBoxW(dialog, L"Enter a delay from 1 to 3600 seconds.", L"Auto-hide", MB_OK | MB_ICONINFORMATION);
        SetFocus(GetDlgItem(dialog, IDC_AUTO_HIDE_SECONDS));
        SendDlgItemMessageW(dialog, IDC_AUTO_HIDE_SECONDS, EM_SETSEL, 0, -1);
        return TRUE;
    }
    EndDialog(dialog, seconds);
    return TRUE;
}

enum class MenuPage { All, Theme, AutoHide };

void ShowMenu(HWND owner, MenuPage page = MenuPage::All) {
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    auto style = shell::Setting(L"ilha_estilo", L"notch");
    auto add = [&](UINT id, const wchar_t* label, bool checked = false) {
        AppendMenuW(menu, MF_STRING | (checked ? MF_CHECKED : MF_UNCHECKED), id, label);
    };
    if (page == MenuPage::All) {
        add(NotchStyle, L"Notch", style == L"notch");
        add(PillStyle, L"Pill", style == L"ilha");
        add(ActivityStyle, L"Activity only", style == L"notificacao");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    if (page != MenuPage::AutoHide) {
        add(Sequoia, L"Sequoia", !liquid::On() && !liquid::Leopard());
        add(Tahoe, L"Tahoe", liquid::On() && !liquid::Golden());
        add(Golden, L"Golden Gate", liquid::Golden());
        add(Leopard, L"Leopard", liquid::Leopard());
    }
    if (page == MenuPage::All) {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        add(Hover, L"Open on hover", shell::Setting(L"ilha_passar", L"0") == L"1");
    }
    int autoHide = ilha::AutoHideSeconds();
    if (HMENU hide = page == MenuPage::All ? CreatePopupMenu() : page == MenuPage::AutoHide ? menu : nullptr) {
        auto delay = [&](UINT command, const wchar_t* label, bool selected) {
            AppendMenuW(hide, MF_STRING | (selected ? MF_CHECKED : MF_UNCHECKED), command, label);
        };
        bool custom = autoHide != 0 && autoHide != 10 && autoHide != 20;
        std::wstring label = custom ? L"&Custom (" + std::to_wstring(autoHide) + L" seconds)..." : L"&Custom...";
        delay(HideOff, L"&Off", autoHide == 0);
        delay(Hide10, L"&10 seconds", autoHide == 10);
        delay(Hide20, L"&20 seconds", autoHide == 20);
        delay(HideCustom, label.c_str(), custom);
        if (hide != menu && !AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(hide), L"&Auto-hide"))
            DestroyMenu(hide);
    }
    bool startsWithWindows = false;
    if (page == MenuPage::All) {
        add(Volume, L"Show volume", shell::Setting(L"ilha_volume", L"1") == L"1");
        add(Notifications, L"Show Windows notifications", shell::Setting(L"ilha_notificacoes", L"1") == L"1");
        add(ShowLyrics, L"Show lyrics", shell::Setting(L"lyrics", L"1") == L"1");
        add(ToggleClickThrough, L"Click-through mode", quick::ClickThrough());
        if (HMENU transMenu = CreatePopupMenu()) {
            const bool transOn = quick::TransparencyMode();
            const int transPct = quick::TransparencyDensity();
            auto tr = [&](UINT command, const wchar_t* label, bool checked) {
                AppendMenuW(transMenu, MF_STRING | (checked ? MF_CHECKED : MF_UNCHECKED), command, label);
            };
            tr(TransToggle, transOn ? L"Enabled" : L"Enable transparency", transOn);
            AppendMenuW(transMenu, MF_SEPARATOR, 0, nullptr);
            tr(Trans0, L"0% (Invisible backdrop)", transOn && transPct == 0);
            tr(Trans25, L"25%", transOn && transPct == 25);
            tr(Trans50, L"50%", transOn && transPct == 50);
            tr(Trans75, L"75%", transOn && transPct == 75);
            tr(Trans100, L"100% (Solid)", transOn && transPct == 100);
            if (!AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(transMenu), L"&Transparency"))
                DestroyMenu(transMenu);
        }
        startsWithWindows = StartsWithWindows();
        add(StartWithWindows, L"Start with &Windows", startsWithWindows);
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        std::wstring searchLabel = searchHotkeyRegistered
            ? L"Quick Search\t" + quick::FormatHotkey(searchHotkeyMod, searchHotkeyVk)
            : L"Quick Search";
        add(OpenSearchCmd, searchLabel.c_str());
        add(OpenQuick, L"Quick Controls");
        add(ToggleVisibility, visibilityHotkeyRegistered ? L"Show / hide notch\tCtrl+Alt+N" : L"Show / hide notch");
        add(Exit, L"Exit");
    }
    POINT cursor{};
    GetCursorPos(&cursor);
    SetForegroundWindow(owner);
    auto selected = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, owner, nullptr);
    DestroyMenu(menu);
    PostMessageW(owner, WM_NULL, 0, 0);
    auto toggle = [](const wchar_t* key) { Set(key, shell::Setting(key, L"1") == L"1" ? L"0" : L"1"); };
    switch (selected) {
    case NotchStyle: Set(L"ilha_estilo", L"notch"); break;
    case PillStyle: Set(L"ilha_estilo", L"ilha"); break;
    case ActivityStyle: Set(L"ilha_estilo", L"notificacao"); break;
    case Sequoia: SetTheme(false, false, false); break;
    case Tahoe: SetTheme(true, false, false); break;
    case Golden: SetTheme(true, true, false); break;
    case Leopard: SetTheme(false, false, true); break;
    case Hover: Set(L"ilha_passar", shell::Setting(L"ilha_passar", L"0") == L"1" ? L"0" : L"1"); break;
    case Volume: toggle(L"ilha_volume"); break;
    case Notifications: toggle(L"ilha_notificacoes"); break;
    case ShowLyrics: toggle(L"lyrics"); break;
    case HideOff: Set(L"auto_hide_seconds", L"0"); break;
    case Hide10: Set(L"auto_hide_seconds", L"10"); break;
    case Hide20: Set(L"auto_hide_seconds", L"20"); break;
    case HideCustom: {
        INT_PTR seconds = DialogBoxParamW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(IDD_AUTO_HIDE_DELAY),
                                          owner, AutoHideDialog, autoHide);
        if (seconds <= 0) return;
        Set(L"auto_hide_seconds", std::to_wstring(seconds).c_str());
        break;
    }
    case TransToggle: quick::SetTransparencyMode(!quick::TransparencyMode()); return;
    case Trans0: quick::SetTransparencyMode(true); quick::SetTransparencyDensity(0); return;
    case Trans25: quick::SetTransparencyMode(true); quick::SetTransparencyDensity(25); return;
    case Trans50: quick::SetTransparencyMode(true); quick::SetTransparencyDensity(50); return;
    case Trans75: quick::SetTransparencyMode(true); quick::SetTransparencyDensity(75); return;
    case Trans100: quick::SetTransparencyMode(true); quick::SetTransparencyDensity(100); return;
    case ToggleClickThrough: quick::SetClickThrough(!quick::ClickThrough()); return;
    case StartWithWindows:
        if (!SetStartWithWindows(!startsWithWindows))
            MessageBoxW(owner, L"Could not change the Windows startup setting.", L"WacOS Notch", MB_OK | MB_ICONERROR);
        return;
    case ToggleVisibility: ilha::ToggleVisibility(); return;
    case OpenSearchCmd: ilha::OpenQuickSearch(); return;
    case OpenQuick: ilha::OpenQuickControls(); return;
    case Exit: PostMessageW(owner, WM_CLOSE, 0, 0); return;
    default: return;
    }
    ilha::Reload();
}

LRESULT CALLBACK HostProc(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_HOTKEY:
        if (w == ToggleVisibilityHotkey) { ilha::ToggleVisibility(); return 0; }
        if (searchHotkeyRegistered && w == static_cast<WPARAM>(activeSearchHotkeyId)) {
            altHidden = false;
            leftAltHeld = rightAltHeld = false;
            ilha::SetAltHidden(false);
            ilha::OpenQuickSearch();
            return 0;
        }
        break;
    case AltHideMessage:
        ilha::SetAltHidden(w != 0);
        return 0;
    case WM_TIMER:
        if (altHidden && (GetAsyncKeyState(VK_LMENU) & 0x8000) == 0 && (GetAsyncKeyState(VK_RMENU) & 0x8000) == 0) {
            leftAltHeld = rightAltHeld = altHidden = false;
            ilha::SetAltHidden(false);
        }
        ilha::SetFullscreen(locked);
        if ((!watchDevices || !watchVolume) && GetTickCount64() >= nextAudioCheck) BindAudio();
        if (!watchVolume) ReadVolume();
        return 0;
    case EndpointChanged: BindAudio(); return 0;
    case VolumeChanged: ReadVolume(); return 0;
    case WM_WTSSESSION_CHANGE:
        if (w == WTS_SESSION_LOCK) locked = true;
        if (w == WTS_SESSION_UNLOCK) locked = false;
        ilha::SetFullscreen(locked);
        return 0;
    case WM_DISPLAYCHANGE: ilha::Reload(); return 0;
    case WM_SETTINGCHANGE: {
        BOOL animate = TRUE;
        if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0))
            anim::reduceMotion = !animate;
        break;
    }
    case TrayMessage:
        if (l == WM_RBUTTONUP || l == WM_LBUTTONUP) ShowMenu(window);
        return 0;
    case ToastMessage: {
        std::unique_ptr<Toast> toast(reinterpret_cast<Toast*>(l));
        ilha::Notificacao(toast->app, toast->title, toast->text, {},
                           [id = toast->id] { OpenApp(id); });
        return 0;
    }
    case WM_DESTROY:
        quick::Hide();
        if (visibilityHotkeyRegistered) UnregisterHotKey(window, ToggleVisibilityHotkey);
        if (searchHotkeyRegistered) UnregisterHotKey(window, activeSearchHotkeyId);
        DisconnectVolume();
        if (watchDevices) audio->UnregisterEndpointNotificationCallback(audioEvents.as<IMMNotificationClient>().get());
        WTSUnRegisterSessionNotification(window);
        UpdateTrayIcon(NIM_DELETE);
        PostQuitMessage(0);
        return 0;
    }
    if (message == WinTrayCreated()) UpdateTrayIcon(NIM_ADD);
    return DefWindowProcW(window, message, w, l);
}
}

std::wstring shell::dir;

quick::Audio quick::AudioState() {
    return { audioName.empty() ? L"Default output" : audioName, lastVolume >= 0 ? lastVolume : 0.f,
             lastMute != FALSE, endpoint && lastVolume >= 0 };
}

quick::HotkeyConfig quick::SearchHotkey() {
    return { searchHotkeyMod, searchHotkeyVk };
}

bool quick::SetSearchHotkey(UINT modifiers, UINT vk, std::wstring& status) {
    if (!host || !vk || !modifiers) {
        status = L"Press a modifier (Ctrl/Alt/Shift) + key.";
        return false;
    }
    const bool unchanged = searchHotkeyRegistered && modifiers == searchHotkeyMod && vk == searchHotkeyVk;
    if (!unchanged) {
        const int nextId = activeSearchHotkeyId == SearchHotkeyId ? SearchHotkeyAlternateId : SearchHotkeyId;
        if (!RegisterHotKey(host, nextId, modifiers | MOD_NOREPEAT, vk)) {
            status = L"Could not register " + FormatHotkey(modifiers, vk) + L". Try another shortcut.";
            return false;
        }
        if (searchHotkeyRegistered) UnregisterHotKey(host, activeSearchHotkeyId);
        activeSearchHotkeyId = nextId;
        searchHotkeyRegistered = true;
    }
    searchHotkeyMod = modifiers;
    searchHotkeyVk = vk;
    Set(L"search_hotkey_mod", std::to_wstring(modifiers).c_str());
    Set(L"search_hotkey_vk", std::to_wstring(vk).c_str());
    status = L"Search shortcut: " + FormatHotkey(modifiers, vk);
    return true;
}

namespace {
struct __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(PCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(PCWSTR, INT, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(PCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(PCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(PCWSTR, INT, PINT64, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(PCWSTR, PINT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(PCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(PCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(PCWSTR wszDeviceId, ERole eRole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(PCWSTR, INT) = 0;
};
constexpr CLSID CLSID_PolicyConfigClient{ 0x870af99c, 0x171d, 0x4f9e, { 0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9 } };
}

std::vector<quick::AudioOutput> quick::AudioOutputs() {
    std::vector<quick::AudioOutput> outputs;
    if (!audio) return outputs;
    winrt::com_ptr<IMMDeviceCollection> collection;
    if (FAILED(audio->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, collection.put()))) return outputs;
    UINT count = 0;
    if (FAILED(collection->GetCount(&count))) return outputs;
    for (UINT i = 0; i < count; ++i) {
        winrt::com_ptr<IMMDevice> device;
        if (FAILED(collection->Item(i, device.put()))) continue;
        PWSTR id = nullptr;
        if (FAILED(device->GetId(&id)) || !id) continue;
        AudioOutput row;
        row.id = id;
        CoTaskMemFree(id);
        row.active = !audioId.empty() && _wcsicmp(row.id.c_str(), audioId.c_str()) == 0;
        winrt::com_ptr<IPropertyStore> properties;
        if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, properties.put()))) {
            PROPVARIANT name{};
            if (SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &name)) && name.vt == VT_LPWSTR && name.pwszVal)
                row.name = name.pwszVal;
            PropVariantClear(&name);
        }
        if (row.name.empty()) row.name = L"Audio output";
        outputs.push_back(std::move(row));
    }
    std::stable_sort(outputs.begin(), outputs.end(), [](const AudioOutput& a, const AudioOutput& b) {
        if (a.active != b.active) return a.active;
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
    return outputs;
}

bool quick::SetAudioOutput(const std::wstring& id) {
    if (id.empty()) return false;
    winrt::com_ptr<IPolicyConfig> policy;
    if (FAILED(CoCreateInstance(CLSID_PolicyConfigClient, nullptr, CLSCTX_ALL, IID_PPV_ARGS(policy.put()))))
        return false;
    const HRESULT console = policy->SetDefaultEndpoint(id.c_str(), eConsole);
    const HRESULT multimedia = policy->SetDefaultEndpoint(id.c_str(), eMultimedia);
    const HRESULT comms = policy->SetDefaultEndpoint(id.c_str(), eCommunications);
    if (FAILED(console) && FAILED(multimedia) && FAILED(comms)) return false;
    BindAudio();
    return true;
}
void quick::SetVolume(float value) {
    if (endpoint) {
        endpoint->SetMasterVolumeLevelScalar(value, nullptr);
        ReadVolume();
    }
}
void quick::ToggleMute() {
    if (endpoint) {
        endpoint->SetMute(!lastMute, nullptr);
        ReadVolume();
    }
}
void quick::ChooseTheme(HWND owner) { ShowMenu(owner, MenuPage::Theme); }
void quick::OpenAutoHide(HWND owner) { ShowMenu(owner, MenuPage::AutoHide); }

bool quick::SaveButtonLayout(const std::wstring& value) {
    return WritePrivateProfileStringW(L"Notch", L"button_layout", value.c_str(), config.c_str()) != 0;
}
void quick::SetNotchStyle(int style) {
    Set(L"ilha_estilo", style == 2 ? L"notificacao" : style == 1 ? L"ilha" : L"notch");
    ilha::Reload();
}
void quick::ToggleLyrics() {
    Set(L"lyrics", shell::Setting(L"lyrics", L"1") == L"1" ? L"0" : L"1");
    ilha::Reload();
}
bool quick::TransparencyMode() {
    return shell::Setting(L"transparency_mode", L"0") == L"1";
}
void quick::SetTransparencyMode(bool on) {
    Set(L"transparency_mode", on ? L"1" : L"0");
    ilha::Reload();
}
int quick::TransparencyDensity() {
    std::wstring val = shell::Setting(L"transparency_density", L"55");
    wchar_t* end = nullptr;
    long pct = std::wcstol(val.c_str(), &end, 10);
    if (val.empty() || (end && *end)) pct = 55;
    return std::clamp(static_cast<int>(pct), 0, 100);
}
void quick::SetTransparencyDensity(int density) {
    Set(L"transparency_density", std::to_wstring(std::clamp(density, 0, 100)).c_str());
    ilha::Reload();
}
bool quick::ClickThrough() {
    return shell::Setting(L"click_through", L"0") == L"1";
}
void quick::SetClickThrough(bool on) {
    Set(L"click_through", on ? L"1" : L"0");
    ilha::Reload();
}
std::wstring quick::SearchBrowser() { return shell::Setting(L"search_browser", L""); }
std::wstring quick::SearchBrowserName() { return shell::Setting(L"search_browser_name", L""); }
void quick::SetSearchBrowser(const std::wstring& exePath, const std::wstring& name) {
    Set(L"search_browser", exePath.c_str());
    Set(L"search_browser_name", name.c_str());
}
std::wstring quick::SearchFallback() { return shell::Setting(L"search_web_fallback", L"g"); }
void quick::SetSearchFallback(const std::wstring& key) { Set(L"search_web_fallback", key.c_str()); }

void Log(const wchar_t* format, ...) {
    wchar_t text[1024];
    va_list args;
    va_start(args, format);
    _vsnwprintf_s(text, _countof(text), _TRUNCATE, format, args);
    va_end(args);
    OutputDebugStringW(text);
    OutputDebugStringW(L"\n");
}

std::wstring shell::Setting(const wchar_t* key, const wchar_t* fallback) {
    wchar_t value[512];
    GetPrivateProfileStringW(L"Notch", key, wcscmp(key, L"ilha") == 0 ? L"1" : fallback, value,
                            _countof(value), config.c_str());
    return value;
}

bool shell::Nossa(HWND window) {
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    return process == GetCurrentProcessId();
}

void shell::OpenSettings(const std::wstring& page) {
    if (page == L"som") ShellExecuteW(nullptr, L"open", L"ms-settings:sound", nullptr, nullptr, SW_SHOWNORMAL);
    else ShowMenu(host);
}

void shell::Sound(const wchar_t*) {
    PlaySoundW(L"SystemNotification", nullptr, SND_ALIAS | SND_ASYNC | SND_NODEFAULT);
}

const backdrop::Style& backdrop::Current() {
    static backdrop::Style style{};
    style.liquid = shell::Setting(L"liquid_glass", L"0") == L"1";
    style.golden = style.liquid && shell::Setting(L"golden_gate", L"0") == L"1";
    style.leopard = !style.liquid && shell::Setting(L"leopard", L"0") == L"1";
    return style;
}

float backdrop::AdjustAlpha(float alpha) { return alpha; }
HWND menubar::Hwnd() { return nullptr; }
bool menubar::SoundIcon(RECT*) { return false; }
void som::Toggle(RECT) { shell::OpenSettings(L"som"); }

int menubar::HeightOn(HMONITOR monitor) {
    UINT x = 96, y = 96;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &x, &y))) x = GetDpiForSystem();
    float height = liquid::On() ? 30.f : liquid::Leopard() ? 22.f : 26.f;
    return static_cast<int>(std::lround(height * x / 96.f));
}

bool mesa::IsDeskClass(const wchar_t* name) {
    return wcscmp(name, L"Progman") == 0 || wcscmp(name, L"WorkerW") == 0;
}

void shell::ActivateMediaSource(const std::wstring& id) {
    struct FindPlayer { const std::wstring& id; HWND window = nullptr; };
    FindPlayer player{id};
    if (id.find(L'!') == std::wstring::npos) {
        EnumWindows([](HWND window, LPARAM data) -> BOOL {
            if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER)) return TRUE;
            auto& player = *reinterpret_cast<FindPlayer*>(data);
            DWORD pid = 0;
            GetWindowThreadProcessId(window, &pid);
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            if (!process) return TRUE;
            wchar_t path[1024];
            DWORD length = _countof(path);
            bool found = QueryFullProcessImageNameW(process, 0, path, &length) &&
                _wcsicmp(wcsrchr(path, L'\\') ? wcsrchr(path, L'\\') + 1 : path, player.id.c_str()) == 0;
            CloseHandle(process);
            if (found) player.window = window;
            return !found;
        }, reinterpret_cast<LPARAM>(&player));
    }
    if (player.window) {
        if (IsIconic(player.window)) shell::Restaurar(player.window);
        SetForegroundWindow(player.window);
    } else {
        OpenApp(id);
    }
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    HANDLE single = CreateMutexW(nullptr, FALSE, L"Local\\StandaloneWacOSNotch");
    DWORD mutexError = GetLastError();
    if (!single || mutexError == ERROR_ALREADY_EXISTS) {
        if (single) CloseHandle(single);
        return 0;
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if (FAILED(OleInitialize(nullptr))) return 1;

    PWSTR data = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &data))) return 1;
    std::wstring folder = std::wstring(data) + L"\\StandaloneWacOSNotch";
    CoTaskMemFree(data);
    CreateDirectoryW(folder.c_str(), nullptr);
    config = folder + L"\\settings.ini";
    wchar_t executable[32768];
    DWORD n = GetModuleFileNameW(nullptr, executable, _countof(executable));
    if (n && n < _countof(executable)) {
        shell::dir.assign(executable, n);
        shell::dir.resize(shell::dir.find_last_of(L'\\'));
    }
    wchar_t localSymbols[32768];
    DWORD symbolLength = GetEnvironmentVariableW(L"WACOS_NOTCH_SYMBOLS", localSymbols, _countof(localSymbols));
    if (symbolLength && symbolLength < _countof(localSymbols)) simbolo::Dir() = localSymbols;
    idioma::Set(shell::Setting(L"idioma", L"en") != L"pt");
    BOOL animate = TRUE;
    if (SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animate, 0)) anim::reduceMotion = !animate;

    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.lpfnWndProc = HostProc;
    cls.lpszClassName = L"StandaloneWacOSNotchHost";
    if (!RegisterClassW(&cls)) return 1;
    host = CreateWindowExW(WS_EX_TOOLWINDOW, cls.lpszClassName, L"WacOS Notch",
                           WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, nullptr);
    if (!host || !ui::Init() || !ilha::Create(instance)) {
        MessageBoxW(nullptr, L"Could not initialize the notch window.", L"WacOS Notch", MB_OK | MB_ICONERROR);
        return 1;
    }
    visibilityHotkeyRegistered = RegisterHotKey(host, ToggleVisibilityHotkey, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, 'N') != FALSE;
    if (!visibilityHotkeyRegistered) Log(L"Could not register Ctrl+Alt+N (%lu)", GetLastError());
    {
        auto modStr = shell::Setting(L"search_hotkey_mod", L"");
        auto vkStr = shell::Setting(L"search_hotkey_vk", L"");
        if (!modStr.empty() && !vkStr.empty()) {
            UINT m = static_cast<UINT>(std::wcstoul(modStr.c_str(), nullptr, 10));
            UINT k = static_cast<UINT>(std::wcstoul(vkStr.c_str(), nullptr, 10));
            if (m && k) { searchHotkeyMod = m; searchHotkeyVk = k; }
        }
        searchHotkeyRegistered = RegisterHotKey(host, SearchHotkeyId, searchHotkeyMod | MOD_NOREPEAT, searchHotkeyVk) != FALSE;
        if (!searchHotkeyRegistered && modStr.empty() && vkStr.empty()) {
            // Alt+Space can be claimed by PowerToys Run; fall back to Ctrl+Alt+Space on first run.
            if (RegisterHotKey(host, SearchHotkeyId, MOD_CONTROL | MOD_ALT | MOD_NOREPEAT, VK_SPACE)) {
                searchHotkeyMod = MOD_CONTROL | MOD_ALT;
                searchHotkeyVk = VK_SPACE;
                searchHotkeyRegistered = true;
            }
        }
        if (!searchHotkeyRegistered) Log(L"Could not register search hotkey (%lu)", GetLastError());
        quick::WarmSearchCache();
    }
    UpdateTrayIcon(NIM_ADD);
    WTSRegisterSessionNotification(host, NOTIFY_FOR_THIS_SESSION);
    keyboard = SetWindowsHookExW(WH_KEYBOARD_LL, CapsHook, instance, 0);
    CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(audio.put()));
    if (audio) {
        audioEvents = winrt::make_self<AudioEvents>(host);
        watchDevices = SUCCEEDED(audio->RegisterEndpointNotificationCallback(audioEvents.as<IMMNotificationClient>().get()));
        BindAudio();
    }
    SetTimer(host, 1, 300, nullptr);
    WatchNotifications(host);

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (quick::Translate(message)) continue;
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    if (keyboard) UnhookWindowsHookEx(keyboard);
    // Worker threads in the original notch are process-lifetime. End them before CRT teardown.
    ExitProcess(static_cast<UINT>(message.wParam));
}
