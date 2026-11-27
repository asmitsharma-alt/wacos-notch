#define NOMINMAX
#include "quick_controls.h"
#include "quick_apps.h"
#include "quick_devices.h"
#include "quick_search.h"
#include "shell/shell.h"
#include "comum/vidro.h"
#include <commdlg.h>

#include <commctrl.h>
#include <d2d1.h>
#include <dwrite.h>
#include <uxtheme.h>
#include <windowsx.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <functional>
#include <future>
#include <malloc.h>
#include <memory>
#include <set>
#include <thread>

namespace quick {
namespace {
using namespace std::chrono_literals;
using namespace winrt::Windows::Devices::Radios;

constexpr wchar_t ClassName[] = L"WacOSNotchQuickControls";
constexpr COLORREF Foreground = RGB(255, 255, 255);
constexpr COLORREF Secondary = RGB(161, 161, 161);
constexpr UINT_PTR UpdateTimer = 1;
constexpr UINT_PTR SearchTimer = 2;
constexpr UINT TaskDoneMsg = WM_APP + 1;
enum class Page { Overview, Wifi, Bluetooth, Sound, Display, Notch, Apps, Search, SearchSettings };
enum class AppFilter { All, Open, Background };
enum Control {
    Back = 100, WifiTab, BluetoothTab, SoundTab, DisplayTab, NotchTab, AppsTab, SearchTab, Timer, Shelf,
    Prev, Play, Next, Lyrics, RadioToggle, Refresh, Devices, Primary, Settings,
    Password, Remember, Submit, Cancel, Level, Mute, Themes, AutoHide,
    StyleNotch, StylePill, StyleActivity, FilterAll, FilterOpen, FilterBg, KillSafe,
    SearchSettingsBtn, SearchBox, SearchBrowserBtn, HotkeyPreset1, HotkeyPreset2, HotkeyCapture,
    BrowseBrowser, FallbackEngine, OpenTerminal, HotspotToggle,
    StatusText = 200, PercentText = 201
};

struct Secret {
    std::wstring value;
    ~Secret() { ClearSecret(value); }
};
using Completion = std::function<void()>;

struct ListRow {
    std::wstring title, detail;
    wchar_t glyph = 0;
    bool active = false;
    bool secured = false;
};

struct Canvas {
    HDC mem{};
    HBITMAP dib{};
    int w = 0, h = 0;
    winrt::com_ptr<ID2D1Factory> factory;
    winrt::com_ptr<ID2D1DCRenderTarget> rt;
    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    winrt::com_ptr<IDWriteTextFormat> tfBody, tfChip, tfSupport, tfIcon;
};

struct Panel {
    HWND window{}, title{}, summary{}, status{}, percent{};
    HFONT font{}, heading{}, support{}, icons{};
    HBRUSH background{}, fieldBrush{}, listBrush{};
    COLORREF surface = RGB(0, 0, 0);
    Theme theme = Theme::Sequoia;
    int activeStyle = StyleNotch;
    int hoverRow = -1;
    int panelW = PanelWidth, panelH = PanelHeight;
    int searchLayoutW = 0, searchLayoutH = 0;
    UINT dpi = 96;
    Page page = Page::Overview;
    AppFilter appFilter = AppFilter::All;
    bool active = false, refresh = false, promptVisible = false;
    bool remember = false, modalOpen = false, clipped = false;
    bool wifiFollowUpScan = false, confirmKillSafe = false;
    bool radioTarget = false, requestedSearch = false, focusSearchPending = false;
    bool searchDirectMode = false, capturingHotkey = false;
    BYTE alpha = 255;
    RadioState radio = RadioState::Unknown;
    std::optional<Network> network;
    std::shared_ptr<PairPrompt> pairing;
    std::shared_ptr<std::atomic_bool> cancel;
    std::future<Completion> task;
    winrt::Windows::Foundation::IAsyncOperation<RadioAccessStatus> radioAccess{nullptr};
    WifiList wifi;
    std::vector<Device> bluetooth;
    std::vector<AudioOutput> outputs;
    std::vector<RunningApp> apps, filteredApps;
    std::vector<SearchItem> searchItems, fileItems;
    std::vector<BrowserOption> browsers;
    std::vector<ListRow> listRows;
    std::wstring emptyText, lastOutputName, searchQuery, lastFilesQuery;
    ULONGLONG searchDirtyAt = 0;
    ULONGLONG statusHoldUntil = 0;
    HotspotInfo hotspot;
    std::optional<int> brightness, pendingBrightness;
    ULONGLONG lastBrightnessSend = 0;
    Audio audio;
    std::vector<HWND> controls;
    Canvas canvas;
};
Panel panel;

int Px(int pt) { return MulDiv(pt, panel.dpi, 96); }
float Dip(int px) { return px * 96.f / panel.dpi; }
bool Leopard() { return panel.theme == Theme::Leopard; }
bool Glassy() { return panel.theme == Theme::Tahoe || panel.theme == Theme::Golden; }
HWND Item(Control id) { return GetDlgItem(panel.window, id); }
void Write(HWND window, const std::wstring& text) {
    if (!window) return;
    wchar_t previous[512]{};
    GetWindowTextW(window, previous, static_cast<int>(std::size(previous)));
    if (text != previous) SetWindowTextW(window, text.c_str());
}
void Status(const std::wstring& text) { Write(panel.status, text); }
void StatusHold(const std::wstring& text, DWORD ms = 3500) {
    panel.statusHoldUntil = ms ? GetTickCount64() + ms : 0;
    Status(text);
}
void Enable(Control id, bool enabled) { if (HWND window = Item(id)) EnableWindow(window, enabled); }
bool Busy() { return panel.task.valid() || panel.radioAccess; }

void SetSliderPosition(int value) {
    HWND slider = Item(Level);
    if (!slider || SendMessageW(slider, TBM_GETPOS, 0, 0) == value) return;
    SendMessageW(slider, TBM_SETPOS, TRUE, value);
    InvalidateRect(slider, nullptr, FALSE);
}

bool HighContrast() {
    HIGHCONTRASTW high{ sizeof(high) };
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(high), &high, 0) &&
        (high.dwFlags & HCF_HIGHCONTRASTON);
}

COLORREF ChipFill(int percent) {
    auto blend = [percent](BYTE channel) { return channel + (255 - channel) * percent / 100; };
    return RGB(blend(GetRValue(panel.surface)), blend(GetGValue(panel.surface)), blend(GetBValue(panel.surface)));
}

D2D1_COLOR_F D2DColor(COLORREF color, float alpha = 1.f) {
    return D2D1::ColorF(GetRValue(color) / 255.f, GetGValue(color) / 255.f, GetBValue(color) / 255.f, alpha);
}

float ChipRadius(float heightDip) {
    if (Leopard()) return 5.f;
    if (Glassy()) return heightDip / 2.f;
    return 9.f;
}

void ReleaseSurface() {
    panel.canvas.brush = nullptr;
    panel.canvas.rt = nullptr;
    if (panel.canvas.dib) { DeleteObject(panel.canvas.dib); panel.canvas.dib = nullptr; }
    if (panel.canvas.mem) { DeleteDC(panel.canvas.mem); panel.canvas.mem = nullptr; }
    panel.canvas.w = panel.canvas.h = 0;
}

void ReleaseCanvas() {
    ReleaseSurface();
    panel.canvas.tfBody = nullptr;
    panel.canvas.tfChip = nullptr;
    panel.canvas.tfSupport = nullptr;
    panel.canvas.tfIcon = nullptr;
    panel.canvas.factory = nullptr;
}

ID2D1DCRenderTarget* BeginCanvas(int width, int height, COLORREF clearColor) {
    if (width <= 0 || height <= 0) return nullptr;
    auto& c = panel.canvas;
    if (!c.factory && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, c.factory.put()))) return nullptr;
    if (!c.mem) c.mem = CreateCompatibleDC(nullptr);
    if (!c.mem) return nullptr;
    if (width > c.w || height > c.h) {
        if (c.dib) { DeleteObject(c.dib); c.dib = nullptr; }
        c.w = std::max(width, c.w);
        c.h = std::max(height, c.h);
        BITMAPINFO bi{};
        bi.bmiHeader = { sizeof(BITMAPINFOHEADER), c.w, -c.h, 1, 32, BI_RGB };
        void* bits = nullptr;
        c.dib = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (!c.dib) { c.w = c.h = 0; return nullptr; }
        SelectObject(c.mem, c.dib);
    }
    if (!c.rt) {
        auto props = D2D1::RenderTargetProperties(
            D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            static_cast<float>(panel.dpi), static_cast<float>(panel.dpi));
        if (FAILED(c.factory->CreateDCRenderTarget(&props, c.rt.put()))) return nullptr;
        c.rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        c.brush = nullptr;
    }
    if (!c.brush && FAILED(c.rt->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), c.brush.put()))) return nullptr;
    RECT bind{ 0, 0, width, height };
    if (FAILED(c.rt->BindDC(c.mem, &bind))) return nullptr;
    c.rt->SetDpi(static_cast<float>(panel.dpi), static_cast<float>(panel.dpi));
    c.rt->SetTransform(D2D1::Matrix3x2F::Identity());
    c.rt->BeginDraw();
    c.rt->Clear(D2DColor(clearColor));
    return c.rt.get();
}

void EndCanvas(HDC target, int x, int y, int width, int height) {
    auto& c = panel.canvas;
    HRESULT hr = c.rt->EndDraw();
    if (hr == D2DERR_RECREATE_TARGET) {
        c.brush = nullptr;
        c.rt = nullptr;
        return;
    }
    if (SUCCEEDED(hr)) BitBlt(target, x, y, width, height, c.mem, 0, 0, SRCCOPY);
}

void DrawD2DText(ID2D1DCRenderTarget* rt, ID2D1SolidColorBrush* br, IDWriteTextFormat* tf,
                 const std::wstring& text, D2D1_RECT_F rect, D2D1_COLOR_F color) {
    if (!tf || text.empty()) return;
    br->SetColor(color);
    rt->DrawText(text.c_str(), static_cast<UINT32>(text.size()), tf, rect, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void DrawChip(ID2D1DCRenderTarget* rt, ID2D1SolidColorBrush* br, D2D1_RECT_F r, float rad, int level, bool selected) {
    auto rr = D2D1::RoundedRect(r, rad, rad);
    if (Leopard()) {
        if (selected) {
            br->SetColor(D2D1::ColorF(0.16f, 0.42f, 0.92f, 1));
            rt->FillRoundedRectangle(rr, br);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.30f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(r.left + 1, r.top + 1, r.right - 1, (r.top + r.bottom) / 2),
                std::max(0.f, rad - 1), std::max(0.f, rad - 1)), br);
            br->SetColor(D2D1::ColorF(0, 0, 0, 0.50f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), rad, rad), br, 0.75f);
            return;
        }
        const float alpha = level >= 2 ? 0.22f : level == 1 ? 0.15f : 0.09f;
        br->SetColor(D2D1::ColorF(1, 1, 1, alpha));
        rt->FillRoundedRectangle(rr, br);
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.10f));
        rt->FillRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(r.left + 1, r.top + 1, r.right - 1, (r.top + r.bottom) / 2),
            std::max(0.f, rad - 1), std::max(0.f, rad - 1)), br);
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.28f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), rad, rad), br, 1.f);
        return;
    }
    const float alpha = level >= 2 ? 0.22f : (level == 1 || selected) ? 0.15f : 0.09f;
    br->SetColor(D2D1::ColorF(1, 1, 1, alpha));
    rt->FillRoundedRectangle(rr, br);
    if (Glassy()) {
        const float strength = panel.theme == Theme::Golden ? 0.9f : 0.6f;
        vidro::Borda(rt, r, rad, 1.f, true, strength, true, (level >= 1 || selected) ? 1.f : 0.f);
        if (selected) {
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.24f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f),
                std::max(0.f, rad - 0.5f), std::max(0.f, rad - 0.5f)), br, 1.f);
        }
    } else if (selected) {
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.28f));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f),
            std::max(0.f, rad - 0.5f), std::max(0.f, rad - 0.5f)), br, 1.f);
    }
}

wchar_t ButtonGlyph(UINT id) {
    switch (id) {
    case WifiTab: return 0xE701;
    case BluetoothTab: return 0xE702;
    case SoundTab: return 0xE767;
    case DisplayTab: return 0xE706;
    case NotchTab: return 0xE9E9;
    case AppsTab: return 0xE71D;
    case SearchTab: return 0xE721;
    case SearchSettingsBtn: return 0xE713;
    case Timer: return 0xE916;
    case Shelf: return 0xE7B8;
    case KillSafe: return 0xE7E8;
    case OpenTerminal: return 0xE756;
    case HotspotToggle: return 0xE704;
    default: return L'\0';
    }
}

void ChangeLevel(WPARAM w, HWND slider);

LRESULT CALLBACK HoverButton(HWND button, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (message == WM_MOUSEMOVE) {
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE | TME_QUERY, button, 0 };
        if (TrackMouseEvent(&track) && !(track.dwFlags & TME_LEAVE)) {
            track.dwFlags = TME_LEAVE;
            TrackMouseEvent(&track);
            InvalidateRect(button, nullptr, FALSE);
        }
    } else if (message == WM_MOUSELEAVE || message == WM_CAPTURECHANGED) {
        InvalidateRect(button, nullptr, FALSE);
    } else if (button == Item(Remember)) {
        if (message == BM_GETCHECK) return panel.remember ? BST_CHECKED : BST_UNCHECKED;
        if (message == BM_SETCHECK) {
            panel.remember = w == BST_CHECKED;
            InvalidateRect(button, nullptr, FALSE);
            return 0;
        }
    }
    return DefSubclassProc(button, message, w, l);
}

void InvalidateListRow(HWND list, int row) {
    if (row < 0) return;
    RECT rect{};
    if (SendMessageW(list, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&rect)) != LB_ERR)
        InvalidateRect(list, &rect, FALSE);
}

LRESULT CALLBACK ListProc(HWND list, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (message == WM_MOUSEMOVE) {
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE | TME_QUERY, list, 0 };
        if (TrackMouseEvent(&track) && !(track.dwFlags & TME_LEAVE)) {
            track.dwFlags = TME_LEAVE;
            TrackMouseEvent(&track);
        }
        const LRESULT hit = SendMessageW(list, LB_ITEMFROMPOINT, 0, l);
        const int next = HIWORD(hit) == 0 ? static_cast<int>(LOWORD(hit)) : -1;
        if (next != panel.hoverRow) {
            const int prev = panel.hoverRow;
            panel.hoverRow = next;
            InvalidateListRow(list, prev);
            InvalidateListRow(list, next);
        }
    } else if (message == WM_MOUSELEAVE) {
        if (panel.hoverRow >= 0) {
            const int prev = panel.hoverRow;
            panel.hoverRow = -1;
            InvalidateListRow(list, prev);
        }
    } else if (message == WM_PAINT && !HighContrast() &&
               SendMessageW(list, LB_GETCOUNT, 0, 0) == 0 && !panel.emptyText.empty()) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(list, &ps);
        RECT client{};
        GetClientRect(list, &client);
        const int widthPx = client.right - client.left;
        const int heightPx = client.bottom - client.top;
        if (auto* rt = BeginCanvas(widthPx, heightPx, ChipFill(5))) {
            auto* br = panel.canvas.brush.get();
            if (panel.canvas.tfSupport) {
                panel.canvas.tfSupport->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                DrawD2DText(rt, br, panel.canvas.tfSupport.get(), panel.emptyText,
                            D2D1::RectF(8.f, 0.f, Dip(widthPx) - 8.f, Dip(heightPx)), D2DColor(Secondary));
                panel.canvas.tfSupport->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
            }
            EndCanvas(dc, 0, 0, widthPx, heightPx);
        } else {
            FillRect(dc, &client, panel.listBrush ? panel.listBrush : panel.background);
        }
        EndPaint(list, &ps);
        return 0;
    }
    return DefSubclassProc(list, message, w, l);
}

int SliderValueFromX(HWND slider, int xClient) {
    RECT track{};
    SendMessageW(slider, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&track));
    const int span = std::max<int>(1, track.right - track.left);
    return std::clamp(MulDiv(xClient - track.left, 100, span), 0, 100);
}

LRESULT CALLBACK SliderProc(HWND slider, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (message == WM_LBUTTONDOWN && IsWindowEnabled(slider)) {
        SetFocus(slider);
        SetCapture(slider);
        const int value = SliderValueFromX(slider, GET_X_LPARAM(l));
        SendMessageW(slider, TBM_SETPOS, TRUE, value);
        InvalidateRect(slider, nullptr, FALSE);
        ChangeLevel(MAKELONG(TB_THUMBTRACK, value), slider);
        return 0;
    }
    if (message == WM_MOUSEMOVE && GetCapture() == slider) {
        const int value = SliderValueFromX(slider, GET_X_LPARAM(l));
        if (SendMessageW(slider, TBM_GETPOS, 0, 0) != value) {
            SendMessageW(slider, TBM_SETPOS, TRUE, value);
            InvalidateRect(slider, nullptr, FALSE);
            ChangeLevel(MAKELONG(TB_THUMBTRACK, value), slider);
        }
        return 0;
    }
    if (message == WM_LBUTTONUP && GetCapture() == slider) {
        const int value = SliderValueFromX(slider, GET_X_LPARAM(l));
        SendMessageW(slider, TBM_SETPOS, TRUE, value);
        ReleaseCapture();
        InvalidateRect(slider, nullptr, FALSE);
        ChangeLevel(MAKELONG(TB_THUMBPOSITION, value), slider);
        return 0;
    }
    if (message == WM_CAPTURECHANGED) {
        InvalidateRect(slider, nullptr, FALSE);
    }
    return DefSubclassProc(slider, message, w, l);
}

LRESULT CALLBACK SearchEditProc(HWND edit, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (message == WM_KEYDOWN && (w == VK_UP || w == VK_DOWN)) {
        if (HWND list = GetDlgItem(GetParent(edit), Devices)) {
            const LRESULT count = SendMessageW(list, LB_GETCOUNT, 0, 0);
            if (count > 0) {
                LRESULT cur = SendMessageW(list, LB_GETCURSEL, 0, 0);
                if (cur < 0) cur = 0;
                else if (w == VK_UP) cur = std::max<LRESULT>(0, cur - 1);
                else cur = std::min<LRESULT>(count - 1, cur + 1);
                SendMessageW(list, LB_SETCURSEL, cur, 0);
                PostMessageW(GetParent(edit), WM_COMMAND, MAKEWPARAM(Devices, LBN_SELCHANGE), reinterpret_cast<LPARAM>(list));
            }
        }
        return 0;
    }
    return DefSubclassProc(edit, message, w, l);
}

HWND Add(const wchar_t* type, const wchar_t* text, DWORD style, int id, int x, int y, int w, int h) {
    HWND child = CreateWindowExW(0, type, text, WS_CHILD | WS_VISIBLE | style,
        Px(x), Px(y), Px(w), Px(h), panel.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
        GetModuleHandleW(nullptr), nullptr);
    if (child) {
        SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(panel.font), FALSE);
        panel.controls.push_back(child);
    }
    return child;
}

void Button(Control id, const wchar_t* text, int x, int y, int w, int h = 28) {
    if (HWND button = Add(WC_BUTTONW, text, WS_TABSTOP | BS_OWNERDRAW, id, x, y, w, h))
        SetWindowSubclass(button, HoverButton, 1, 0);
}

void CancelJob() {
    if (panel.cancel) *panel.cancel = true;
    if (panel.radioAccess) {
        try { panel.radioAccess.Cancel(); } catch (...) {}
        panel.radioAccess = nullptr;
    }
    panel.pairing.reset();
    panel.pendingBrightness.reset();
}

template<class Work>
bool Start(Work work) {
    if (Busy()) return false;
    panel.cancel = std::make_shared<std::atomic_bool>(false);
    HWND notify = panel.window;
    std::packaged_task<Completion()> task([work = std::move(work), cancel = panel.cancel, notify]() mutable -> Completion {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            struct Apartment { ~Apartment() { winrt::uninit_apartment(); } } apartment;
            auto done = work(cancel);
            if (notify) PostMessageW(notify, TaskDoneMsg, 0, 0);
            return done;
        } catch (...) {
            if (notify) PostMessageW(notify, TaskDoneMsg, 0, 0);
            return [] { Status(L"Windows could not complete the request. Try again or open Settings."); };
        }
    });
    panel.task = task.get_future();
    std::thread(std::move(task)).detach();
    return true;
}

void OpenSettings(const wchar_t* uri) {
    ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
}

void UpdateSelection() {
    if (panel.page == Page::Sound) return;
    auto index = SendMessageW(Item(Devices), LB_GETCURSEL, 0, 0);
    bool available = index >= 0 && !Busy();
    if (panel.page == Page::Apps) {
        Enable(Refresh, !Busy());
        std::wstring label = L"End task";
        if (index >= 0 && static_cast<size_t>(index) < panel.filteredApps.size()) {
            const auto& app = panel.filteredApps[index];
            if (!app.killable) label = L"Admin only";
            available &= app.killable;
        }
        Write(Item(Primary), label);
        Enable(Primary, available);
        return;
    }
    if (panel.page == Page::Search) {
        std::wstring label = L"Open";
        bool has = index >= 0 && static_cast<size_t>(index) < panel.searchItems.size();
        bool canTerminal = false;
        if (has) {
            if (panel.searchItems[index].kind == SearchKind::Math) label = L"Copy";
            canTerminal = !FolderForSearchItem(panel.searchItems[index]).empty();
        }
        Write(Item(Primary), label);
        Enable(Primary, has);
        Enable(OpenTerminal, canTerminal);
        Status(canTerminal
            ? L"Enter: Open  ·  Ctrl+T: Open folder in Terminal"
            : L"Try 'scoopcast yt', 'question gpt', 'explain opus', or folder name.");
        return;
    }
    if (panel.page == Page::SearchSettings) {
        Enable(Primary, index >= 0 && static_cast<size_t>(index) < panel.browsers.size());
        return;
    }
    std::wstring label = L"Connect";
    if (panel.page == Page::Wifi && panel.wifi.locationAccessDenied) {
        label = L"Location settings";
        available = !Busy();
    }
    if (panel.page == Page::Wifi && index >= 0 && static_cast<size_t>(index) < panel.wifi.rows.size()) {
        const auto& row = panel.wifi.rows[index];
        if (row.connected) label = L"Connected";
        else if ((!row.open && !row.personal && row.profile.empty()) || !row.connectable) label = L"Open Settings";
        available &= !row.connected;
    }
    if (panel.page == Page::Bluetooth) {
        label = L"Pair device";
        if (index >= 0 && static_cast<size_t>(index) < panel.bluetooth.size() &&
            panel.bluetooth[index].Pairing().IsPaired()) {
            label = L"Paired";
            available = false;
        }
    }
    Write(Item(Primary), label);
    Enable(Primary, available);
}

void UpdateRadio() {
    if (panel.page != Page::Wifi && panel.page != Page::Bluetooth) return;
    const wchar_t* name = panel.page == Page::Wifi ? L"Wi-Fi" : L"Bluetooth";
    const bool on = panel.radio == RadioState::On;
    Write(Item(RadioToggle), std::wstring(name) + (on ? L" on" : panel.radio == RadioState::Off ? L" off" : L""));
    Enable(RadioToggle, !Busy() && (on || panel.radio == RadioState::Off));
    Enable(Refresh, !Busy());
}

void UpdateHotspotButton() {
    HWND btn = Item(HotspotToggle);
    if (!btn || (panel.page != Page::Overview && panel.page != Page::Wifi)) return;
    const wchar_t* label = L"Hotspot";
    switch (panel.hotspot.state) {
    case HotspotState::On: label = L"Hotspot on"; break;
    case HotspotState::Off: label = L"Hotspot off"; break;
    case HotspotState::Busy: label = L"Hotspot…"; break;
    default: break;
    }
    Write(btn, label);
    Enable(HotspotToggle, !Busy() && panel.hotspot.state != HotspotState::Busy);
    InvalidateRect(btn, nullptr, FALSE);
}

void PopulateOutputs() {
    HWND list = Item(Devices);
    if (!list || panel.page != Page::Sound) return;
    panel.outputs = AudioOutputs();
    panel.listRows.clear();
    panel.hoverRow = -1;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int activeIndex = -1;
    for (size_t i = 0; i < panel.outputs.size(); ++i) {
        const auto& out = panel.outputs[i];
        if (out.active && activeIndex < 0) activeIndex = static_cast<int>(i);
        panel.listRows.push_back({ out.name, out.active ? L"Active" : L"", 0xE7F5, out.active, false });
        const std::wstring text = out.name + (out.active ? L"  ·  Active" : L"");
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
    }
    panel.emptyText = L"No audio output devices found.";
    if (activeIndex >= 0) SendMessageW(list, LB_SETCURSEL, activeIndex, 0);
    InvalidateRect(list, nullptr, FALSE);
}

void Populate() {
    HWND list = Item(Devices);
    if (!list) return;
    const auto prevIndex = SendMessageW(list, LB_GETCURSEL, 0, 0);
    std::wstring prevWifiName;
    std::wstring prevBtId;
    if (panel.page == Page::Wifi && prevIndex >= 0 && static_cast<size_t>(prevIndex) < panel.wifi.rows.size())
        prevWifiName = panel.wifi.rows[prevIndex].name;
    if (panel.page == Page::Bluetooth && prevIndex >= 0 && static_cast<size_t>(prevIndex) < panel.bluetooth.size())
        prevBtId = panel.bluetooth[prevIndex].Id().c_str();

    panel.listRows.clear();
    panel.hoverRow = -1;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int restoreIndex = -1;
    if (panel.page == Page::Wifi) {
        std::wstring current = L"Not connected";
        for (size_t i = 0; i < panel.wifi.rows.size(); ++i) {
            const auto& row = panel.wifi.rows[i];
            if (!prevWifiName.empty() && row.name == prevWifiName) restoreIndex = static_cast<int>(i);
            std::wstring detail;
            if (row.connected) {
                detail = L"Connected";
                if (current == L"Not connected") current = row.name + L"  ·  Connected";
            } else if (!row.profile.empty()) {
                detail = L"Saved";
            }
            if (!detail.empty()) detail += L" · ";
            detail += std::to_wstring(row.signal) + L"%";
            panel.listRows.push_back({ row.name, detail, 0xE701, row.connected, !row.open });

            std::wstring label = row.name + L"  ·  " + std::to_wstring(row.signal) + L"%";
            if (row.connected) label += L"  ·  Connected";
            else if (!row.profile.empty()) label += L"  ·  Saved";
            label += row.open ? L"  ·  Open" : L"  ·  Secured";
            SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        panel.emptyText = panel.wifi.locationAccessDenied ? L"Allow location access in Settings." :
            panel.radio == RadioState::Off ? L"Wi-Fi is off." : L"No nearby networks found.";
        Write(panel.summary, current);
    } else {
        unsigned paired = 0;
        for (size_t i = 0; i < panel.bluetooth.size(); ++i) {
            const auto& device = panel.bluetooth[i];
            if (!prevBtId.empty() && std::wstring_view(device.Id()) == prevBtId) restoreIndex = static_cast<int>(i);
            const bool isPaired = device.Pairing().IsPaired();
            paired += isPaired;
            auto properties = device.Properties();
            constexpr wchar_t connectedKey[] = L"System.Devices.Aep.IsConnected";
            const bool isConnected = properties.HasKey(connectedKey) &&
                winrt::unbox_value_or(properties.Lookup(connectedKey), false);
            const std::wstring state = isConnected ? L"Connected" : isPaired ? L"Paired" : L"";
            std::wstring name(device.Name());
            panel.listRows.push_back({ name, state, 0xE702, isConnected, false });
            if (!state.empty()) name += L"  ·  " + state;
            SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
        }
        panel.emptyText = panel.radio == RadioState::Off ? L"Bluetooth is off." : L"No Bluetooth devices found.";
        Write(panel.summary, paired ? std::to_wstring(paired) + L" paired" : L"Make your device discoverable to pair.");
    }
    if (restoreIndex >= 0) SendMessageW(list, LB_SETCURSEL, restoreIndex, 0);
    InvalidateRect(list, nullptr, FALSE);
    UpdateRadio();
    UpdateSelection();
}

void PopulateApps() {
    HWND list = Item(Devices);
    if (!list || panel.page != Page::Apps) return;
    const auto prevIndex = SendMessageW(list, LB_GETCURSEL, 0, 0);
    std::wstring prevKey;
    if (prevIndex >= 0 && static_cast<size_t>(prevIndex) < panel.filteredApps.size())
        prevKey = panel.filteredApps[prevIndex].key;

    panel.filteredApps.clear();
    panel.listRows.clear();
    panel.hoverRow = -1;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);

    int totalSafe = 0, restoreIndex = -1;
    size_t safeMb = 0;
    for (const auto& app : panel.apps) {
        if (app.safeToKill) {
            ++totalSafe;
            safeMb += app.memoryMb;
        }
        if (panel.appFilter == AppFilter::Open && !app.hasWindow) continue;
        if (panel.appFilter == AppFilter::Background && app.hasWindow) continue;
        if (!prevKey.empty() && app.key == prevKey)
            restoreIndex = static_cast<int>(panel.filteredApps.size());
        panel.filteredApps.push_back(app);

        const std::wstring mem = app.memoryMb ? std::to_wstring(app.memoryMb) + L" MB" : L"<1 MB";
        const std::wstring tag = app.safeToKill ? L"Safe" : app.killable ? L"Kept" : L"Admin";
        const std::wstring detail = tag + L" · " + mem;
        panel.listRows.push_back({ app.name, detail, static_cast<wchar_t>(app.hasWindow ? 0xE737 : 0xE950), app.safeToKill, !app.killable });
        const std::wstring label = app.name + L"  ·  " + detail;
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }

    panel.emptyText = panel.appFilter == AppFilter::Open ? L"No windowed apps running."
        : panel.appFilter == AppFilter::Background ? L"No user background apps running."
        : L"No user apps running.";
    Write(panel.summary, panel.apps.empty()
        ? L"No user apps running"
        : std::to_wstring(totalSafe) + L" safe (" + std::to_wstring(safeMb) + L" MB) · " +
          std::to_wstring(panel.apps.size()) + L" apps");
    Write(Item(KillSafe), totalSafe ? L"End safe (" + std::to_wstring(totalSafe) + L")" : L"End safe");
    Enable(KillSafe, !Busy() && totalSafe > 0 && !panel.promptVisible);
    if (restoreIndex >= 0) SendMessageW(list, LB_SETCURSEL, restoreIndex, 0);
    else if (!panel.filteredApps.empty()) SendMessageW(list, LB_SETCURSEL, 0, 0);
    InvalidateRect(list, nullptr, FALSE);
    UpdateSelection();
}

void RefreshApps(std::wstring after = {}) {
    if (Busy()) { panel.refresh = true; return; }
    if (panel.apps.empty()) {
        panel.emptyText = L"Scanning running apps…";
        if (HWND list = Item(Devices)) InvalidateRect(list, nullptr, FALSE);
    }
    Status(after.empty() ? L"Checking running apps…" : after);
    if (Start([after = std::move(after)](const auto&) -> Completion {
        auto apps = ListApps();
        return [apps = std::move(apps), after]() mutable {
            panel.apps = std::move(apps);
            if (panel.page == Page::Apps) {
                PopulateApps();
                Status(!after.empty() ? after :
                    panel.apps.empty() ? L"No user apps running." : L"Select an app to end, or End safe.");
            }
        };
    })) {
        UpdateSelection();
        Enable(KillSafe, false);
    }
}

void SetupPage(Page page);

void LayoutSearchControls() {
    if (panel.page != Page::Search) return;
    const int rows = std::clamp(static_cast<int>(panel.searchItems.size()), 1, 7);
    const int listH = rows * 28;
    const int W = SearchWidth;
    const int btnY = 89 + listH + 13;
    const int statusY = btnY + 34;
    const int H = statusY + 24;

    if (panel.searchLayoutW != W || panel.searchLayoutH != H) {
        auto move = [](HWND w, int x, int y, int cw, int ch) {
            if (w) SetWindowPos(w, nullptr, Px(x), Px(y), Px(cw), Px(ch), SWP_NOZORDER | SWP_NOACTIVATE);
        };
        move(panel.title, 88, 10, W - 100, 24);
        move(panel.summary, 12, 36, W - 24, 16);
        move(Item(SearchBox), 22, 58, W - 44, 18);
        move(Item(Devices), 16, 89, W - 32, listH);
        move(Item(Primary), 12, btnY, 78, 26);
        move(Item(OpenTerminal), 96, btnY, 96, 26);
        move(Item(SearchBrowserBtn), 198, btnY, W - 298, 26);
        move(Item(Settings), W - 94, btnY, 82, 26);
        move(panel.status, 12, statusY, W - 24, 18);
        panel.searchLayoutW = W;
        panel.searchLayoutH = H;
        if (panel.panelW != W || panel.panelH != H) {
            panel.panelW = W;
            panel.panelH = H;
            InvalidateRect(panel.window, nullptr, TRUE);
            if (panel.active) ilha::ResizeQuickControls();
        }
    }
}

void RefreshSearchList(bool resetSelection = false) {
    if (panel.page != Page::Search) return;
    HWND list = Item(Devices);
    if (!list) return;

    const auto prevSel = SendMessageW(list, LB_GETCURSEL, 0, 0);
    std::wstring prevKey;
    if (!resetSelection && prevSel >= 0 && static_cast<size_t>(prevSel) < panel.searchItems.size())
        prevKey = panel.searchItems[prevSel].title + L"|" + panel.searchItems[prevSel].target;

    const std::wstring browserLabel = ResolveBrowserLabel(SearchBrowser(), SearchBrowserName());
    auto items = QueryInstant(panel.searchQuery, SearchFallback(), browserLabel);

    if (!panel.lastFilesQuery.empty() && panel.lastFilesQuery == panel.searchQuery && !panel.fileItems.empty()) {
        auto lowerKey = [](const std::wstring& s) {
            std::wstring out = s;
            for (auto& ch : out) ch = static_cast<wchar_t>(std::towlower(ch));
            return out;
        };
        std::set<std::wstring> seen;
        for (const auto& it : items) seen.insert(lowerKey(it.target));
        for (const auto& fit : panel.fileItems) {
            if (seen.insert(lowerKey(fit.target)).second) items.push_back(fit);
        }
        std::sort(items.begin(), items.end(), [](const SearchItem& a, const SearchItem& b) {
            return a.score != b.score ? a.score > b.score : a.title < b.title;
        });
    }
    if (items.size() > 24) items.resize(24);

    panel.searchItems = std::move(items);
    panel.listRows.clear();
    panel.hoverRow = -1;
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int restoreIndex = -1;
    for (size_t i = 0; i < panel.searchItems.size(); ++i) {
        const auto& it = panel.searchItems[i];
        const std::wstring key = it.title + L"|" + it.target;
        if (!prevKey.empty() && key == prevKey) restoreIndex = static_cast<int>(i);
        panel.listRows.push_back({ it.title, it.subtitle, it.glyph, false, false });
        const std::wstring label = it.title + (it.subtitle.empty() ? L"" : L"  ·  " + it.subtitle);
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    panel.emptyText = panel.searchQuery.empty() ? L"Type to search…" : L"No matching apps, files, or settings.";
    if (restoreIndex >= 0) SendMessageW(list, LB_SETCURSEL, restoreIndex, 0);
    else if (!panel.searchItems.empty()) SendMessageW(list, LB_SETCURSEL, 0, 0);
    SendMessageW(list, WM_SETREDRAW, TRUE, 0);
    LayoutSearchControls();
    InvalidateRect(list, nullptr, FALSE);
    UpdateSelection();
}

void ScheduleFileSearch() {
    if (panel.page != Page::Search || Busy()) return;
    const std::wstring query = panel.searchQuery;
    panel.searchDirtyAt = 0;
    if (panel.window) KillTimer(panel.window, SearchTimer);
    if (query.size() < 2) {
        panel.fileItems.clear();
        panel.lastFilesQuery.clear();
        return;
    }
    Start([query](const auto& cancel) -> Completion {
        auto files = QueryFiles(query, *cancel);
        return [query, files = std::move(files)]() mutable {
            if (panel.page != Page::Search || panel.searchQuery != query) return;
            panel.lastFilesQuery = query;
            panel.fileItems = std::move(files);
            RefreshSearchList(false);
        };
    });
}

void UpdateSearchHeader() {
    const auto hk = SearchHotkey();
    const std::wstring browserLabel = ResolveBrowserLabel(SearchBrowser(), SearchBrowserName());
    Write(panel.summary, L"Shortcut: " + FormatHotkey(hk.modifiers, hk.vk) + L" · Web app: " + browserLabel);
    if (panel.page == Page::Search)
        Write(Item(SearchBrowserBtn), L"App: " + browserLabel);
}

void UpdateHotkeyButtons() {
    if (panel.page != Page::SearchSettings) return;
    const auto hk = SearchHotkey();
    const bool isPreset1 = hk.modifiers == MOD_ALT && hk.vk == VK_SPACE;
    const bool isPreset2 = hk.modifiers == (MOD_CONTROL | MOD_ALT) && hk.vk == VK_SPACE;
    Write(Item(HotkeyCapture), panel.capturingHotkey ? L"Press keys…"
        : (!isPreset1 && !isPreset2 ? FormatHotkey(hk.modifiers, hk.vk) : L"Custom…"));
    for (Control id : { HotkeyPreset1, HotkeyPreset2, HotkeyCapture })
        if (HWND btn = Item(id)) InvalidateRect(btn, nullptr, FALSE);
    UpdateSearchHeader();
}

void PopulateBrowsers() {
    HWND list = Item(Devices);
    if (!list || panel.page != Page::SearchSettings) return;
    panel.browsers = InstalledBrowsers(SearchBrowser(), SearchBrowserName());
    panel.listRows.clear();
    panel.hoverRow = -1;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int activeIdx = 0;
    for (size_t i = 0; i < panel.browsers.size(); ++i) {
        const auto& b = panel.browsers[i];
        if (b.selected) activeIdx = static_cast<int>(i);
        const std::wstring detail = b.selected ? L"Active" : b.path.empty() ? L"" : L"App";
        panel.listRows.push_back({ b.name, detail, static_cast<wchar_t>(b.path.empty() ? 0xE774 : 0xE71D), b.selected, false });
        const std::wstring label = b.name + (detail.empty() ? L"" : L"  ·  " + detail);
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    panel.emptyText = L"No browsers found.";
    SendMessageW(list, LB_SETCURSEL, activeIdx, 0);
    InvalidateRect(list, nullptr, FALSE);
    const std::wstring fb = SearchFallback();
    Write(Item(FallbackEngine), fb == L"yt" ? L"Web: YouTube" : fb == L"ddg" ? L"Web: DDG" : L"Web: Google");
    UpdateSearchHeader();
    UpdateSelection();
}

void BrowseCustomBrowser() {
    wchar_t file[1024]{};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = panel.window;
    ofn.lpstrFilter = L"Programs (*.exe)\0*.exe\0All files (*.*)\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = static_cast<DWORD>(std::size(file));
    ofn.lpstrTitle = L"Choose browser or app to open search links";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_HIDEREADONLY;
    panel.modalOpen = true;
    const bool picked = GetOpenFileNameW(&ofn) != FALSE;
    panel.modalOpen = false;
    if (!picked) return;
    const std::wstring path = file;
    const std::wstring name = ResolveBrowserLabel(path, {});
    SetSearchBrowser(path, name);
    PopulateBrowsers();
    Status(L"Web searches & links will open in " + name + L".");
}

void RunSearchActionTarget(const std::wstring& target) {
    if (target == L"notch:wifi") SetupPage(Page::Wifi);
    else if (target == L"notch:bluetooth") SetupPage(Page::Bluetooth);
    else if (target == L"notch:sound") SetupPage(Page::Sound);
    else if (target == L"notch:display") SetupPage(Page::Display);
    else if (target == L"notch:apps" || target == L"notch:endsafe") SetupPage(Page::Apps);
    else if (target == L"notch:searchsettings") SetupPage(Page::SearchSettings);
    else if (target == L"notch:notch") SetupPage(Page::Notch);
    else if (target == L"notch:timer") ilha::OpenQuickTimer();
    else if (target == L"notch:shelf") ilha::OpenQuickShelf();
}

void ExecuteSelectedSearch() {
    if (panel.page != Page::Search) return;
    const auto index = SendMessageW(Item(Devices), LB_GETCURSEL, 0, 0);
    if (index < 0 || static_cast<size_t>(index) >= panel.searchItems.size()) return;
    const auto item = panel.searchItems[index];
    if (item.kind == SearchKind::Action && item.target.starts_with(L"notch:")) {
        RunSearchActionTarget(item.target);
        return;
    }
    std::wstring err;
    if (!ExecuteSearchItem(item, SearchBrowser(), err)) {
        Status(err.empty() ? L"Could not open the selected item." : err);
        return;
    }
    if (item.kind == SearchKind::Math) {
        Status(L"Copied " + item.target + L" to clipboard.");
        return;
    }
    panel.searchDirectMode = false;
    ilha::DismissQuickControls();
}

void ExecuteSelectedTerminal() {
    if (panel.page != Page::Search) return;
    const auto index = SendMessageW(Item(Devices), LB_GETCURSEL, 0, 0);
    if (index < 0 || static_cast<size_t>(index) >= panel.searchItems.size()) return;
    const std::wstring folder = FolderForSearchItem(panel.searchItems[index]);
    if (folder.empty()) {
        Status(L"Select a folder or file to open in Terminal.");
        return;
    }
    std::wstring err;
    if (!OpenFolderInTerminal(folder, err)) {
        Status(err);
        return;
    }
    panel.searchDirectMode = false;
    ilha::DismissQuickControls();
}

void RefreshDevices(bool scan, std::wstring after = {}, bool quiet = false) {
    if (Busy()) { panel.refresh = true; return; }
    const Page page = panel.page;
    if (page == Page::Wifi || page == Page::Bluetooth) {
        if (!quiet) {
            panel.emptyText = page == Page::Wifi ? L"Looking for Wi-Fi networks…" : L"Looking for Bluetooth devices…";
            if (HWND list = Item(Devices)) InvalidateRect(list, nullptr, FALSE);
            Status(after.empty() ? panel.emptyText : after);
        }
        Start([page, scan, after = std::move(after)](const auto& cancel) -> Completion {
            const auto kind = page == Page::Wifi ? RadioKind::WiFi : RadioKind::Bluetooth;
            RadioState radio = RadioState::Unknown;
            try { radio = GetRadio(kind); } catch (...) {}
            if (page == Page::Wifi) {
                auto hotspot = GetHotspot();
                auto wifi = GetWifi(scan, *cancel);
                return [radio, hotspot = std::move(hotspot), wifi = std::move(wifi), after]() mutable {
                    panel.radio = radio;
                    panel.hotspot = std::move(hotspot);
                    panel.wifi = wifi;
                    Populate();
                    UpdateHotspotButton();
                    Status(after.empty() ? wifi.status : after);
                };
            }
            std::vector<Device> devices;
            if (!*cancel && radio != RadioState::Off) devices = GetBluetooth();
            return [radio, devices = std::move(devices), after] {
                panel.radio = radio;
                panel.bluetooth = devices;
                Populate();
                Status(!after.empty() ? after : radio == RadioState::Off ? L"Bluetooth is off." :
                    devices.empty() ? L"No Bluetooth devices found." : L"Select a device to pair.");
            };
        });
        UpdateRadio();
        UpdateSelection();
    } else if (page == Page::Display) {
        Start([](const auto&) -> Completion {
            auto level = Brightness();
            return [level] {
                panel.brightness = level;
                Enable(Level, level.has_value());
                if (level && !panel.pendingBrightness && GetCapture() != Item(Level)) {
                    SetSliderPosition(*level);
                    Write(panel.percent, std::to_wstring(*level) + L"%");
                }
                if (!level) {
                    Write(panel.percent, L"");
                    Write(panel.summary, L"Brightness is unavailable on this display.");
                    Status(L"External monitors may require DDC/CI enabled.");
                } else {
                    Write(panel.summary, L"Built-in or primary display");
                    Status(L"");
                }
            };
        });
    }
}

void FlushBrightness(bool force) {
    if (!panel.pendingBrightness || Busy() || panel.page != Page::Display) return;
    if (!force && GetTickCount64() - panel.lastBrightnessSend < 65) return;
    const int target = *panel.pendingBrightness;
    panel.pendingBrightness.reset();
    panel.lastBrightnessSend = GetTickCount64();
    Start([target](const auto&) -> Completion {
        auto current = Brightness(target);
        return [current] {
            if (current) {
                panel.brightness = current;
                Status(L"");
            } else {
                Status(L"Windows could not change the brightness.");
            }
            if (panel.page != Page::Display) return;
            if (!panel.pendingBrightness && GetCapture() != Item(Level) && panel.brightness) {
                SetSliderPosition(*panel.brightness);
                Write(panel.percent, std::to_wstring(*panel.brightness) + L"%");
            }
            if (panel.pendingBrightness) FlushBrightness(true);
        };
    });
}

void RefreshAudio(bool forceOutputs = false) {
    panel.audio = AudioState();
    Write(panel.summary, panel.audio.available ? panel.audio.output : L"No audio output is available.");
    if (GetCapture() != Item(Level)) SetSliderPosition(static_cast<int>(panel.audio.volume * 100 + .5f));
    const int pct = static_cast<int>(panel.audio.volume * 100 + .5f);
    Write(panel.percent, panel.audio.available ? std::to_wstring(pct) + L"%" : L"");
    Write(Item(Mute), panel.audio.muted ? L"Unmute" : L"Mute");
    Enable(Mute, panel.audio.available);
    Enable(Level, panel.audio.available);
    if (forceOutputs || panel.audio.output != panel.lastOutputName) {
        panel.lastOutputName = panel.audio.output;
        PopulateOutputs();
    }
}

void ClearField() {
    for (Control id : { Password, SearchBox }) {
        if (HWND edit = Item(id)) {
            SetWindowTextW(edit, L"");
            SendMessageW(edit, EM_EMPTYUNDOBUFFER, 0, 0);
        }
    }
}

void InvalidatePromptFrame() {
    RECT box = panel.page == Page::Search
        ? RECT{ Px(10), Px(51), Px(panel.panelW - 10), Px(83) }
        : RECT{ Px(10), Px(72), Px(338), Px(106) };
    InvalidateRect(panel.window, &box, FALSE);
}

void ShowPageControls(bool show) {
    const int mode = show ? SW_SHOWNA : SW_HIDE;
    for (Control id : { Devices, Primary, KillSafe, Settings, Refresh, RadioToggle, FilterAll, FilterOpen, FilterBg })
        if (HWND window = Item(id)) ShowWindow(window, mode);
}

void ClosePrompt() {
    ClearField();
    panel.remember = false;
    panel.confirmKillSafe = false;
    for (Control id : { Password, Remember, Submit, Cancel })
        if (HWND window = Item(id)) {
            DestroyWindow(window);
            std::erase(panel.controls, window);
        }
    panel.promptVisible = false;
    panel.network.reset();
    InvalidateRect(panel.window, nullptr, TRUE);
    if (panel.page == Page::Wifi || panel.page == Page::Bluetooth) {
        ShowPageControls(true);
        UpdateRadio();
        UpdateSelection();
    } else if (panel.page == Page::Apps) {
        ShowPageControls(true);
        PopulateApps();
    }
    ilha::TouchQuickControls();
}

void OpenPrompt(const std::wstring& message, bool input, bool remember, const wchar_t* submit) {
    ShowPageControls(false);
    panel.promptVisible = true;
    panel.remember = false;
    Write(panel.summary, message);
    if (input) {
        HWND field = Add(WC_EDITW, L"", WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL,
                         Password, 22, 80, 304, 18);
        SendMessageW(field, EM_SETLIMITTEXT, remember ? 64 : 16, 0);
        SetFocus(field);
    }
    if (remember) Button(Remember, L"Remember network", 12, 114, 180, 26);
    const int actionY = input ? 152 : 96;
    Button(Submit, submit, 12, actionY, 120);
    Button(Cancel, L"Cancel", 140, actionY, 92);
    if (!input) if (HWND cancel = Item(Cancel)) SetFocus(cancel);
    InvalidateRect(panel.window, nullptr, TRUE);
}

void ConnectTo(Network row, std::shared_ptr<Secret> secret, bool remember) {
    Status(L"Connecting…");
    if (!Start([row = std::move(row), secret = std::move(secret), remember](const auto& cancel) -> Completion {
        auto message = Connect(row, secret->value, remember, *cancel);
        return [message = std::move(message)] { RefreshDevices(false, message); };
    })) return;
    UpdateRadio();
    UpdateSelection();
}

void SelectDevice() {
    if (panel.page == Page::Sound) {
        const auto index = SendMessageW(Item(Devices), LB_GETCURSEL, 0, 0);
        if (index >= 0 && static_cast<size_t>(index) < panel.outputs.size()) {
            const auto target = panel.outputs[index];
            if (!target.active) {
                if (SetAudioOutput(target.id)) {
                    RefreshAudio(true);
                    Status(L"Switched output to " + target.name + L".");
                } else {
                    Status(L"Windows could not switch the audio output.");
                }
            }
        }
        return;
    }
    if (Busy()) return;
    if (panel.page == Page::Wifi && panel.wifi.locationAccessDenied) {
        OpenSettings(L"ms-settings:privacy-location");
        return;
    }
    const auto index = SendMessageW(Item(Devices), LB_GETCURSEL, 0, 0);
    if (index < 0) return;
    if (panel.page == Page::Search) {
        ExecuteSelectedSearch();
        return;
    }
    if (panel.page == Page::SearchSettings && static_cast<size_t>(index) < panel.browsers.size()) {
        const auto& opt = panel.browsers[index];
        SetSearchBrowser(opt.path, opt.path.empty() ? L"" : opt.name);
        PopulateBrowsers();
        Status(opt.path.empty()
            ? L"Web searches & links will open in your Windows default browser."
            : L"Web searches & links will open in " + opt.name + L".");
        return;
    }
    if (panel.page == Page::Apps && static_cast<size_t>(index) < panel.filteredApps.size()) {
        auto app = panel.filteredApps[index];
        if (!app.killable) { Status(L"Windows requires administrator permission to end " + app.name + L"."); return; }
        Status(L"Ending " + app.name + L"…");
        if (Start([app = std::move(app)](const auto&) -> Completion {
            auto r = EndApp(app);
            std::wstring msg;
            if (r.promptSkipped && !r.closed && !r.terminated)
                msg = app.name + L" asked to save changes — left open.";
            else if (r.denied && !r.closed && !r.terminated)
                msg = L"Windows denied access to end " + app.name + L".";
            else
                msg = L"Ended " + app.name + (r.freedMb ? L" (~" + std::to_wstring(r.freedMb) + L" MB)." : L".");
            return [msg = std::move(msg)] { RefreshApps(msg); };
        })) {
            UpdateSelection();
            Enable(KillSafe, false);
        }
        return;
    }
    if (panel.page == Page::Wifi && static_cast<size_t>(index) < panel.wifi.rows.size()) {
        const auto row = panel.wifi.rows[index];
        if (row.connected) return;
        if (!row.connectable || (!row.open && !row.personal && row.profile.empty())) {
            OpenSettings(L"ms-settings:network-wifi");
        } else if (row.profile.empty() && row.personal) {
            panel.network = row;
            OpenPrompt(L"Password for " + row.name, true, true, L"Connect");
            Status(L"");
        } else {
            ConnectTo(row, std::make_shared<Secret>(), false);
        }
    } else if (panel.page == Page::Bluetooth && static_cast<size_t>(index) < panel.bluetooth.size()) {
        auto device = panel.bluetooth[index];
        if (!device.Pairing().CanPair() || device.Pairing().IsPaired()) return;
        panel.pairing = std::make_shared<PairPrompt>();
        Status(L"Starting Bluetooth pairing…");
        Start([device, pairing = panel.pairing](const auto& cancel) -> Completion {
            auto message = Pair(device, pairing, cancel);
            return [message = std::move(message)] {
                ClosePrompt();
                panel.pairing.reset();
                RefreshDevices(false, message);
            };
        });
        UpdateRadio();
        UpdateSelection();
    }
}

void SubmitPrompt() {
    if (!panel.promptVisible) return;
    auto secret = std::make_shared<Secret>();
    if (HWND edit = Item(Password)) {
        const int size = GetWindowTextLengthW(edit);
        secret->value.resize(size + 1);
        secret->value.resize(GetWindowTextW(edit, secret->value.data(), size + 1));
    }
    if (panel.network) {
        if (secret->value.size() < 8) { Status(L"Enter at least 8 characters."); return; }
        auto row = *panel.network;
        const bool remember = panel.remember;
        ClosePrompt();
        ConnectTo(std::move(row), std::move(secret), remember);
    } else if (panel.pairing) {
        auto pairing = panel.pairing;
        std::lock_guard lock(pairing->mutex);
        if (pairing->kind == PairPrompt::Kind::ProvidePin && secret->value.empty()) {
            Status(L"Enter the PIN shown on the device.");
            return;
        }
        pairing->answer = secret->value;
        pairing->accepted = true;
        ClosePrompt();
        Status(L"Complete the Windows pairing confirmation if shown.");
    } else if (panel.confirmKillSafe) {
        auto snapshot = panel.apps;
        ClosePrompt();
        Status(L"Ending safe tasks…");
        if (Start([snapshot = std::move(snapshot)](const auto&) -> Completion {
            auto r = EndSafeApps(snapshot);
            const int ended = r.closed + r.terminated;
            std::wstring msg = ended
                ? L"Ended " + std::to_wstring(ended) + L" task" + (ended == 1 ? L"" : L"s") +
                  (r.freedMb ? L" (~" + std::to_wstring(r.freedMb) + L" MB)" : L"")
                : L"No safe tasks were ended";
            if (r.promptSkipped)
                msg += L" · " + std::to_wstring(r.promptSkipped) + L" kept (save prompt)";
            msg += L".";
            return [msg = std::move(msg)] { RefreshApps(msg); };
        })) {
            UpdateSelection();
            Enable(KillSafe, false);
        }
    }
}

void CancelPrompt() {
    if (auto pairing = panel.pairing) {
        std::lock_guard lock(pairing->mutex);
        pairing->accepted = false;
        if (panel.cancel) *panel.cancel = true;
        panel.pairing.reset();
    }
    ClosePrompt();
    if (panel.page == Page::Apps) PopulateApps();
    else Populate();
    Status(L"Canceled.");
}

void SetupPage(Page page) {
    CancelJob();
    ClearField();
    for (HWND child : panel.controls) DestroyWindow(child);
    panel.controls.clear();
    panel.percent = nullptr;
    panel.network.reset();
    panel.promptVisible = false;
    panel.remember = false;
    panel.refresh = false;
    panel.wifiFollowUpScan = false;
    panel.confirmKillSafe = false;
    panel.capturingHotkey = false;
    panel.appFilter = AppFilter::All;
    panel.hoverRow = -1;
    panel.searchLayoutW = 0;
    panel.searchLayoutH = 0;
    panel.searchDirtyAt = 0;
    panel.statusHoldUntil = 0;
    if (panel.window) KillTimer(panel.window, SearchTimer);
    panel.radio = RadioState::Unknown;
    panel.wifi = {};
    panel.bluetooth.clear();
    panel.outputs.clear();
    panel.apps.clear();
    panel.filteredApps.clear();
    panel.searchItems.clear();
    panel.fileItems.clear();
    panel.browsers.clear();
    panel.searchQuery.clear();
    panel.lastFilesQuery.clear();
    panel.listRows.clear();
    panel.emptyText.clear();
    panel.lastOutputName.clear();
    panel.page = page;
    if (page != Page::Search) {
        const bool resized = panel.panelW != PanelWidth || panel.panelH != PanelHeight;
        panel.panelW = PanelWidth;
        panel.panelH = PanelHeight;
        if (resized && panel.active) ilha::ResizeQuickControls();
    }
    const wchar_t* title = L"Quick Controls";
    switch (page) {
    case Page::Wifi: title = L"Wi-Fi"; break;
    case Page::Bluetooth: title = L"Bluetooth"; break;
    case Page::Sound: title = L"Sound"; break;
    case Page::Display: title = L"Display"; break;
    case Page::Notch: title = L"Notch"; break;
    case Page::Apps: title = L"Running apps"; break;
    case Page::Search: title = L"Search"; break;
    case Page::SearchSettings: title = L"Search settings"; break;
    default: break;
    }
    if (page != Page::Overview) Button(Back, L"‹ Back", 12, 8, 66, 26);
    panel.title = Add(WC_STATICW, title, SS_NOPREFIX, 0, page == Page::Overview ? 12 : 88, 10, 244, 24);
    SendMessageW(panel.title, WM_SETFONT, reinterpret_cast<WPARAM>(panel.heading), TRUE);
    panel.summary = Add(WC_STATICW, L"", SS_NOPREFIX | SS_ENDELLIPSIS, 0, 12, 36, 324, 16);
    SendMessageW(panel.summary, WM_SETFONT, reinterpret_cast<WPARAM>(panel.support), TRUE);
    panel.status = Add(WC_STATICW, L"", SS_NOPREFIX | SS_ENDELLIPSIS, StatusText, 12, 225, 324, 18);
    SendMessageW(panel.status, WM_SETFONT, reinterpret_cast<WPARAM>(panel.support), TRUE);
    switch (page) {
    case Page::Overview:
        panel.searchDirectMode = false;
        Button(SearchTab, L"Search apps, files, or 'query yt'…", 12, 40, 324, 26);
        Button(WifiTab, L"Wi-Fi", 12, 72, 104, 30);
        Button(BluetoothTab, L"Bluetooth", 122, 72, 104, 30);
        Button(HotspotToggle, L"Hotspot", 232, 72, 104, 30);
        Button(SoundTab, L"Sound", 12, 108, 158, 30);
        Button(DisplayTab, L"Display", 178, 108, 158, 30);
        Button(NotchTab, L"Notch", 12, 144, 76, 27);
        Button(Timer, L"Timer", 94, 144, 76, 27);
        Button(Shelf, L"Shelf", 176, 144, 78, 27);
        Button(AppsTab, L"Apps", 260, 144, 76, 27);
        Button(Prev, L"Previous", 12, 179, 82, 27);
        Button(Play, L"Play", 100, 179, 72, 27);
        Button(Next, L"Next", 178, 179, 70, 27);
        Button(Lyrics, shell::Setting(L"lyrics", L"1") == L"0" ? L"Lyrics off" : L"Lyrics on", 254, 179, 82, 27);
        UpdateHotspotButton();
        if (!Busy()) {
            Start([](const auto&) -> Completion {
                auto hs = GetHotspot();
                return [hs = std::move(hs)]() mutable {
                    if (panel.page != Page::Overview) return;
                    panel.hotspot = std::move(hs);
                    UpdateHotspotButton();
                };
            });
        }
        break;
    case Page::Wifi:
    case Page::Bluetooth: {
        if (page == Page::Wifi) {
            Button(RadioToggle, L"Wi-Fi", 12, 60, 96, 26);
            Button(HotspotToggle, L"Hotspot", 114, 60, 126, 26);
            Button(Refresh, L"Refresh", 246, 60, 90, 26);
            UpdateHotspotButton();
        } else {
            Button(RadioToggle, L"Bluetooth", 12, 60, 120, 26);
            Button(Refresh, L"Refresh", 248, 60, 88, 26);
        }
        HWND list = Add(WC_LISTBOXW, L"",
            WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            Devices, 16, 96, 316, 84);
        if (list) {
            SetWindowSubclass(list, ListProc, 1, 0);
            if (!HighContrast()) SetWindowTheme(list, L"DarkMode_Explorer", nullptr);
        }
        Button(Primary, page == Page::Wifi ? L"Connect" : L"Pair device", 12, 190, 142, 26);
        Button(Settings, L"Windows settings", 194, 190, 142, 26);
        UpdateRadio();
        UpdateSelection();
        if (page == Page::Wifi) {
            panel.wifiFollowUpScan = true;
            RefreshDevices(false);
        } else {
            RefreshDevices(true);
        }
        break;
    }
    case Page::Sound: {
        Add(WC_STATICW, L"Volume", SS_NOPREFIX, -1, 12, 60, 220, 16);
        panel.percent = Add(WC_STATICW, L"", SS_NOPREFIX | SS_RIGHT, PercentText, 276, 60, 60, 16);
        SendMessageW(panel.percent, WM_SETFONT, reinterpret_cast<WPARAM>(panel.support), TRUE);
        if (HWND slider = Add(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_NOTICKS, Level, 4, 76, 340, 28)) {
            SendMessageW(slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
            SetWindowSubclass(slider, SliderProc, 1, 0);
        }
        Button(Mute, L"Mute", 12, 108, 130, 26);
        Button(Settings, L"Sound settings", 194, 108, 142, 26);
        HWND list = Add(WC_LISTBOXW, L"",
            WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            Devices, 16, 143, 316, 75);
        if (list) {
            SetWindowSubclass(list, ListProc, 1, 0);
            if (!HighContrast()) SetWindowTheme(list, L"DarkMode_Explorer", nullptr);
        }
        RefreshAudio(true);
        Status(L"Select an output device to switch.");
        break;
    }
    case Page::Display: {
        Add(WC_STATICW, L"Brightness", SS_NOPREFIX, -1, 12, 66, 220, 18);
        panel.percent = Add(WC_STATICW, L"", SS_NOPREFIX | SS_RIGHT, PercentText, 276, 66, 60, 18);
        SendMessageW(panel.percent, WM_SETFONT, reinterpret_cast<WPARAM>(panel.support), TRUE);
        if (HWND slider = Add(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_NOTICKS, Level, 4, 86, 340, 30)) {
            SendMessageW(slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
            SetWindowSubclass(slider, SliderProc, 1, 0);
            if (panel.brightness) {
                SetSliderPosition(*panel.brightness);
                Write(panel.percent, std::to_wstring(*panel.brightness) + L"%");
                Write(panel.summary, L"Built-in or primary display");
            } else {
                EnableWindow(slider, FALSE);
                Write(panel.summary, L"Checking display brightness…");
            }
        }
        Button(Settings, L"Display settings", 194, 132, 142, 28);
        RefreshDevices(false);
        break;
    }
    case Page::Notch:
        {
            auto style = shell::Setting(L"ilha_estilo", L"notch");
            panel.activeStyle = style == L"ilha" ? StylePill : style == L"notificacao" ? StyleActivity : StyleNotch;
        }
        Button(StyleNotch, L"Notch", 12, 50, 104);
        Button(StylePill, L"Pill", 122, 50, 104);
        Button(StyleActivity, L"Activity only", 232, 50, 104);
        Button(Themes, L"Theme", 12, 98, 158, 34);
        Button(AutoHide, L"Auto-hide", 178, 98, 158, 34);
        Button(SearchSettingsBtn, L"Search & Browser Settings", 12, 146, 324, 30);
        Status(L"Ctrl+Alt+N hides or shows the notch.");
        break;
    case Page::Apps: {
        Button(FilterAll, L"All", 12, 58, 56, 24);
        Button(FilterOpen, L"Windows", 74, 58, 76, 24);
        Button(FilterBg, L"Background", 156, 58, 92, 24);
        Button(Refresh, L"Refresh", 260, 58, 76, 24);
        HWND list = Add(WC_LISTBOXW, L"",
            WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            Devices, 16, 93, 316, 84);
        if (list) {
            SetWindowSubclass(list, ListProc, 1, 0);
            if (!HighContrast()) SetWindowTheme(list, L"DarkMode_Explorer", nullptr);
        }
        Button(Primary, L"End task", 12, 190, 96, 26);
        Button(KillSafe, L"End safe", 114, 190, 114, 26);
        Button(Settings, L"Task Manager", 234, 190, 102, 26);
        Enable(Primary, false);
        Enable(KillSafe, false);
        RefreshApps();
        break;
    }
    case Page::Search: {
        HWND edit = Add(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, SearchBox, 22, 58, 304, 18);
        if (edit) SetWindowSubclass(edit, SearchEditProc, 1, 0);
        HWND list = Add(WC_LISTBOXW, L"",
            WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            Devices, 16, 89, 316, 84);
        if (list) {
            SetWindowSubclass(list, ListProc, 1, 0);
            if (!HighContrast()) SetWindowTheme(list, L"DarkMode_Explorer", nullptr);
        }
        Button(Primary, L"Open", 12, 187, 78, 26);
        Button(OpenTerminal, L"Terminal", 96, 187, 96, 26);
        Button(SearchBrowserBtn, L"App: Default", 198, 187, 122, 26);
        Button(Settings, L"Settings", 326, 187, 82, 26);
        WarmSearchCache();
        UpdateSearchHeader();
        RefreshSearchList(true);
        if (edit && IsWindowVisible(panel.window) && panel.alpha > 0) {
            SetForegroundWindow(panel.window);
            SetFocus(edit);
        } else {
            panel.focusSearchPending = true;
        }
        break;
    }
    case Page::SearchSettings: {
        Button(HotkeyPreset1, L"Alt+Space", 12, 56, 88, 24);
        Button(HotkeyPreset2, L"Ctrl+Alt+Space", 106, 56, 122, 24);
        Button(HotkeyCapture, L"Custom…", 234, 56, 102, 24);
        HWND list = Add(WC_LISTBOXW, L"",
            WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            Devices, 16, 91, 316, 84);
        if (list) {
            SetWindowSubclass(list, ListProc, 1, 0);
            if (!HighContrast()) SetWindowTheme(list, L"DarkMode_Explorer", nullptr);
        }
        Button(Primary, L"Use app", 12, 187, 98, 26);
        Button(BrowseBrowser, L"Choose .exe…", 116, 187, 114, 26);
        Button(FallbackEngine, L"Web: Google", 236, 187, 100, 26);
        UpdateHotkeyButtons();
        PopulateBrowsers();
        Status(L"Shortcuts: yt, gpt, opus (Claude), g, gh, ddg, w, maps, r");
        break;
    }
    }
    InvalidateRect(panel.window, nullptr, TRUE);
}

void RequestRadio() {
    if (Busy()) return;
    panel.radioTarget = panel.radio == RadioState::Off;
    try {
        panel.radioAccess = Radio::RequestAccessAsync();
        Status(L"Waiting for Windows radio access…");
        UpdateRadio();
        UpdateSelection();
    } catch (...) { Status(L"Open Windows settings to change the radio."); }
}

void ToggleHotspot() {
    if (Busy()) return;
    if (panel.hotspot.state == HotspotState::Unavailable) {
        OpenSettings(L"ms-settings:network-mobilehotspot");
        StatusHold(panel.hotspot.error.empty() ? L"Opened Windows Mobile Hotspot settings." : panel.hotspot.error);
        return;
    }
    const bool targetOn = panel.hotspot.state != HotspotState::On;
    panel.hotspot.state = HotspotState::Busy;
    UpdateHotspotButton();
    StatusHold(targetOn ? L"Turning on Mobile Hotspot…" : L"Turning off Mobile Hotspot…", 6000);
    if (!Start([targetOn](const auto&) -> Completion {
        auto err = SetHotspot(targetOn);
        auto hs = GetHotspot();
        return [targetOn, err = std::move(err), hs = std::move(hs)]() mutable {
            panel.hotspot = std::move(hs);
            UpdateHotspotButton();
            if (!err.empty()) {
                StatusHold(err, 5000);
            } else if (panel.hotspot.state == HotspotState::On) {
                StatusHold(panel.hotspot.ssid.empty()
                    ? L"Mobile Hotspot is on."
                    : L"Mobile Hotspot is on · " + panel.hotspot.ssid, 4000);
            } else {
                StatusHold(L"Mobile Hotspot is off.", 3000);
            }
        };
    })) {
        UpdateHotspotButton();
    }
}

void Tick() {
    if (panel.radioAccess && panel.radioAccess.Status() != winrt::Windows::Foundation::AsyncStatus::Started) {
        bool allowed = false;
        try { allowed = panel.radioAccess.GetResults() == RadioAccessStatus::Allowed; } catch (...) {}
        panel.radioAccess = nullptr;
        if (allowed) {
            auto kind = panel.page == Page::Wifi ? RadioKind::WiFi : RadioKind::Bluetooth;
            Start([kind, on = panel.radioTarget](const auto&) -> Completion {
                auto status = SetRadio(kind, on);
                return [status] { RefreshDevices(true, status); };
            });
        } else {
            UpdateRadio();
            UpdateSelection();
            Status(L"Windows denied radio access. Open Windows settings.");
        }
    }
    if (panel.task.valid() && panel.task.wait_for(0ms) == std::future_status::ready) {
        auto complete = panel.task.get();
        const bool canceled = *panel.cancel;
        panel.cancel.reset();
        if (panel.active && !canceled) complete();
        if (panel.active && panel.refresh && !Busy()) {
            panel.refresh = false;
            if (panel.page == Page::Apps) RefreshApps();
            else RefreshDevices(true);
        } else if (panel.active && !Busy() && panel.page == Page::Wifi && panel.wifiFollowUpScan) {
            panel.wifiFollowUpScan = false;
            RefreshDevices(true, {}, true);
        }
        // A completion may schedule another task. Read the current state afterward.
        if (panel.active && !Busy() && (panel.page == Page::Wifi || panel.page == Page::Bluetooth)) {
            if (panel.pairing) { ClosePrompt(); panel.pairing.reset(); }
            UpdateRadio();
            UpdateSelection();
        }
        if (panel.active && !Busy() && (panel.page == Page::Overview || panel.page == Page::Wifi)) {
            UpdateHotspotButton();
        }
        if (panel.active && !Busy()) ilha::TouchQuickControls();
    }
    if (panel.pairing && !panel.promptVisible) {
        auto pairing = panel.pairing;
        std::lock_guard lock(pairing->mutex);
        using Kind = PairPrompt::Kind;
        if (pairing->kind != Kind::None && !pairing->accepted && !pairing->finished) {
            std::wstring prompt = L"Confirm pairing with this device.";
            if (pairing->kind == Kind::ConfirmPinMatch) prompt = L"Does this PIN match?  " + pairing->pin;
            if (pairing->kind == Kind::DisplayPin) prompt = L"Enter this PIN on the device:  " + pairing->pin;
            if (pairing->kind == Kind::ProvidePin) prompt = L"Enter the PIN shown on the device.";
            OpenPrompt(prompt, pairing->kind == Kind::ProvidePin, false, L"Confirm");
        }
    }
    if (panel.page == Page::Overview) {
        for (Control id : { Prev, Play, Next }) Enable(id, ilha::MediaAvailable());
        Write(Item(Play), ilha::MediaPlaying() ? L"Pause" : L"Play");
        if (GetTickCount64() >= panel.statusHoldUntil)
            Status(ilha::MediaAvailable() ? L"" : L"No media playing");
    } else if (panel.page == Page::Sound) {
        RefreshAudio();
    } else if (panel.page == Page::Display && panel.pendingBrightness && !Busy()) {
        FlushBrightness(false);
    } else if (panel.page == Page::Search && panel.searchDirtyAt &&
               GetTickCount64() - panel.searchDirtyAt >= 20 && !Busy()) {
        ScheduleFileSearch();
    }
}

void ChangeLevel(WPARAM w, HWND slider) {
    ilha::TouchQuickControls();
    const int value = static_cast<int>(SendMessageW(slider, TBM_GETPOS, 0, 0));
    InvalidateRect(slider, nullptr, FALSE);
    if (panel.page == Page::Sound) {
        if (LOWORD(w) != TB_ENDTRACK) {
            SetVolume(value / 100.f);
            Write(panel.percent, std::to_wstring(value) + L"%");
        }
    } else if (panel.page == Page::Display && panel.brightness) {
        Write(panel.percent, std::to_wstring(value) + L"%");
        panel.pendingBrightness = value;
        FlushBrightness(LOWORD(w) != TB_THUMBTRACK);
    }
}

void Command(int id, int notify) {
    if ((id == Password || id == SearchBox) && (notify == EN_SETFOCUS || notify == EN_KILLFOCUS)) {
        InvalidatePromptFrame();
        return;
    }
    if (id == SearchBox && notify == EN_CHANGE && panel.page == Page::Search) {
        if (HWND edit = Item(SearchBox)) {
            const int len = GetWindowTextLengthW(edit);
            std::wstring text(static_cast<size_t>(len) + 1, L'\0');
            text.resize(GetWindowTextW(edit, text.data(), len + 1));
            if (text != panel.searchQuery) {
                panel.searchQuery = std::move(text);
                panel.searchDirtyAt = GetTickCount64();
                if (panel.cancel) *panel.cancel = true;
                if (panel.searchQuery.size() < 2) {
                    panel.fileItems.clear();
                    panel.lastFilesQuery.clear();
                    if (panel.window) KillTimer(panel.window, SearchTimer);
                } else if (panel.window) {
                    SetTimer(panel.window, SearchTimer, 20, nullptr);
                }
                RefreshSearchList(true);
            }
        }
        ilha::TouchQuickControls();
        return;
    }
    switch (id) {
    case Back: SetupPage(panel.page == Page::SearchSettings ? Page::Search : Page::Overview); break;
    case WifiTab: SetupPage(Page::Wifi); break;
    case BluetoothTab: SetupPage(Page::Bluetooth); break;
    case SoundTab: SetupPage(Page::Sound); break;
    case DisplayTab: SetupPage(Page::Display); break;
    case NotchTab: SetupPage(Page::Notch); break;
    case AppsTab: SetupPage(Page::Apps); break;
    case SearchTab: SetupPage(Page::Search); break;
    case SearchSettingsBtn:
    case SearchBrowserBtn: SetupPage(Page::SearchSettings); break;
    case Timer: ilha::OpenQuickTimer(); break;
    case Shelf: ilha::OpenQuickShelf(); break;
    case Prev: ilha::QuickPlayback(3); break;
    case Play: ilha::QuickPlayback(1); break;
    case Next: ilha::QuickPlayback(2); break;
    case Lyrics:
        ToggleLyrics();
        Write(Item(Lyrics), shell::Setting(L"lyrics", L"1") == L"0" ? L"Lyrics off" : L"Lyrics on");
        break;
    case FilterAll:
    case FilterOpen:
    case FilterBg:
        panel.appFilter = id == FilterOpen ? AppFilter::Open : id == FilterBg ? AppFilter::Background : AppFilter::All;
        for (Control chip : { FilterAll, FilterOpen, FilterBg })
            if (HWND button = Item(chip)) InvalidateRect(button, nullptr, FALSE);
        PopulateApps();
        break;
    case RadioToggle: RequestRadio(); break;
    case HotspotToggle: ToggleHotspot(); break;
    case Refresh:
        if (panel.page == Page::Apps) RefreshApps();
        else RefreshDevices(true);
        break;
    case Devices:
        if (panel.page == Page::Sound || panel.page == Page::SearchSettings) {
            if (notify == LBN_SELCHANGE || notify == LBN_DBLCLK) SelectDevice();
        } else {
            if (notify == LBN_SELCHANGE) UpdateSelection();
            if (notify == LBN_DBLCLK) SelectDevice();
        }
        break;
    case Primary: SelectDevice(); break;
    case OpenTerminal: ExecuteSelectedTerminal(); break;
    case KillSafe: {
        if (panel.page != Page::Apps || Busy()) break;
        int safeCount = 0;
        size_t safeMb = 0;
        for (const auto& app : panel.apps)
            if (app.safeToKill) { ++safeCount; safeMb += app.memoryMb; }
        if (!safeCount) { Status(L"No safe killable background or app tasks found."); break; }
        panel.confirmKillSafe = true;
        OpenPrompt(L"End " + std::to_wstring(safeCount) + L" safe tasks (~" + std::to_wstring(safeMb) + L" MB)?",
                   false, false, L"End safe");
        Status(L"Keeps Windows, terminals, editors, and drivers running.");
        break;
    }
    case Settings:
        switch (panel.page) {
        case Page::Wifi: OpenSettings(L"ms-settings:network-wifi"); break;
        case Page::Bluetooth: OpenSettings(L"ms-settings:bluetooth"); break;
        case Page::Sound: OpenSettings(L"ms-settings:sound"); break;
        case Page::Display: OpenSettings(L"ms-settings:display"); break;
        case Page::Apps: OpenSettings(L"taskmgr.exe"); break;
        case Page::Search: SetupPage(Page::SearchSettings); break;
        default: break;
        }
        break;
    case HotkeyPreset1: {
        std::wstring msg;
        SetSearchHotkey(MOD_ALT, VK_SPACE, msg);
        panel.capturingHotkey = false;
        UpdateHotkeyButtons();
        Status(msg);
        break;
    }
    case HotkeyPreset2: {
        std::wstring msg;
        SetSearchHotkey(MOD_CONTROL | MOD_ALT, VK_SPACE, msg);
        panel.capturingHotkey = false;
        UpdateHotkeyButtons();
        Status(msg);
        break;
    }
    case HotkeyCapture:
        panel.capturingHotkey = !panel.capturingHotkey;
        UpdateHotkeyButtons();
        Status(panel.capturingHotkey ? L"Press your shortcut combination (Esc cancels)…" : L"");
        break;
    case BrowseBrowser: BrowseCustomBrowser(); break;
    case FallbackEngine: {
        const std::wstring cur = SearchFallback();
        const wchar_t* next = cur == L"g" ? L"yt" : cur == L"yt" ? L"ddg" : L"g";
        SetSearchFallback(next);
        Write(Item(FallbackEngine), next == std::wstring_view(L"yt") ? L"Web: YouTube"
            : next == std::wstring_view(L"ddg") ? L"Web: DDG" : L"Web: Google");
        Status(L"Default fallback web search updated.");
        break;
    }
    case Remember:
        panel.remember = !panel.remember;
        InvalidateRect(Item(Remember), nullptr, FALSE);
        break;
    case Submit: SubmitPrompt(); break;
    case Cancel: CancelPrompt(); break;
    case Mute: ToggleMute(); break;
    case Themes:
        panel.modalOpen = true;
        ChooseTheme(panel.window);
        panel.modalOpen = false;
        break;
    case AutoHide:
        panel.modalOpen = true;
        OpenAutoHide(panel.window);
        panel.modalOpen = false;
        break;
    case StyleNotch:
    case StylePill:
    case StyleActivity:
        panel.activeStyle = id;
        SetNotchStyle(id - StyleNotch);
        for (Control style : { StyleNotch, StylePill, StyleActivity })
            if (HWND button = Item(style)) InvalidateRect(button, nullptr, FALSE);
        break;
    }
    if (notify != EN_CHANGE && notify != LBN_SETFOCUS && notify != LBN_KILLFOCUS)
        ilha::TouchQuickControls();
}

LRESULT DrawCheckbox(const DRAWITEMSTRUCT& item) {
    const auto& rect = item.rcItem;
    const int widthPx = rect.right - rect.left;
    const int heightPx = rect.bottom - rect.top;
    const bool contrast = HighContrast();
    const bool focused = (item.itemState & ODS_FOCUS) != 0;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    POINT cursor{};
    const bool hover = GetCursorPos(&cursor) && WindowFromPoint(cursor) == item.hwndItem;
    wchar_t text[128]{};
    GetWindowTextW(item.hwndItem, text, static_cast<int>(std::size(text)));

    if (!contrast) {
        if (auto* rt = BeginCanvas(widthPx, heightPx, panel.surface)) {
            auto* br = panel.canvas.brush.get();
            const float wDip = Dip(widthPx), hDip = Dip(heightPx);
            const float boxSize = 16.f;
            const float boxTop = (hDip - boxSize) / 2.f;
            const D2D1_RECT_F box = D2D1::RectF(1.f, boxTop, 1.f + boxSize, boxTop + boxSize);
            const float rad = Leopard() ? 4.f : 4.5f;
            if (panel.remember) {
                if (Leopard()) {
                    DrawChip(rt, br, box, rad, pressed ? 2 : hover ? 1 : 0, true);
                } else {
                    br->SetColor(D2D1::ColorF(1, 1, 1, 0.22f));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(box, rad, rad), br);
                    br->SetColor(D2D1::ColorF(1, 1, 1, 0.55f));
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(
                        D2D1::RectF(box.left + 0.5f, box.top + 0.5f, box.right - 0.5f, box.bottom - 0.5f), rad, rad), br, 1.f);
                }
                winrt::com_ptr<ID2D1PathGeometry> check;
                winrt::com_ptr<ID2D1StrokeStyle> stroke;
                if (SUCCEEDED(panel.canvas.factory->CreatePathGeometry(check.put()))) {
                    winrt::com_ptr<ID2D1GeometrySink> sink;
                    if (SUCCEEDED(check->Open(sink.put()))) {
                        sink->BeginFigure({ box.left + 3.6f, boxTop + 8.4f }, D2D1_FIGURE_BEGIN_HOLLOW);
                        sink->AddLine({ box.left + 6.7f, boxTop + 11.5f });
                        sink->AddLine({ box.left + 12.4f, boxTop + 4.8f });
                        sink->EndFigure(D2D1_FIGURE_END_OPEN);
                        sink->Close();
                    }
                    panel.canvas.factory->CreateStrokeStyle(
                        D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                            D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND), nullptr, 0, stroke.put());
                    br->SetColor(D2D1::ColorF(1, 1, 1, 1));
                    rt->DrawGeometry(check.get(), br, 1.8f, stroke.get());
                }
            } else {
                DrawChip(rt, br, box, rad, pressed ? 2 : hover ? 1 : 0, false);
            }
            if (panel.canvas.tfBody) {
                panel.canvas.tfBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, panel.canvas.tfBody.get(), text,
                            D2D1::RectF(box.right + 8.f, 0.f, wDip - 2.f, hDip), D2DColor(Foreground));
            }
            if (focused) {
                br->SetColor(D2D1::ColorF(1, 1, 1, 0.55f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(0.5f, 0.5f, wDip - 0.5f, hDip - 0.5f), rad, rad), br, 1.f);
            }
            EndCanvas(item.hDC, rect.left, rect.top, widthPx, heightPx);
            return TRUE;
        }
    }

    FillRect(item.hDC, &rect, contrast ? GetSysColorBrush(COLOR_WINDOW) : panel.background);
    const int boxPx = Px(16);
    RECT box{ rect.left + Px(1), rect.top + (heightPx - boxPx) / 2, rect.left + Px(1) + boxPx, rect.top + (heightPx + boxPx) / 2 };
    DrawFrameControl(item.hDC, &box, DFC_BUTTON, DFCS_BUTTONCHECK | (panel.remember ? DFCS_CHECKED : 0));
    RECT label{ box.right + Px(8), rect.top, rect.right, rect.bottom };
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, contrast ? GetSysColor(COLOR_WINDOWTEXT) : Foreground);
    auto oldFont = SelectObject(item.hDC, panel.font);
    DrawTextW(item.hDC, text, -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(item.hDC, oldFont);
    if (focused) DrawFocusRect(item.hDC, &rect);
    return TRUE;
}

LRESULT DrawListItem(const DRAWITEMSTRUCT& item) {
    if (item.itemID == static_cast<UINT>(-1)) return TRUE;
    const auto& rect = item.rcItem;
    const int widthPx = rect.right - rect.left;
    const int heightPx = rect.bottom - rect.top;
    const bool selected = (item.itemState & ODS_SELECTED) != 0;
    const bool focused = (item.itemState & ODS_FOCUS) != 0;
    const bool hovered = !selected && static_cast<int>(item.itemID) == panel.hoverRow;
    const bool contrast = HighContrast();

    const LRESULT length = SendMessageW(item.hwndItem, LB_GETTEXTLEN, item.itemID, 0);
    if (length <= 0) return TRUE;
    std::wstring text(static_cast<size_t>(length) + 1, L'\0');
    const LRESULT copied = SendMessageW(item.hwndItem, LB_GETTEXT, item.itemID, reinterpret_cast<LPARAM>(text.data()));
    text.resize(copied > 0 ? static_cast<size_t>(copied) : 0);

    if (!contrast) {
        const COLORREF listBg = ChipFill(5);
        if (auto* rt = BeginCanvas(widthPx, heightPx, listBg)) {
            auto* br = panel.canvas.brush.get();
            const float wDip = Dip(widthPx), hDip = Dip(heightPx);
            const D2D1_RECT_F rowRect = D2D1::RectF(1.f, 1.5f, wDip - 1.f, hDip - 1.5f);
            const float rad = Leopard() ? 4.f : 6.f;
            if (selected) DrawChip(rt, br, rowRect, rad, 1, Leopard());
            else if (hovered) {
                br->SetColor(D2D1::ColorF(1, 1, 1, 0.08f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(rowRect, rad, rad), br);
            }

            ListRow meta;
            if (item.itemID < panel.listRows.size()) {
                meta = panel.listRows[item.itemID];
            } else {
                meta.title = text;
            }

            float leftEdge = 8.f;
            if (meta.glyph && panel.canvas.tfIcon) {
                const D2D1_COLOR_F glyphInk = meta.active && (!selected || !Leopard())
                    ? D2D1::ColorF(0.20f, 0.84f, 0.29f, 1.f)
                    : D2D1::ColorF(1, 1, 1, selected || meta.active ? 0.95f : 0.72f);
                const wchar_t iconChar[2]{ meta.glyph, 0 };
                DrawD2DText(rt, br, panel.canvas.tfIcon.get(), iconChar,
                            D2D1::RectF(7.f, 0.f, 22.f, hDip), glyphInk);
                leftEdge = 26.f;
            }

            float rightLimit = wDip - 8.f;
            if (!meta.detail.empty() && panel.canvas.tfSupport) {
                float detailWidth = std::min(std::ceil(ui::TextWidth(panel.canvas.tfSupport.get(), meta.detail)) + 4.f, wDip * 0.48f);
                const D2D1_RECT_F detailRect = D2D1::RectF(wDip - 8.f - detailWidth, 0.f, wDip - 8.f, hDip);
                panel.canvas.tfSupport->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                const D2D1_COLOR_F detailColor = meta.active && (!selected || !Leopard())
                    ? D2D1::ColorF(0.20f, 0.84f, 0.29f, 1.f)
                    : selected && Leopard() ? D2D1::ColorF(1, 1, 1, 0.92f) : D2DColor(Secondary);
                DrawD2DText(rt, br, panel.canvas.tfSupport.get(), meta.detail, detailRect, detailColor);
                rightLimit = detailRect.left - 6.f;
            }
            if (meta.secured && panel.canvas.tfIcon) {
                const wchar_t lockChar[2]{ 0xE72E, 0 };
                const D2D1_COLOR_F lockInk = selected && Leopard()
                    ? D2D1::ColorF(1, 1, 1, 0.85f) : D2DColor(Secondary);
                DrawD2DText(rt, br, panel.canvas.tfIcon.get(), lockChar,
                            D2D1::RectF(rightLimit - 12.f, 0.f, rightLimit, hDip), lockInk);
                rightLimit -= 16.f;
            }

            auto* titleFmt = (meta.active || selected) && panel.canvas.tfChip
                ? panel.canvas.tfChip.get() : panel.canvas.tfBody.get();
            if (titleFmt) {
                titleFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, titleFmt, meta.title,
                            D2D1::RectF(leftEdge, 0.f, std::max(leftEdge, rightLimit), hDip), D2DColor(Foreground));
            }
            if (focused) {
                br->SetColor(D2D1::ColorF(1, 1, 1, 0.45f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(1.5f, 2.f, wDip - 1.5f, hDip - 2.f), std::max(0.f, rad - 0.5f), std::max(0.f, rad - 0.5f)), br, 1.f);
            }
            EndCanvas(item.hDC, rect.left, rect.top, widthPx, heightPx);
            return TRUE;
        }
    }

    FillRect(item.hDC, &rect, GetSysColorBrush(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW));
    RECT label = rect;
    label.left += Px(6);
    label.right -= Px(6);
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT));
    auto oldFont = SelectObject(item.hDC, panel.font);
    DrawTextW(item.hDC, text.c_str(), -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(item.hDC, oldFont);
    if (focused) DrawFocusRect(item.hDC, &rect);
    return TRUE;
}

LRESULT DrawButton(const DRAWITEMSTRUCT& item) {
    if (item.CtlType == ODT_LISTBOX) return DrawListItem(item);
    if (item.CtlID == Remember) return DrawCheckbox(item);
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const bool contrast = HighContrast();
    POINT cursor{};
    const bool hover = !disabled && GetCursorPos(&cursor) && WindowFromPoint(cursor) == item.hwndItem;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
    const bool filterSelected = panel.page == Page::Apps &&
        ((item.CtlID == FilterAll && panel.appFilter == AppFilter::All) ||
         (item.CtlID == FilterOpen && panel.appFilter == AppFilter::Open) ||
         (item.CtlID == FilterBg && panel.appFilter == AppFilter::Background));
    bool hotkeySelected = false;
    if (panel.page == Page::SearchSettings) {
        const auto hk = SearchHotkey();
        hotkeySelected = (item.CtlID == HotkeyPreset1 && hk.modifiers == MOD_ALT && hk.vk == VK_SPACE && !panel.capturingHotkey) ||
                         (item.CtlID == HotkeyPreset2 && hk.modifiers == (MOD_CONTROL | MOD_ALT) && hk.vk == VK_SPACE && !panel.capturingHotkey) ||
                         (item.CtlID == HotkeyCapture && (panel.capturingHotkey ||
                             !((hk.modifiers == MOD_ALT || hk.modifiers == (MOD_CONTROL | MOD_ALT)) && hk.vk == VK_SPACE)));
    }
    const bool hotspotSelected = (panel.page == Page::Overview || panel.page == Page::Wifi) &&
        item.CtlID == HotspotToggle && panel.hotspot.state == HotspotState::On;
    const bool selected = static_cast<int>(item.CtlID) == panel.activeStyle || filterSelected || hotkeySelected || hotspotSelected;
    const bool accentDanger = !disabled && (item.CtlID == KillSafe || (item.CtlID == Submit && panel.confirmKillSafe));
    const bool accentSuccess = !disabled && hotspotSelected;
    const auto& rect = item.rcItem;
    const int widthPx = rect.right - rect.left;
    const int heightPx = rect.bottom - rect.top;
    wchar_t text[128]{};
    GetWindowTextW(item.hwndItem, text, static_cast<int>(std::size(text)));

    if (!contrast) {
        if (auto* rt = BeginCanvas(widthPx, heightPx, panel.surface)) {
            auto* br = panel.canvas.brush.get();
            const float wDip = Dip(widthPx), hDip = Dip(heightPx);
            const D2D1_RECT_F chipRect = D2D1::RectF(0.f, 0.f, wDip, hDip);
            const float rad = std::min(ChipRadius(hDip), std::min(wDip, hDip) / 2.f);
            DrawChip(rt, br, chipRect, rad, pressed ? 2 : hover ? 1 : 0, selected);
            if (accentDanger && !selected) {
                br->SetColor(D2D1::ColorF(0.90f, 0.24f, 0.22f, pressed ? 0.34f : hover ? 0.24f : 0.16f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(chipRect, rad, rad), br);
                br->SetColor(D2D1::ColorF(1.f, 0.44f, 0.40f, hover || pressed ? 0.55f : 0.36f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(0.5f, 0.5f, wDip - 0.5f, hDip - 0.5f), std::max(0.f, rad - 0.5f), std::max(0.f, rad - 0.5f)), br, 1.f);
            } else if (accentSuccess) {
                br->SetColor(D2D1::ColorF(0.16f, 0.78f, 0.40f, pressed ? 0.34f : hover ? 0.26f : 0.18f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(chipRect, rad, rad), br);
                br->SetColor(D2D1::ColorF(0.32f, 0.90f, 0.52f, hover || pressed ? 0.65f : 0.45f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(0.5f, 0.5f, wDip - 0.5f, hDip - 0.5f), std::max(0.f, rad - 0.5f), std::max(0.f, rad - 0.5f)), br, 1.f);
            }

            const D2D1_COLOR_F ink = disabled ? D2D1::ColorF(1, 1, 1, 0.45f) : D2D1::ColorF(1, 1, 1, 1);
            const wchar_t glyph = ButtonGlyph(item.CtlID);
            if (glyph && panel.canvas.tfIcon && panel.canvas.tfChip) {
                const float textWidth = ui::TextWidth(panel.canvas.tfChip.get(), text);
                const float iconWidth = 14.f, gap = 6.f;
                const float left = std::max(6.f, (wDip - iconWidth - gap - textWidth) / 2.f);
                const D2D1_RECT_F iconRect = D2D1::RectF(left, 0.f, left + iconWidth, hDip);
                const wchar_t iconText[2]{ glyph, 0 };
                DrawD2DText(rt, br, panel.canvas.tfIcon.get(), iconText, iconRect, ink);
                panel.canvas.tfChip->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, panel.canvas.tfChip.get(), text,
                            D2D1::RectF(iconRect.right + gap, 0.f, wDip - 6.f, hDip), ink);
            } else if (panel.canvas.tfChip) {
                panel.canvas.tfChip->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                DrawD2DText(rt, br, panel.canvas.tfChip.get(), text,
                            D2D1::RectF(6.f, 0.f, wDip - 6.f, hDip), ink);
            }
            if (item.itemState & ODS_FOCUS) {
                br->SetColor(D2D1::ColorF(1, 1, 1, 0.55f));
                const float focusRad = std::max(0.f, rad - 2.f);
                rt->DrawRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(2.f, 2.f, wDip - 2.f, hDip - 2.f), focusRad, focusRad), br, 1.f);
            }
            EndCanvas(item.hDC, rect.left, rect.top, widthPx, heightPx);
            return TRUE;
        }
    }

    const COLORREF fill = contrast ? GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_BTNFACE) :
        ChipFill(pressed ? 22 : hover || selected ? 15 : 9);
    FillRect(item.hDC, &rect, contrast ? GetSysColorBrush(COLOR_WINDOW) : panel.background);
    HBRUSH brush = CreateSolidBrush(fill);
    auto old = SelectObject(item.hDC, brush);
    auto oldPen = SelectObject(item.hDC, GetStockObject(NULL_PEN));
    const int radius = Leopard() ? 5 : Glassy() ? 0 : 9;
    const int diameter = radius ? Px(2 * radius) : heightPx;
    RoundRect(item.hDC, rect.left, rect.top, rect.right, rect.bottom, diameter, diameter);
    SelectObject(item.hDC, oldPen);
    SelectObject(item.hDC, old);
    DeleteObject(brush);
    RECT label = rect;
    SetBkMode(item.hDC, TRANSPARENT);
    SetTextColor(item.hDC, contrast ? GetSysColor(disabled ? COLOR_GRAYTEXT : selected ? COLOR_HIGHLIGHTTEXT : COLOR_BTNTEXT) :
        disabled ? RGB(125, 125, 125) : Foreground);
    auto oldFont = SelectObject(item.hDC, panel.font);
    if (wchar_t glyph = ButtonGlyph(item.CtlID)) {
        SIZE caption{};
        GetTextExtentPoint32W(item.hDC, text, static_cast<int>(wcslen(text)), &caption);
        const int iconWidth = Px(14), gap = Px(6);
        const int left = rect.left + (widthPx - iconWidth - gap - caption.cx) / 2;
        RECT icon{ left, rect.top, left + iconWidth, rect.bottom };
        SelectObject(item.hDC, panel.icons);
        DrawTextW(item.hDC, &glyph, 1, &icon, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        SelectObject(item.hDC, panel.font);
        label.left = icon.right + gap;
        label.right = label.left + caption.cx;
    }
    DrawTextW(item.hDC, text, -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(item.hDC, oldFont);
    if (item.itemState & ODS_FOCUS) {
        label = rect;
        InflateRect(&label, -Px(2), -Px(2));
        DrawFocusRect(item.hDC, &label);
    }
    return TRUE;
}

LRESULT DrawSlider(const NMCUSTOMDRAW& draw) {
    if (HighContrast() || draw.dwDrawStage != CDDS_PREPAINT) return CDRF_DODEFAULT;
    HWND slider = draw.hdr.hwndFrom;
    RECT track{}, thumb{}, bounds{};
    SendMessageW(slider, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&track));
    SendMessageW(slider, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
    GetClientRect(slider, &bounds);
    const int widthPx = bounds.right - bounds.left;
    const int heightPx = bounds.bottom - bounds.top;
    const bool enabled = IsWindowEnabled(slider);
    const int level = static_cast<int>(SendMessageW(slider, TBM_GETPOS, 0, 0));

    if (auto* rt = BeginCanvas(widthPx, heightPx, panel.surface)) {
        auto* br = panel.canvas.brush.get();
        const float wDip = Dip(widthPx), hDip = Dip(heightPx);
        const float trackLeft = Dip(track.left), trackRight = Dip(track.right);
        const float centerY = Dip((thumb.top + thumb.bottom) / 2);
        const float center = trackLeft + (trackRight - trackLeft) * level / 100.f;
        const float halfTrack = 2.f, knob = 6.f;
        const D2D1_RECT_F rail{ trackLeft, centerY - halfTrack, trackRight, centerY + halfTrack };
        if (Leopard()) {
            br->SetColor(D2D1::ColorF(0, 0, 0, 0.55f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(rail, halfTrack, halfTrack), br);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.22f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(rail, halfTrack, halfTrack), br, 0.75f);
        } else {
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.20f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(rail, halfTrack, halfTrack), br);
        }
        if (enabled) {
            const D2D1_RECT_F fillRect{
                trackLeft, centerY - halfTrack, std::max(trackLeft + 2 * halfTrack, center), centerY + halfTrack
            };
            if (Leopard()) {
                br->SetColor(D2D1::ColorF(0.20f, 0.48f, 0.95f, 1));
                rt->FillRoundedRectangle(D2D1::RoundedRect(fillRect, halfTrack, halfTrack), br);
                br->SetColor(D2D1::ColorF(1, 1, 1, 0.35f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(fillRect.left, fillRect.top, fillRect.right, centerY), halfTrack / 2.f, halfTrack / 2.f), br);
                br->SetColor(D2D1::ColorF(0, 0, 0, 0.40f));
                rt->FillEllipse(D2D1::Ellipse({ center, centerY }, knob + 0.75f, knob + 0.75f), br);
                br->SetColor(D2D1::ColorF(0.33f, 0.60f, 1.f, 1));
                rt->FillEllipse(D2D1::Ellipse({ center, centerY }, knob, knob), br);
                br->SetColor(D2D1::ColorF(1, 1, 1, 0.65f));
                rt->DrawEllipse(D2D1::Ellipse({ center, centerY }, knob - 0.5f, knob - 0.5f), br, 0.8f);
            } else {
                br->SetColor(D2D1::ColorF(1, 1, 1, 0.92f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(fillRect, halfTrack, halfTrack), br);
                br->SetColor(D2D1::ColorF(0, 0, 0, 0.35f));
                rt->FillEllipse(D2D1::Ellipse({ center, centerY }, knob + 0.75f, knob + 0.75f), br);
                br->SetColor(D2D1::ColorF(1, 1, 1, 1));
                rt->FillEllipse(D2D1::Ellipse({ center, centerY }, knob, knob), br);
            }
        }
        if (GetFocus() == slider) {
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.45f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(1.f, 1.f, wDip - 1.f, hDip - 1.f), 4.f, 4.f), br, 1.f);
        }
        EndCanvas(draw.hdc, 0, 0, widthPx, heightPx);
        return CDRF_SKIPDEFAULT;
    }

    FillRect(draw.hdc, &bounds, panel.background);
    return CDRF_SKIPDEFAULT;
}

D2D1_RECT_F ListFrameRect() {
    if (panel.page == Page::Sound) return D2D1::RectF(12.f, 140.f, 336.f, 221.f);
    if (panel.page == Page::Apps) return D2D1::RectF(12.f, 89.f, 336.f, 181.f);
    if (panel.page == Page::Search) {
        const int rows = std::clamp(static_cast<int>(panel.searchItems.size()), 1, 7);
        return D2D1::RectF(12.f, 85.f, static_cast<float>(panel.panelW - 12), 89.f + rows * 28.f + 4.f);
    }
    if (panel.page == Page::SearchSettings) return D2D1::RectF(12.f, 87.f, 336.f, 179.f);
    return D2D1::RectF(12.f, 92.f, 336.f, 184.f);
}

void PaintContainers(HDC target) {
    RECT client{};
    GetClientRect(panel.window, &client);
    const int widthPx = client.right - client.left;
    const int heightPx = client.bottom - client.top;
    const bool contrast = HighContrast();

    HWND list = Item(Devices);
    const bool showList = list && IsWindowVisible(list);
    HWND field = Item(Password);
    bool showField = panel.promptVisible && field && IsWindowVisible(field);
    D2D1_RECT_F fieldRect = D2D1::RectF(12.f, 74.f, 336.f, 104.f);
    if (!showField && panel.page == Page::Search) {
        field = Item(SearchBox);
        showField = field && IsWindowVisible(field);
        fieldRect = D2D1::RectF(12.f, 53.f, static_cast<float>(panel.panelW - 12), 81.f);
    }
    if (!showList && !showField) return;

    const D2D1_RECT_F listBox = ListFrameRect();
    if (!contrast) {
        if (auto* rt = BeginCanvas(widthPx, heightPx, panel.surface)) {
            auto* br = panel.canvas.brush.get();
            if (showList) {
                const float rad = Leopard() ? 5.f : 9.f;
                br->SetColor(D2DColor(ChipFill(5)));
                rt->FillRoundedRectangle(D2D1::RoundedRect(listBox, rad, rad), br);
                if (Glassy()) {
                    vidro::Borda(rt, listBox, rad, 1.f, true, panel.theme == Theme::Golden ? 0.9f : 0.6f, true, 0.f);
                } else {
                    br->SetColor(D2D1::ColorF(1, 1, 1, Leopard() ? 0.24f : 0.14f));
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(
                        D2D1::RectF(listBox.left + 0.5f, listBox.top + 0.5f, listBox.right - 0.5f, listBox.bottom - 0.5f),
                        rad, rad), br, 1.f);
                }
            }
            if (showField) {
                const bool focused = GetFocus() == field;
                const float rad = ChipRadius(fieldRect.bottom - fieldRect.top);
                br->SetColor(D2DColor(ChipFill(8)));
                rt->FillRoundedRectangle(D2D1::RoundedRect(fieldRect, rad, rad), br);
                if (focused) {
                    br->SetColor(Leopard() ? D2D1::ColorF(0.33f, 0.60f, 1.f, 1.f) : D2D1::ColorF(1, 1, 1, 0.85f));
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(
                        D2D1::RectF(fieldRect.left + 0.75f, fieldRect.top + 0.75f, fieldRect.right - 0.75f, fieldRect.bottom - 0.75f), rad, rad), br, 1.5f);
                } else if (Glassy()) {
                    vidro::Borda(rt, fieldRect, rad, 1.f, true, panel.theme == Theme::Golden ? 0.9f : 0.6f, true, 0.f);
                } else {
                    br->SetColor(D2D1::ColorF(1, 1, 1, 0.25f));
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(
                        D2D1::RectF(fieldRect.left + 0.5f, fieldRect.top + 0.5f, fieldRect.right - 0.5f, fieldRect.bottom - 0.5f), rad, rad), br, 1.f);
                }
            }
            EndCanvas(target, 0, 0, widthPx, heightPx);
            return;
        }
    }

    if (showList) {
        RECT box{ Px(static_cast<int>(listBox.left)), Px(static_cast<int>(listBox.top)),
                  Px(static_cast<int>(listBox.right)), Px(static_cast<int>(listBox.bottom)) };
        FrameRect(target, &box, GetSysColorBrush(COLOR_WINDOWFRAME));
    }
    if (showField) {
        const bool focused = GetFocus() == field;
        RECT box{ Px(static_cast<int>(fieldRect.left)), Px(static_cast<int>(fieldRect.top)),
                  Px(static_cast<int>(fieldRect.right)), Px(static_cast<int>(fieldRect.bottom)) };
        FrameRect(target, &box, GetSysColorBrush(focused ? COLOR_HIGHLIGHT : COLOR_WINDOWFRAME));
    }
}

LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_TIMER: if (panel.active && (w == UpdateTimer || w == SearchTimer)) Tick(); return 0;
    case TaskDoneMsg: if (panel.active) Tick(); return 0;
    case WM_COMMAND: Command(LOWORD(w), HIWORD(w)); return 0;
    case WM_HSCROLL: ChangeLevel(w, reinterpret_cast<HWND>(l)); return 0;
    case WM_MEASUREITEM: {
        auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(l);
        if (measure->CtlID == Devices) {
            measure->itemHeight = Px(panel.page == Page::Sound ? 25 : 28);
            return TRUE;
        }
        break;
    }
    case WM_DRAWITEM: return DrawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(l));
    case WM_NOTIFY: {
        const auto& notify = *reinterpret_cast<const NMHDR*>(l);
        if (notify.idFrom == Level && notify.code == NM_CUSTOMDRAW)
            return DrawSlider(*reinterpret_cast<const NMCUSTOMDRAW*>(l));
        break;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX: {
        HDC dc = reinterpret_cast<HDC>(w);
        HWND item = reinterpret_cast<HWND>(l);
        if (HighContrast()) break;
        if (message == WM_CTLCOLOREDIT) {
            SetTextColor(dc, Foreground);
            SetBkColor(dc, ChipFill(8));
            return reinterpret_cast<LRESULT>(panel.fieldBrush ? panel.fieldBrush : panel.background);
        }
        if (message == WM_CTLCOLORLISTBOX) {
            SetTextColor(dc, Foreground);
            SetBkColor(dc, ChipFill(5));
            return reinterpret_cast<LRESULT>(panel.listBrush ? panel.listBrush : panel.background);
        }
        SetTextColor(dc, item == panel.status || item == panel.summary || item == panel.percent ? Secondary : Foreground);
        SetBkColor(dc, panel.surface);
        return reinterpret_cast<LRESULT>(panel.background);
    }
    case WM_ERASEBKGND: {
        RECT rect{};
        GetClientRect(window, &rect);
        FillRect(reinterpret_cast<HDC>(w), &rect, HighContrast() ?
            GetSysColorBrush(COLOR_WINDOW) : panel.background);
        return 1;
    }
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        PaintContainers(dc);
        EndPaint(window, &ps);
        return 0;
    }
    case WM_ACTIVATE:
        if (LOWORD(w) == WA_INACTIVE && panel.active && !panel.modalOpen) ilha::QuickDeactivated();
        return 0;
    case WM_CLOSE: ilha::CloseQuickControls(); return 0;
    case WM_DESTROY:
        ReleaseCanvas();
        if (panel.background) { DeleteObject(panel.background); panel.background = nullptr; }
        if (panel.fieldBrush) { DeleteObject(panel.fieldBrush); panel.fieldBrush = nullptr; }
        if (panel.listBrush) { DeleteObject(panel.listBrush); panel.listBrush = nullptr; }
        if (panel.font) { DeleteObject(panel.font); panel.font = nullptr; }
        if (panel.heading) { DeleteObject(panel.heading); panel.heading = nullptr; }
        if (panel.support) { DeleteObject(panel.support); panel.support = nullptr; }
        if (panel.icons) { DeleteObject(panel.icons); panel.icons = nullptr; }
        return 0;
    case WM_DPICHANGED: return 0; // Repositioned against the notch's DPI and monitor.
    }
    return DefWindowProcW(window, message, w, l);
}

winrt::com_ptr<IDWriteTextFormat> CreateFormat(float size, DWRITE_FONT_WEIGHT weight,
                                               DWRITE_TEXT_ALIGNMENT align, bool icons = false) {
    winrt::com_ptr<IDWriteTextFormat> tf;
    if (!ui::dw) return tf;
    const wchar_t* face = icons ? ui::iconFamily.c_str() : Leopard() ? L"Lucida Sans Unicode" : ui::family.c_str();
    if (!icons && Leopard()) {
        size -= 0.5f;
        if (weight >= DWRITE_FONT_WEIGHT_SEMI_BOLD) weight = DWRITE_FONT_WEIGHT_BOLD;
    }
    if (FAILED(ui::dw->CreateTextFormat(face, nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, size, L"pt-br", tf.put()))) {
        if (!icons && Leopard())
            ui::dw->CreateTextFormat(ui::family.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                     DWRITE_FONT_STRETCH_NORMAL, size, L"pt-br", tf.put());
    }
    if (!tf) return tf;
    tf->SetTextAlignment(align);
    tf->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    tf->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    if (!icons) {
        winrt::com_ptr<IDWriteInlineObject> ellipsis;
        if (SUCCEEDED(ui::dw->CreateEllipsisTrimmingSign(tf.get(), ellipsis.put()))) {
            DWRITE_TRIMMING trimming{ DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0 };
            tf->SetTrimming(&trimming, ellipsis.get());
        }
    }
    return tf;
}

void RebuildFonts(UINT dpi, Theme theme) {
    if (panel.font) DeleteObject(panel.font);
    if (panel.heading) DeleteObject(panel.heading);
    if (panel.support) DeleteObject(panel.support);
    if (panel.icons) DeleteObject(panel.icons);
    panel.dpi = dpi;
    panel.theme = theme;
    const bool leopard = theme == Theme::Leopard;
    const auto family = leopard ? L"Lucida Sans Unicode" : ui::family.c_str();
    panel.font = CreateFontW(-Px(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, family);
    panel.heading = CreateFontW(-Px(14), 0, 0, 0, leopard ? FW_BOLD : FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, family);
    panel.support = CreateFontW(-Px(11), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, family);
    panel.icons = CreateFontW(-Px(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, ui::iconFamily.c_str());

    panel.canvas.tfBody = CreateFormat(12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    panel.canvas.tfChip = CreateFormat(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    panel.canvas.tfSupport = CreateFormat(11.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    panel.canvas.tfIcon = CreateFormat(13.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, true);
}

void RebuildBrushes(COLORREF surface) {
    if (panel.background) DeleteObject(panel.background);
    if (panel.fieldBrush) DeleteObject(panel.fieldBrush);
    if (panel.listBrush) DeleteObject(panel.listBrush);
    panel.surface = surface;
    panel.background = CreateSolidBrush(surface);
    panel.fieldBrush = CreateSolidBrush(ChipFill(8));
    panel.listBrush = CreateSolidBrush(ChipFill(5));
}

bool EnsureWindow(HWND owner) {
    if (panel.window) return true;
    auto instance = GetModuleHandleW(nullptr);
    INITCOMMONCONTROLSEX controls{ sizeof(controls), ICC_BAR_CLASSES };
    InitCommonControlsEx(&controls);
    WNDCLASSW cls{};
    cls.hInstance = instance;
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.lpfnWndProc = Proc;
    cls.lpszClassName = ClassName;
    if (!RegisterClassW(&cls) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
    panel.window = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_CONTROLPARENT | WS_EX_LAYERED, ClassName, L"Notch Quick Controls",
        WS_POPUP | WS_CLIPCHILDREN, 0, 0, 0, 0, owner, nullptr, instance, nullptr);
    if (panel.window) SetLayeredWindowAttributes(panel.window, 0, 255, LWA_ALPHA);
    return panel.window != nullptr;
}
}

void Warm(HWND owner) {
    if (!EnsureWindow(owner)) return;
    const UINT dpi = std::max<UINT>(96, GetDpiForWindow(owner));
    if (!panel.background) RebuildBrushes(RGB(0, 0, 0));
    if (!panel.font || dpi != panel.dpi) RebuildFonts(dpi, Theme::Sequoia);
    if (BeginCanvas(Px(PanelWidth), Px(PanelHeight), panel.surface)) {
        panel.canvas.rt->EndDraw();
    }
    WarmSearchCache();
}

PanelSize DesiredSize() {
    if (!panel.active && panel.requestedSearch) return { SearchWidth, 356 };
    return { panel.panelW, panel.panelH };
}

void OpenSearch(HWND owner) {
    if (!EnsureWindow(owner)) return;
    panel.focusSearchPending = true;
    panel.searchDirectMode = true;
    if (!panel.active) {
        panel.requestedSearch = true;
    } else {
        if (panel.page != Page::Search) SetupPage(Page::Search);
        if (IsWindowVisible(panel.window) && panel.alpha > 0) {
            panel.focusSearchPending = false;
            SetForegroundWindow(panel.window);
            if (HWND box = Item(SearchBox)) {
                SetFocus(box);
                SendMessageW(box, EM_SETSEL, 0, -1);
            }
        }
    }
}

void Show(HWND owner, float offset, COLORREF surface, Theme theme,
          float clipWidth, float clipHeight, float cornerRadius, float opacity) {
    if (!EnsureWindow(owner)) return;
    const bool surfaceChanged = !panel.background || panel.surface != surface;
    if (surfaceChanged) RebuildBrushes(surface);

    const UINT dpi = std::max<UINT>(96, GetDpiForWindow(owner));
    const bool themeChanged = theme != panel.theme;
    const bool leopardChanged = (theme == Theme::Leopard) != Leopard();
    if (!panel.active || dpi != panel.dpi || leopardChanged) {
        const Page restore = panel.requestedSearch ? Page::Search : (panel.active ? panel.page : Page::Overview);
        panel.requestedSearch = false;
        if (!panel.font || dpi != panel.dpi || leopardChanged) RebuildFonts(dpi, theme);
        else panel.theme = theme;
        panel.active = true;
        SetupPage(restore);
        SetTimer(panel.window, UpdateTimer, 100, nullptr);
        Tick();
    } else if (themeChanged || surfaceChanged) {
        panel.theme = theme;
        RedrawWindow(panel.window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    const BYTE targetAlpha = static_cast<BYTE>(std::lround(std::clamp(opacity, 0.f, 1.f) * 255.f));
    if (targetAlpha != panel.alpha) {
        panel.alpha = targetAlpha;
        SetLayeredWindowAttributes(panel.window, 0, panel.alpha, LWA_ALPHA);
    }

    RECT bounds{};
    GetWindowRect(owner, &bounds);
    const int x = bounds.left + (bounds.right - bounds.left - Px(panel.panelW)) / 2;
    const int y = bounds.top + static_cast<int>(offset * dpi / 96.f + .5f);
    if (!IsWindowVisible(panel.window) || [](HWND window, int x, int y, int w, int h) {
        RECT current{};
        GetWindowRect(window, &current);
        return current.left != x || current.top != y || current.right - current.left != w || current.bottom - current.top != h;
    }(panel.window, x, y, Px(panel.panelW), Px(panel.panelH)))
        SetWindowPos(panel.window, HWND_TOPMOST, x, y, Px(panel.panelW), Px(panel.panelH), SWP_NOACTIVATE | SWP_SHOWWINDOW);

    if (clipWidth >= 0.f && clipHeight >= 0.f && (clipWidth < panel.panelW || clipHeight < panel.panelH)) {
        const int insetX = static_cast<int>(std::ceil(std::max(0.f, (panel.panelW - clipWidth) * 0.5f) * dpi / 96.f));
        const int left = std::min(Px(panel.panelW) / 2, insetX);
        const int right = std::max(left, Px(panel.panelW) - insetX);
        const int bottom = std::clamp(static_cast<int>(std::floor(clipHeight * dpi / 96.f)), 0, Px(panel.panelH));
        const int arc = std::max(0, static_cast<int>(std::lround(2.f * cornerRadius * dpi / 96.f)));
        SetWindowRgn(panel.window, CreateRoundRectRgn(left, -Px(24), right + 1, bottom + 1, arc, arc), TRUE);
        panel.clipped = true;
    } else if (panel.clipped) {
        SetWindowRgn(panel.window, nullptr, TRUE);
        panel.clipped = false;
    }

    if (panel.focusSearchPending && panel.page == Page::Search && panel.alpha > 0 && IsWindowVisible(panel.window)) {
        panel.focusSearchPending = false;
        SetForegroundWindow(panel.window);
        if (HWND box = Item(SearchBox)) {
            SetFocus(box);
            SendMessageW(box, EM_SETSEL, 0, -1);
        }
    }
}

void Suspend() {
    if (panel.active && panel.window && IsWindowVisible(panel.window))
        ShowWindow(panel.window, SW_HIDE);
}

void Hide() {
    if (!panel.active) return;
    panel.active = false;
    panel.panelW = PanelWidth;
    panel.panelH = PanelHeight;
    panel.requestedSearch = false;
    panel.focusSearchPending = false;
    panel.searchDirectMode = false;
    panel.capturingHotkey = false;
    CancelJob();
    ClearField();
    if (panel.promptVisible) Write(panel.summary, L"");
    panel.network.reset();
    panel.hotspot = {};
    panel.statusHoldUntil = 0;
    panel.remember = false;
    if (panel.clipped) {
        SetWindowRgn(panel.window, nullptr, FALSE);
        panel.clipped = false;
    }
    ShowWindow(panel.window, SW_HIDE);
    KillTimer(panel.window, UpdateTimer);
    KillTimer(panel.window, SearchTimer);
    panel.wifi.rows.clear(); panel.wifi.rows.shrink_to_fit();
    panel.bluetooth.clear(); panel.bluetooth.shrink_to_fit();
    panel.outputs.clear(); panel.outputs.shrink_to_fit();
    panel.apps.clear(); panel.apps.shrink_to_fit();
    panel.filteredApps.clear(); panel.filteredApps.shrink_to_fit();
    panel.searchItems.clear(); panel.searchItems.shrink_to_fit();
    panel.fileItems.clear(); panel.fileItems.shrink_to_fit();
    panel.browsers.clear(); panel.browsers.shrink_to_fit();
    panel.listRows.clear(); panel.listRows.shrink_to_fit();
    panel.searchQuery.clear(); panel.searchQuery.shrink_to_fit();
    panel.lastFilesQuery.clear(); panel.lastFilesQuery.shrink_to_fit();
    ReleaseSurface();
    _heapmin();
}

bool InUse() {
    if (!panel.active || (!IsWindowVisible(panel.window) && !Busy())) return false;
    if (Busy() || panel.promptVisible || panel.modalOpen) return true;
    if (HWND fg = GetForegroundWindow(); fg && GetWindow(fg, GW_OWNER) == panel.window) return true;
    POINT cursor{};
    RECT bounds{};
    return IsWindowVisible(panel.window) && GetCursorPos(&cursor) &&
        GetWindowRect(panel.window, &bounds) && PtInRect(&bounds, cursor);
}

bool Focused() {
    if (!panel.active || !IsWindowVisible(panel.window)) return false;
    HWND fg = GetForegroundWindow();
    return fg == panel.window || IsChild(panel.window, fg);
}

bool Translate(MSG& message) {
    if (!panel.active || (message.hwnd != panel.window && !IsChild(panel.window, message.hwnd))) return false;
    if (message.message == WM_KEYDOWN || message.message == WM_SYSKEYDOWN || message.message == WM_CHAR)
        ilha::TouchQuickControls();
    if (panel.page == Page::SearchSettings && panel.capturingHotkey &&
        (message.message == WM_KEYDOWN || message.message == WM_SYSKEYDOWN)) {
        const UINT vk = static_cast<UINT>(message.wParam);
        if (vk == VK_ESCAPE) {
            panel.capturingHotkey = false;
            UpdateHotkeyButtons();
            Status(L"Shortcut capture canceled.");
            return true;
        }
        if (vk == VK_CONTROL || vk == VK_SHIFT || vk == VK_MENU || vk == VK_LWIN || vk == VK_RWIN ||
            vk == VK_LCONTROL || vk == VK_RCONTROL || vk == VK_LSHIFT || vk == VK_RSHIFT ||
            vk == VK_LMENU || vk == VK_RMENU) {
            return true;
        }
        UINT mod = 0;
        if (GetKeyState(VK_CONTROL) < 0) mod |= MOD_CONTROL;
        if (GetKeyState(VK_MENU) < 0) mod |= MOD_ALT;
        if (GetKeyState(VK_SHIFT) < 0) mod |= MOD_SHIFT;
        if (!mod) {
            Status(L"Include Ctrl, Alt, or Shift with your key.");
            return true;
        }
        std::wstring msg;
        SetSearchHotkey(mod, vk, msg);
        panel.capturingHotkey = false;
        UpdateHotkeyButtons();
        Status(msg);
        return true;
    }
    if (message.message == WM_KEYDOWN && message.wParam == VK_ESCAPE) {
        if (panel.promptVisible) CancelPrompt();
        else if (panel.page == Page::Search) {
            if (!panel.searchQuery.empty()) {
                if (HWND box = Item(SearchBox)) {
                    SetWindowTextW(box, L"");
                    SetFocus(box);
                }
            } else if (panel.searchDirectMode) {
                panel.searchDirectMode = false;
                ilha::DismissQuickControls();
            } else {
                SetupPage(Page::Overview);
            }
        }
        else if (panel.page == Page::SearchSettings) SetupPage(Page::Search);
        else if (panel.page != Page::Overview) SetupPage(Page::Overview);
        else ilha::CloseQuickControls();
        return true;
    }
    if (message.message == WM_KEYDOWN && message.wParam == 'T' &&
        panel.page == Page::Search && !panel.promptVisible &&
        (GetKeyState(VK_CONTROL) < 0) && (GetKeyState(VK_MENU) >= 0)) {
        ExecuteSelectedTerminal();
        return true;
    }
    if (message.message == WM_KEYDOWN && message.wParam == VK_RETURN) {
        if (panel.promptVisible && GetFocus() != Item(Cancel)) {
            SubmitPrompt();
            return true;
        }
        if (panel.page == Page::Search && !panel.promptVisible) {
            HWND focus = GetFocus();
            if (focus == Item(SearchBox) || focus == Item(Devices)) {
                ExecuteSelectedSearch();
                return true;
            }
        }
    }
    return IsDialogMessageW(panel.window, &message) != FALSE;
}

}
