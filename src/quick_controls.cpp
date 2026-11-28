#define NOMINMAX
#include "quick_controls.h"
#include "quick_devices.h"
#include "quick_search.h"
#include "shell/shell.h"
#include "comum/vidro.h"
#include "comum/vector_icons.h"
#include <commdlg.h>

#include <commctrl.h>
#include <d2d1.h>
#include <dwrite.h>
#include <uxtheme.h>
#include <windowsx.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cwctype>
#include <functional>
#include <future>
#include <malloc.h>
#include <map>
#include <memory>
#include <set>
#include <string_view>
#include <thread>

namespace quick {
namespace {
using namespace std::chrono_literals;
using namespace winrt::Windows::Devices::Radios;

constexpr wchar_t ClassName[] = L"WacOSNotchQuickControls";
constexpr COLORREF Foreground = RGB(255, 255, 255);
constexpr COLORREF Secondary = RGB(154, 160, 170);
constexpr UINT_PTR UpdateTimer = 1;
constexpr UINT_PTR SearchTimer = 2;
constexpr UINT TaskDoneMsg = WM_APP + 1;
constexpr UINT AnimFrameMsg = WM_APP + 2;
constexpr int OverviewWidth = 244;
constexpr int OverviewHeight = 164;
constexpr int OverviewGutter = 12;
constexpr int CustomizeWidth = 102;
constexpr UINT WifiOff = 1000, BluetoothOff = 1001, ChevronRight = 1002;
enum class Page { Overview, Wifi, Bluetooth, Sound, Display, Notch, Search, SearchSettings, Layout };
enum Control {
    Back = 100, WifiTab, BluetoothTab, SoundTab, DisplayTab, NotchTab, SearchTab, Timer, Shelf,
    Prev, Play, Next, Lyrics, RadioToggle, Refresh, Devices, Primary, Settings,
    Password, Remember, Submit, Cancel, Level, Mute, Themes, AutoHide,
    StyleNotch, StylePill, StyleActivity,
    SearchSettingsBtn, ClickThroughToggle, TransparencyToggle, SearchBox, SearchBrowserBtn, HotkeyPreset1, HotkeyPreset2, HotkeyCapture,
    BrowseBrowser, FallbackEngine, OpenTerminal, HotspotToggle, HomeShortcut, ClipboardShortcut,
    SystemShortcut, Customize, ResetLayout,
    StatusText = 200, PercentText = 201, LayoutFirst = 300
};

enum class ButtonRole {
    SecondaryPill,
    PrimaryCta,
    BackCircle,
    ToggleCard,
    Segment,
    SettingsRow,
    CheckboxRow,
    MutePill,
    EditorTile
};

struct OverviewAction {
    Control id{};
    const wchar_t* name{};
};

struct OverviewGroup {
    int x, y, width, height;
    std::array<OverviewAction, 5> actions;

    int Count() const {
        return static_cast<int>(std::count_if(actions.begin(), actions.end(),
            [](const auto& action) { return action.name != nullptr; }));
    }
};

constexpr std::array<OverviewAction, ButtonLayout::Keys.size()> Actions{{
    { HomeShortcut, L"Home" }, { Timer, L"Timer" }, { ClipboardShortcut, L"Clipboard history" },
    { Shelf, L"Shelf" }, { SystemShortcut, L"System statistics" }, { WifiTab, L"Wi-Fi" },
    { BluetoothTab, L"Bluetooth" }, { HotspotToggle, L"Hotspot" }, { SoundTab, L"Sound" },
    { DisplayTab, L"Display" }, { SearchTab, L"Search apps and files" }, { NotchTab, L"Notch settings" },
    { Prev, L"Previous track" }, { Play, L"Play or pause" }, { Next, L"Next track" }, { Lyrics, L"Lyrics" }
}};

const OverviewAction& Info(Action action) { return Actions[static_cast<std::size_t>(action)]; }
ButtonLayout& Layout() {
    static auto layout = ButtonLayout::Load(shell::Setting(L"button_layout", L""));
    return layout;
}

constexpr int PageGutter = 16;
constexpr int RightEdge = PanelWidth - PageGutter;
constexpr int CardWidth = PanelWidth - 2 * PageGutter;
constexpr int CardFillPct = 6;
constexpr int LayoutX = 20, LayoutColumn = 53, LayoutRow = 48, HeaderY = 82, ControlsY = 160;
constexpr std::size_t GridColumns = 6;
constexpr wchar_t LayoutHelp[] = L"Ctrl + ←/→ to reorder  ·  Ctrl + ↑/↓ to move between sections";
int LayoutControlRows() { return static_cast<int>((Layout().controls.size() + GridColumns - 1) / GridColumns); }
int LayoutHeight() { return ControlsY + LayoutControlRows() * LayoutRow + 36; }

constexpr int SearchFieldTop = 58, SearchFieldHeight = 36, SearchListTop = 102;
constexpr int SearchRowHeight = 38, SearchMaxRows = 5;
constexpr int SearchFooterHeight = 40;

struct LayoutDrop {
    bool header;
    std::size_t index;
    int row;
    bool allowed;

    bool operator==(const LayoutDrop&) const = default;
};

struct LayoutDrag {
    Action action;
    POINT origin;
    bool moving = false;
    std::optional<LayoutDrop> drop;
};

struct Secret {
    std::wstring value;
    ~Secret() { ClearSecret(value); }
};
using Completion = std::function<void()>;

struct ListRow {
    std::wstring title, detail, tag;
    wchar_t glyph = 0;
    bool active = false;
    bool secured = false;
    int accentKind = 0; // 0=neutral, 1=blue(web/bt), 2=green(active/math), 3=amber(folder), 4=purple(app)
};

struct ControlAnim {
    float hover = 0.f, press = 0.f, toggle = 0.f;
    float targetHover = 0.f, targetPress = 0.f, targetToggle = 0.f;
    bool init = false;
};

struct RowAnim {
    float hover = 0.f, target = 0.f;
    bool init = false;
};

struct IconCache {
    winrt::com_ptr<ID2D1StrokeStyle> stroke;
    std::map<std::string_view, winrt::com_ptr<ID2D1PathGeometry>> paths;
};

struct Canvas {
    HDC mem{};
    HBITMAP dib{};
    int w = 0, h = 0;
    winrt::com_ptr<ID2D1Factory> factory;
    IconCache icons;
    winrt::com_ptr<ID2D1DCRenderTarget> rt;
    winrt::com_ptr<ID2D1SolidColorBrush> brush;
    winrt::com_ptr<IDWriteTextFormat> tfBody, tfChip, tfSupport, tfIcon, tfTile, tfRowTitle, tfRowSub, tfBadge, tfSection;
};

struct Panel {
    HWND tooltip{};
    HWND window{}, title{}, summary{}, status{}, percent{};
    HFONT font{}, heading{}, support{}, icons{}, sectionFont{}, percentFont{};
    HBRUSH background{}, fieldBrush{}, listBrush{};
    COLORREF surface = RGB(0, 0, 0);
    Theme theme = Theme::Sequoia;
    int activeStyle = StyleNotch;
    int hoverRow = -1;
    int panelW = OverviewWidth, panelH = OverviewHeight;
    int searchLayoutW = 0, searchLayoutH = 0;
    UINT dpi = 96;
    Page page = Page::Overview;
    bool active = false, refresh = false, promptVisible = false;
    bool remember = false, modalOpen = false, clipped = false;
    bool wifiFollowUpScan = false;
    bool radioTarget = false, focusSearchPending = false, toggleHotspotPending = false;
    bool promptHasInput = false;
    std::optional<Page> requestedPage;
    std::optional<LayoutDrag> drag;
    bool searchDirectMode = false, capturingHotkey = false;
    BYTE alpha = 255;
    double pageFadeStart = 0, animAt = 0;
    float outerOpacity = 1.f, pageAlphaFactor = 1.f;
    bool animClockOn = false, suppressPageFade = true;
    RECT clipRgnRect{};
    int clipRgnArc = -1;
    std::map<UINT, ControlAnim> controlAnims;
    std::map<int, RowAnim> rowAnims;
    RadioState radio = RadioState::Unknown;
    RadioState wifiOverviewRadio = RadioState::Unknown;
    RadioState btOverviewRadio = RadioState::Unknown;
    std::optional<Network> network;
    std::shared_ptr<PairPrompt> pairing;
    std::shared_ptr<std::atomic_bool> cancel;
    std::future<Completion> task;
    winrt::Windows::Foundation::IAsyncOperation<RadioAccessStatus> radioAccess{nullptr};
    WifiList wifi;
    std::vector<Device> bluetooth;
    std::vector<AudioOutput> outputs;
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
    std::vector<HWND> sectionLabels;
    std::vector<OverviewGroup> overviewGroups;
    Canvas canvas;
};
Panel panel;

void SetupPage(Page page);
bool LayoutPointer(HWND button, UINT message, LPARAM l);
void FinishLayoutDrag();
void StartAnimClock();
void StopAnimClock();
void SyncAlpha();
void StepAnimations();

void BuildOverviewGroups() {
    const auto& controls = Layout().controls;
    const int shortcuts = std::clamp(static_cast<int>(controls.size()) - 9, 1, 4);
    const struct { int x, y, w, h, capacity; } slots[] = {
        { 12, 8, 132, 38, 3 }, { 152, 8, 80, 38, 2 }, { 12, 54, 220, 34, shortcuts },
        { 12, 96, 172, 38, 3 }, { 192, 96, 40, 38, 1 }, { 12, 142, 220, 34, 4 }
    };
    std::size_t index = 0;
    panel.overviewGroups.clear();
    for (const auto& slot : slots) {
        if (index == controls.size()) break;
        OverviewGroup group{ slot.x, slot.y, slot.w, slot.h, {} };
        for (int i = 0; i < slot.capacity && index < controls.size(); ++i)
            group.actions[i] = Info(controls[index++]);
        panel.overviewGroups.push_back(group);
    }
}

int OverviewPanelHeight() {
    if (panel.overviewGroups.empty()) BuildOverviewGroups();
    return panel.overviewGroups.size() > 5 ? 214 : OverviewHeight + 8;
}

int SearchPageHeight(int rowCount) {
    const int listH = std::clamp(rowCount, 1, SearchMaxRows) * SearchRowHeight;
    const int btnY = SearchListTop + listH + 18;
    return btnY + SearchFooterHeight;
}

PanelSize PageDimensions(Page page) {
    switch (page) {
    case Page::Overview: return { OverviewWidth, OverviewPanelHeight() };
    case Page::Wifi:
    case Page::Bluetooth: return { PanelWidth, PanelHeight };
    case Page::Sound: return { PanelWidth, 310 };
    case Page::Display: return { PanelWidth, 182 };
    case Page::Notch: return { PanelWidth, 442 };
    case Page::Search: return { SearchWidth, SearchPageHeight(panel.searchItems.empty() ? SearchMaxRows : static_cast<int>(panel.searchItems.size())) };
    case Page::SearchSettings: return { PanelWidth, 314 };
    case Page::Layout: return { PanelWidth, LayoutHeight() };
    }
    return { PanelWidth, PanelHeight };
}

int Px(int pt) { return MulDiv(pt, panel.dpi, 96); }
float Dip(int px) { return px * 96.f / panel.dpi; }
bool Leopard() { return panel.theme == Theme::Leopard; }
bool Glassy() { return panel.theme == Theme::Tahoe || panel.theme == Theme::Golden; }
HWND Item(Control id) { return GetDlgItem(panel.window, id); }
void Write(HWND window, const std::wstring& text) {
    if (!window) return;
    wchar_t previous[512]{};
    GetWindowTextW(window, previous, static_cast<int>(std::size(previous)));
    if (text != previous) {
        SetWindowTextW(window, text.c_str());
        InvalidateRect(window, nullptr, FALSE);
    }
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

D2D1_COLOR_F LerpColor(D2D1_COLOR_F a, D2D1_COLOR_F b, float t) {
    t = std::clamp(t, 0.f, 1.f);
    return D2D1::ColorF(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t,
                        a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t);
}

float CardRadius() { return Leopard() ? 6.f : panel.theme == Theme::Golden ? 14.f : 12.f; }
float ChipRadius(float heightDip) {
    if (Leopard()) return 5.f;
    if (Glassy()) return heightDip / 2.f;
    return 9.f;
}

D2D1_COLOR_F AccentBlue() {
    return Leopard() ? D2D1::ColorF(0.22f, 0.52f, 0.96f, 1.f) : D2D1::ColorF(0.04f, 0.52f, 1.0f, 1.f);
}

D2D1_COLOR_F AccentGreen() {
    return D2D1::ColorF(0.19f, 0.82f, 0.35f, 1.f);
}

D2D1_COLOR_F AccentAmber() {
    return D2D1::ColorF(1.0f, 0.62f, 0.04f, 1.f);
}

D2D1_COLOR_F AccentPurple() {
    return D2D1::ColorF(0.69f, 0.32f, 0.87f, 1.f);
}

D2D1_COLOR_F AccentRed() {
    return D2D1::ColorF(1.0f, 0.27f, 0.23f, 1.f);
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
    panel.canvas.tfTile = nullptr;
    panel.canvas.tfRowTitle = nullptr;
    panel.canvas.tfRowSub = nullptr;
    panel.canvas.tfBadge = nullptr;
    panel.canvas.tfSection = nullptr;
    panel.canvas.icons = {};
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

void DrawCard(ID2D1DCRenderTarget* rt, ID2D1SolidColorBrush* br, D2D1_RECT_F r, float rad,
              int fillPct = CardFillPct, float borderAlpha = 0.15f, bool highlighted = false) {
    const auto rr = D2D1::RoundedRect(r, rad, rad);
    br->SetColor(D2DColor(ChipFill(fillPct)));
    rt->FillRoundedRectangle(rr, br);
    if (Glassy()) {
        vidro::Borda(rt, r, rad, 1.f, true, panel.theme == Theme::Golden ? 0.9f : 0.6f, true, highlighted ? 0.8f : 0.f);
    } else {
        br->SetColor(highlighted ? D2D1::ColorF(0.45f, 0.72f, 1.f, 0.72f)
                                 : D2D1::ColorF(1, 1, 1, Leopard() ? std::max(borderAlpha, 0.22f) : borderAlpha));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f),
            std::max(0.f, rad - 0.5f), std::max(0.f, rad - 0.5f)), br, 1.f);
    }
}

void DrawChip(ID2D1DCRenderTarget* rt, ID2D1SolidColorBrush* br, D2D1_RECT_F r, float rad,
              float hoverBlend, float pressBlend, float selectBlend) {
    hoverBlend = std::clamp(hoverBlend, 0.f, 1.f);
    pressBlend = std::clamp(pressBlend, 0.f, 1.f);
    selectBlend = std::clamp(selectBlend, 0.f, 1.f);
    auto rr = D2D1::RoundedRect(r, rad, rad);
    if (Leopard()) {
        const float normalAlpha = 0.09f + 0.06f * hoverBlend + 0.07f * pressBlend;
        const auto fill = selectBlend > 0.005f
            ? LerpColor(D2D1::ColorF(1, 1, 1, normalAlpha), D2D1::ColorF(0.16f, 0.42f, 0.92f, 1.f), selectBlend)
            : D2D1::ColorF(1, 1, 1, normalAlpha);
        br->SetColor(fill);
        rt->FillRoundedRectangle(rr, br);
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.10f + 0.20f * selectBlend));
        rt->FillRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(r.left + 1, r.top + 1, r.right - 1, (r.top + r.bottom) / 2),
            std::max(0.f, rad - 1), std::max(0.f, rad - 1)), br);
        br->SetColor(LerpColor(D2D1::ColorF(1, 1, 1, 0.26f), D2D1::ColorF(0, 0, 0, 0.50f), selectBlend));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), rad, rad),
            br, 1.f - 0.25f * selectBlend);
        return;
    }
    const float lift = std::max(hoverBlend, selectBlend);
    const float restAlpha = 0.09f + 0.07f * lift;
    const float alpha = restAlpha + (0.22f - restAlpha) * pressBlend;
    br->SetColor(D2D1::ColorF(1, 1, 1, alpha));
    rt->FillRoundedRectangle(rr, br);
    if (Glassy()) {
        const float strength = panel.theme == Theme::Golden ? 0.9f : 0.6f;
        vidro::Borda(rt, r, rad, 1.f, true, strength, true, std::max({ hoverBlend, pressBlend, selectBlend }));
        if (selectBlend > 0.01f) {
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.24f * selectBlend));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f),
                std::max(0.f, rad - 0.5f), std::max(0.f, rad - 0.5f)), br, 1.f);
        }
    } else {
        const float borderAlpha = 0.11f + 0.17f * selectBlend + 0.04f * hoverBlend * (1.f - selectBlend);
        br->SetColor(D2D1::ColorF(1, 1, 1, borderAlpha));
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
    case SearchTab: return 0xE721;
    case SearchSettingsBtn: return 0xE713;
    case Timer: return 0xE916;
    case Shelf: return 0xE7B8;
    case OpenTerminal: return 0xE756;
    case HotspotToggle: return 0xE704;
    default: return L'\0';
    }
}

// SVG path data in a 24 by 24 viewBox. The same outlines work across themes and DPI scales.
std::string_view ButtonPath(UINT id, bool lyricsEnabled = false) {
    switch (id) {
    case Back: return "M 15 5 L 8 12 L 15 19";
    case ChevronRight: return "M 9 6 L 15 12 L 9 18";
    case HomeShortcut: return "M 3 11 L 12 3 L 21 11 M 5 9 L 5 21 L 10 21 L 10 15 L 14 15 L 14 21 L 19 21 L 19 9";
    case ClipboardShortcut: return "M 8 5 L 5 5 L 5 21 L 19 21 L 19 5 L 16 5 M 8 3 L 16 3 L 16 7 L 8 7 Z M 8 12 L 16 12 M 8 16 L 14 16";
    case SystemShortcut: return "M 3 4 L 21 4 L 21 20 L 3 20 Z M 6 13 L 9 13 L 11 8 L 14 16 L 16 12 L 18 12";
    case Customize: return "M 3 5 L 8 5 L 8 10 L 3 10 Z M 16 14 L 21 14 L 21 19 L 16 19 Z M 11 7 L 19 7 L 19 10 M 13 17 L 5 17 L 5 14";
    case ResetLayout: return ButtonPath(Refresh);
    case WifiTab: return "M 3 8 Q 12 0 21 8 M 6 12 Q 12 7 18 12 M 9 16 Q 12 13 15 16 M 12 20 L 12 20.1";
    case RadioToggle:
        return ButtonPath(panel.radio == RadioState::Off ? (panel.page == Page::Wifi ? WifiOff : BluetoothOff)
                                                         : (panel.page == Page::Wifi ? WifiTab : BluetoothTab));
    case WifiOff: return "M 3 8 Q 12 0 21 8 M 6 12 Q 12 7 18 12 M 9 16 Q 12 13 15 16 M 12 20 L 12 20.1 M 3 3 L 21 21";
    case BluetoothTab: return "M 5 6 L 19 18 L 12 22 L 12 2 L 19 6 L 5 18";
    case BluetoothOff: return "M 5 6 L 19 18 L 12 22 L 12 2 L 19 6 L 5 18 M 3 3 L 21 21";
    case HotspotToggle: return "M 12 13 L 12 21 M 9 21 L 15 21 M 12 10 L 12 10.2 M 8 6 Q 4 10 8 14 M 16 6 Q 20 10 16 14 M 5 3 Q -2 10 5 17 M 19 3 Q 26 10 19 17";
    case SoundTab:
    case Mute:
        return id == Mute && panel.audio.muted
            ? "M 3 9 L 7 9 L 12 5 L 12 19 L 7 15 L 3 15 Z M 16 9 L 22 15 M 22 9 L 16 15"
            : "M 3 9 L 7 9 L 12 5 L 12 19 L 7 15 L 3 15 Z M 16 8 Q 20 12 16 16 M 19 5 Q 25 12 19 19";
    case DisplayTab: return "M 3 4 L 21 4 L 21 17 L 3 17 Z M 12 17 L 12 21 M 7 21 L 17 21";
    case NotchTab:
    case StyleNotch: return "M 3 5 L 21 5 M 6 5 L 6 11 Q 6 14 9 14 L 15 14 Q 18 14 18 11 L 18 5";
    case StylePill: return "M 7 8 L 17 8 Q 21 8 21 12 Q 21 16 17 16 L 7 16 Q 3 16 3 12 Q 3 8 7 8 Z";
    case StyleActivity: return "M 2 12 L 6 12 L 9 5 L 13 19 L 16 12 L 22 12";
    case SearchTab: return "M 17 10 Q 17 17 10 17 Q 3 17 3 10 Q 3 3 10 3 Q 17 3 17 10 Z M 15 15 L 21 21";
    case Timer: return "M 20 13 Q 20 21 12 21 Q 4 21 4 13 Q 4 5 12 5 Q 20 5 20 13 Z M 9 2 L 15 2 M 12 8 L 12 13 L 16 15";
    case Shelf: return "M 3 14 L 6 6 L 18 6 L 21 14 L 21 20 L 3 20 Z M 3 14 L 8 14 L 10 17 L 14 17 L 16 14 L 21 14";
    case Prev: return vector_icons::Previous;
    case Play: return ilha::MediaPlaying() ? vector_icons::Pause : vector_icons::Play;
    case Next: return vector_icons::Next;
    case Lyrics:
        return lyricsEnabled
            ? "M 3 6 L 21 6 L 21 18 L 3 18 Z M 6 10 L 10 10 M 13 10 L 18 10 M 6 14 L 18 14"
            : "M 3 6 L 21 6 L 21 18 L 3 18 Z M 3 3 L 21 21";
    case Refresh: return "M 20 10 Q 18 3 12 3 Q 4 3 4 12 Q 4 21 12 21 Q 17 21 20 16 M 15 10 L 20 10 L 20 4";
    case Primary:
        if (panel.page == Page::Wifi || panel.page == Page::Bluetooth)
            return "M 10 7 L 13 4 Q 16 1 19 4 Q 22 7 19 10 L 16 13 M 14 17 L 11 20 Q 8 23 5 20 Q 2 17 5 14 L 8 11 M 8 16 L 16 8";
        if (panel.page == Page::SearchSettings) return "M 4 12 L 9 17 L 20 6";
        return "M 13 4 L 20 4 L 20 11 M 20 4 L 10 14 M 9 6 L 4 6 L 4 20 L 18 20 L 18 15";
    case Settings:
    case SearchSettingsBtn: return "M 4 5 L 4 19 M 12 5 L 12 19 M 20 5 L 20 19 M 2 9 L 6 9 M 10 15 L 14 15 M 18 10 L 22 10";
    case ClickThroughToggle: return vector_icons::PassThrough;
    case TransparencyToggle: return vector_icons::Transparency;
    case Remember: return "M 5 12 L 10 17 L 19 7";
    case Submit: return "M 4 12 L 9 17 L 20 6";
    case Cancel: return "M 6 6 L 18 18 M 18 6 L 6 18";
    case Themes: return "M 12 3 Q 21 3 21 11 Q 21 15 17 15 L 14 15 Q 12 15 13 18 Q 14 21 11 21 Q 3 21 3 12 Q 3 3 12 3 Z M 8 9 L 8 9.1 M 12 6 L 12 6.1 M 17 9 L 17 9.1 M 7 14 L 7 14.1";
    case AutoHide: return "M 4 8 Q 12 2 20 8 Q 23 12 20 16 Q 12 22 4 16 Q 1 12 4 8 Z M 3 3 L 21 21";
    case SearchBrowserBtn:
    case FallbackEngine: return "M 21 12 Q 21 21 12 21 Q 3 21 3 12 Q 3 3 12 3 Q 21 3 21 12 Z M 3 12 L 21 12 M 12 3 Q 4 12 12 21 Q 20 12 12 3";
    case HotkeyPreset1:
    case HotkeyPreset2:
    case HotkeyCapture: return "M 3 5 L 21 5 L 21 19 L 3 19 Z M 7 10 L 7 10.1 M 12 10 L 12 10.1 M 17 10 L 17 10.1 M 8 15 L 16 15";
    case BrowseBrowser: return "M 3 7 L 10 7 L 12 10 L 21 10 L 21 20 L 3 20 Z M 3 7 L 3 4 L 11 4";
    case OpenTerminal: return "M 3 5 L 21 5 L 21 19 L 3 19 Z M 7 9 L 10 12 L 7 15 M 13 15 L 17 15";
    default: return {};
    }
}

constexpr std::string_view SunIconPath =
    "M 12 8 Q 16 8 16 12 Q 16 16 12 16 Q 8 16 8 12 Q 8 8 12 8 Z "
    "M 12 2 L 12 4.5 M 12 19.5 L 12 22 M 2 12 L 4.5 12 M 19.5 12 L 22 12 "
    "M 5 5 L 6.8 6.8 M 17.2 17.2 L 19 19 M 19 5 L 17.2 6.8 M 6.8 17.2 L 5 19";

constexpr std::string_view LockIconPath =
    "M 8 10 L 8 7 Q 8 3 12 3 Q 16 3 16 7 L 16 10 "
    "M 5 10 L 19 10 L 19 20 L 5 20 Z M 12 14 L 12 16.5";

void DrawSvgIcon(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, std::string_view path, D2D1_RECT_F bounds,
                 ID2D1Factory* factory, IconCache& cache, float maxSize = 18.f, float strokeWidth = 2.f,
                 bool filled = false) {
    if (path.empty() || !factory) return;
    const bool isFilled = filled || path == vector_icons::Play || path == vector_icons::Pause;
    if (isFilled) {
        vector_icons::Draw(rt, brush, path, bounds, maxSize, strokeWidth, true);
        return;
    }
    auto& geometry = cache.paths[path];
    if (!geometry) {
        winrt::com_ptr<ID2D1PathGeometry> parsed;
        winrt::com_ptr<ID2D1GeometrySink> sink;
        if (FAILED(factory->CreatePathGeometry(parsed.put())) || FAILED(parsed->Open(sink.put()))) return;
        const char* pos = path.data();
        const char* end = pos + path.size();
        auto skip = [&] { while (pos != end && *pos == ' ') ++pos; };
        auto number = [&] {
            skip();
            float value = 0.f;
            auto result = std::from_chars(pos, end, value);
            pos = result.ptr;
            return value;
        };
        auto point = [&] {
            const float x = number();
            return D2D1::Point2F(x, number());
        };
        bool open = false;
        for (skip(); pos != end; skip()) {
            switch (*pos++) {
            case 'M':
                if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
                sink->BeginFigure(point(), D2D1_FIGURE_BEGIN_HOLLOW);
                open = true;
                break;
            case 'L': sink->AddLine(point()); break;
            case 'Q': {
                auto control = point();
                sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(control, point()));
                break;
            }
            case 'Z': sink->EndFigure(D2D1_FIGURE_END_CLOSED); open = false; break;
            default: return;
            }
        }
        if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (FAILED(sink->Close())) return;
        geometry = std::move(parsed);
    }
    if (!cache.stroke) {
        auto style = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
            D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
        factory->CreateStrokeStyle(style, nullptr, 0, cache.stroke.put());
    }
    const float width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    const float size = std::min({ width - 4, height - 4, maxSize });
    if (size <= 0) return;
    D2D1_MATRIX_3X2_F old{};
    rt->GetTransform(&old);
    const float scale = size / 24.f;
    rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
                     D2D1::Matrix3x2F::Translation(bounds.left + (width - size) / 2, bounds.top + (height - size) / 2) * old);
    rt->DrawGeometry(geometry.get(), brush, strokeWidth, cache.stroke.get());
    rt->SetTransform(old);
}

void DrawSvgIcon(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, std::string_view path, float width, float height) {
    DrawSvgIcon(rt, brush, path, D2D1::RectF(0, 0, width, height), panel.canvas.factory.get(), panel.canvas.icons, 19.f);
}

void DrawToggleSwitch(ID2D1DCRenderTarget* rt, ID2D1SolidColorBrush* br, D2D1_RECT_F r, float pos, D2D1_COLOR_F onColor) {
    pos = std::clamp(pos, 0.f, 1.f);
    const float h = r.bottom - r.top;
    const float rad = h / 2.f;
    br->SetColor(LerpColor(D2D1::ColorF(1, 1, 1, 0.16f), onColor, pos));
    rt->FillRoundedRectangle(D2D1::RoundedRect(r, rad, rad), br);
    if (pos < 0.99f) {
        br->SetColor(D2D1::ColorF(1, 1, 1, 0.14f * (1.f - pos)));
        rt->DrawRoundedRectangle(D2D1::RoundedRect(
            D2D1::RectF(r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f), rad - 0.5f, rad - 0.5f), br, 1.f);
    }
    const float knobR = (h - 4.f) / 2.f;
    const float knobMinX = r.left + 2.f + knobR;
    const float knobMaxX = r.right - 2.f - knobR;
    const float knobX = knobMinX + (knobMaxX - knobMinX) * pos;
    const float knobY = (r.top + r.bottom) / 2.f;
    br->SetColor(D2D1::ColorF(0, 0, 0, 0.28f));
    rt->FillEllipse(D2D1::Ellipse({ knobX, knobY + 0.6f }, knobR, knobR), br);
    br->SetColor(D2D1::ColorF(1, 1, 1, 1));
    rt->FillEllipse(D2D1::Ellipse({ knobX, knobY }, knobR, knobR), br);
}

void DrawIconBadge(ID2D1DCRenderTarget* rt, ID2D1SolidColorBrush* br, D2D1_RECT_F box,
                   D2D1_COLOR_F fill, std::string_view svgPath, wchar_t fallbackGlyph,
                   D2D1_COLOR_F iconInk, float radius = -1.f) {
    const float h = box.bottom - box.top;
    const float rad = radius >= 0.f ? radius : (Leopard() ? 6.f : h / 2.f);
    br->SetColor(fill);
    rt->FillRoundedRectangle(D2D1::RoundedRect(box, rad, rad), br);
    if (!svgPath.empty()) {
        br->SetColor(iconInk);
        DrawSvgIcon(rt, br, svgPath, box, panel.canvas.factory.get(), panel.canvas.icons, std::min(15.f, h * 0.56f), 2.1f);
    } else if (fallbackGlyph && panel.canvas.tfIcon) {
        const wchar_t ch[2]{ fallbackGlyph, 0 };
        DrawD2DText(rt, br, panel.canvas.tfIcon.get(), ch, box, iconInk);
    }
}

std::wstring ActiveThemeLabel() {
    switch (panel.theme) {
    case Theme::Tahoe: return L"Tahoe";
    case Theme::Golden: return L"Golden Gate";
    case Theme::Leopard: return L"Leopard";
    default: return L"Sequoia";
    }
}

std::wstring ActiveAutoHideLabel() {
    const int secs = ilha::AutoHideSeconds();
    if (secs <= 0) return L"Off";
    if (secs % 60 == 0 && secs >= 60) return std::to_wstring(secs / 60) + L"m";
    return std::to_wstring(secs) + L"s";
}

void UpdateNotchHeader() {
    if (panel.page != Page::Notch) return;
    const wchar_t* styleName = panel.activeStyle == StylePill ? L"Pill"
        : panel.activeStyle == StyleActivity ? L"Activity only" : L"Notch";
    std::wstring summary = std::wstring(L"Style: ") + styleName + L" · Theme: " + ActiveThemeLabel();
    if (TransparencyMode()) summary += L" · " + std::to_wstring(TransparencyDensity()) + L"% opacity";
    Write(panel.summary, summary);
}

void ChangeLevel(WPARAM w, HWND slider);
void InvalidateListRow(HWND list, int row);

void SyncAlpha() {
    if (!panel.window) return;
    const BYTE target = static_cast<BYTE>(std::lround(std::clamp(panel.outerOpacity * panel.pageAlphaFactor, 0.f, 1.f) * 255.f));
    if (target != panel.alpha) {
        panel.alpha = target;
        SetLayeredWindowAttributes(panel.window, 0, panel.alpha, LWA_ALPHA);
    }
}

void StartAnimClock() {
    if (anim::reduceMotion || !panel.window || !panel.active || panel.animClockOn) return;
    panel.animAt = anim::Now();
    panel.animClockOn = true;
    ui::FrameClock(panel.window, AnimFrameMsg, true);
}

void StopAnimClock() {
    if (!panel.animClockOn) return;
    panel.animClockOn = false;
    if (panel.window) ui::FrameClock(panel.window, AnimFrameMsg, false);
}

void StepAnimations() {
    if (!panel.active || !panel.window) {
        StopAnimClock();
        return;
    }
    double now = anim::Now();
    float dt = static_cast<float>(std::clamp(now - panel.animAt, 1.0, 50.0));
    panel.animAt = now;
    if (anim::reduceMotion) {
        panel.pageFadeStart = 0;
        panel.pageAlphaFactor = 1.f;
        SyncAlpha();
        StopAnimClock();
        return;
    }
    bool needMore = false;
    if (panel.pageFadeStart > 0) {
        const float u = std::clamp(static_cast<float>((now - panel.pageFadeStart) / 165.0), 0.f, 1.f);
        const float next = u >= 1.f ? 1.f : 0.08f + 0.92f * anim::Bezier(u, 0.22f, 1.f, 0.36f, 1.f);
        if (std::fabs(next - panel.pageAlphaFactor) > 0.002f || u >= 1.f) {
            panel.pageAlphaFactor = next;
            SyncAlpha();
        }
        if (panel.focusSearchPending && panel.page == Page::Search && panel.alpha > 0 && IsWindowVisible(panel.window)) {
            panel.focusSearchPending = false;
            SetForegroundWindow(panel.window);
            if (HWND box = Item(SearchBox)) {
                SetFocus(box);
                SendMessageW(box, EM_SETSEL, 0, -1);
            }
        }
        if (u < 1.f) needMore = true;
        else panel.pageFadeStart = 0;
    }
    auto stepVal = [dt](float& val, float target, float tauMs) {
        if (std::fabs(target - val) <= 0.004f) {
            if (val != target) { val = target; return true; }
            return false;
        }
        val += (target - val) * (1.f - std::exp(-dt / tauMs));
        if (std::fabs(target - val) <= 0.004f) val = target;
        return true;
    };
    for (auto it = panel.controlAnims.begin(); it != panel.controlAnims.end(); ) {
        HWND btn = Item(static_cast<Control>(it->first));
        if (!btn) {
            it = panel.controlAnims.erase(it);
            continue;
        }
        auto& a = it->second;
        bool dirty = false;
        dirty |= stepVal(a.hover, a.targetHover, 55.f);
        dirty |= stepVal(a.press, a.targetPress, 40.f);
        dirty |= stepVal(a.toggle, a.targetToggle, 75.f);
        if (dirty) InvalidateRect(btn, nullptr, FALSE);
        if (a.hover != a.targetHover || a.press != a.targetPress || a.toggle != a.targetToggle) needMore = true;
        ++it;
    }
    if (HWND list = Item(Devices)) {
        for (auto it = panel.rowAnims.begin(); it != panel.rowAnims.end(); ) {
            auto& r = it->second;
            const bool dirty = stepVal(r.hover, r.target, 55.f);
            if (dirty) InvalidateListRow(list, it->first);
            if (r.hover != r.target) {
                needMore = true;
                ++it;
            } else if (r.target == 0.f && r.hover <= 0.004f) {
                it = panel.rowAnims.erase(it);
            } else {
                ++it;
            }
        }
    } else {
        panel.rowAnims.clear();
    }
    if (!needMore) StopAnimClock();
}

LRESULT CALLBACK HoverButton(HWND button, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR) {
    if (panel.page == Page::Layout && GetDlgCtrlID(button) >= LayoutFirst && LayoutPointer(button, message, l))
        return 0;
    if (message == WM_MOUSEMOVE) {
        TRACKMOUSEEVENT track{ sizeof(track), TME_LEAVE | TME_QUERY, button, 0 };
        if (TrackMouseEvent(&track) && !(track.dwFlags & TME_LEAVE)) {
            track.dwFlags = TME_LEAVE;
            TrackMouseEvent(&track);
            InvalidateRect(button, nullptr, FALSE);
        }
    } else if (message == WM_MOUSELEAVE || message == WM_CAPTURECHANGED) {
        InvalidateRect(button, nullptr, FALSE);
    } else if (message == WM_NCDESTROY && panel.tooltip) {
        TTTOOLINFOW tool{ sizeof(tool) };
        tool.hwnd = panel.window;
        tool.uId = reinterpret_cast<UINT_PTR>(button);
        SendMessageW(panel.tooltip, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    } else if (button == Item(Remember)) {
        if (message == BM_GETCHECK) return panel.remember ? BST_CHECKED : BST_UNCHECKED;
        if (message == BM_SETCHECK) {
            panel.remember = w == BST_CHECKED;
            Write(button, panel.remember ? L"Remember this network" : L"Remember this network");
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
        if (auto* rt = BeginCanvas(widthPx, heightPx, ChipFill(CardFillPct))) {
            auto* br = panel.canvas.brush.get();
            if (panel.canvas.tfSupport) {
                panel.canvas.tfSupport->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                DrawD2DText(rt, br, panel.canvas.tfSupport.get(), panel.emptyText,
                            D2D1::RectF(10.f, 0.f, Dip(widthPx) - 10.f, Dip(heightPx)), D2DColor(Secondary));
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
    if (message == WM_PAINT) {
        LRESULT res = DefSubclassProc(edit, message, w, l);
        if (GetWindowTextLengthW(edit) == 0 && !HighContrast()) {
            HDC dc = GetDC(edit);
            if (dc) {
                RECT rc{};
                GetClientRect(edit, &rc);
                rc.left += Px(2);
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(126, 132, 142));
                auto oldFont = SelectObject(dc, panel.font);
                DrawTextW(dc, L"Search apps, files, math, or 'query yt'…", -1, &rc,
                          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                SelectObject(dc, oldFont);
                ReleaseDC(edit, dc);
            }
        }
        return res;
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
    if (HWND button = Add(WC_BUTTONW, text, WS_TABSTOP | BS_OWNERDRAW, id, x, y, w, h)) {
        SetWindowSubclass(button, HoverButton, 1, 0);
        if (!panel.tooltip) return;
        TTTOOLINFOW tool{ sizeof(tool) };
        tool.hwnd = panel.window;
        tool.uId = reinterpret_cast<UINT_PTR>(button);
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.lpszText = LPSTR_TEXTCALLBACKW;
        SendMessageW(panel.tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
    }
}

void SectionLabel(const wchar_t* text, int x, int y, int width) {
    if (auto window = Add(WC_STATICW, text, SS_NOPREFIX | SS_ENDELLIPSIS, 0, x, y, width, 16)) {
        SendMessageW(window, WM_SETFONT, reinterpret_cast<WPARAM>(panel.sectionFont ? panel.sectionFont : panel.support), TRUE);
        panel.sectionLabels.push_back(window);
    }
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
        if (canTerminal) Status(L"Enter to open  ·  Ctrl+T for Terminal");
        else if (has) Status(label == L"Copy" ? L"Enter to copy the result" : L"Enter to open the selected result");
        else Status(L"Try a file name, “topic yt”, or “2+2”.");
        return;
    }
    if (panel.page == Page::SearchSettings) {
        const bool hasBrowser = index >= 0 && static_cast<size_t>(index) < panel.browsers.size();
        Enable(Primary, hasBrowser && !panel.browsers[index].selected);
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
    panel.rowAnims.clear();
    panel.hoverRow = -1;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int activeIndex = -1;
    for (size_t i = 0; i < panel.outputs.size(); ++i) {
        const auto& out = panel.outputs[i];
        if (out.active && activeIndex < 0) activeIndex = static_cast<int>(i);
        panel.listRows.push_back({
            out.name,
            out.active ? L"Default playback device" : L"Click to switch output",
            out.active ? L"Active" : L"",
            0xE7F5,
            out.active,
            false,
            out.active ? 2 : 0
        });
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
    panel.rowAnims.clear();
    panel.hoverRow = -1;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int restoreIndex = -1;
    if (panel.page == Page::Wifi) {
        std::wstring current = panel.radio == RadioState::Off ? L"Wi-Fi is turned off" : L"Not connected";
        for (size_t i = 0; i < panel.wifi.rows.size(); ++i) {
            const auto& row = panel.wifi.rows[i];
            if (!prevWifiName.empty() && row.name == prevWifiName) restoreIndex = static_cast<int>(i);
            std::wstring detail = row.open ? L"Open network" : L"Secured";
            if (row.connected) {
                detail = L"Connected · " + detail;
                if (current == L"Not connected") current = row.name + L" · Connected";
            } else if (!row.profile.empty()) {
                detail = L"Saved · " + detail;
            }
            const std::wstring tag = row.connected ? L"Connected · " + std::to_wstring(row.signal) + L"%"
                                                   : std::to_wstring(row.signal) + L"%";
            panel.listRows.push_back({
                row.name,
                detail,
                tag,
                0xE701,
                row.connected,
                !row.open,
                row.connected ? 2 : !row.profile.empty() ? 1 : 0
            });

            std::wstring label = row.name + L"  ·  " + std::to_wstring(row.signal) + L"%";
            if (row.connected) label += L"  ·  Connected";
            else if (!row.profile.empty()) label += L"  ·  Saved";
            label += row.open ? L"  ·  Open" : L"  ·  Secured";
            SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
        }
        panel.emptyText = panel.wifi.locationAccessDenied ? L"Allow location access in Windows Settings." :
            panel.radio == RadioState::Off ? L"Wi-Fi is turned off." : L"No nearby networks found.";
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
            const std::wstring detail = isConnected ? L"Active wireless connection"
                : isPaired ? L"Paired device" : L"Available to pair";
            std::wstring name(device.Name());
            panel.listRows.push_back({
                name,
                detail,
                state,
                0xE702,
                isConnected,
                false,
                isConnected ? 2 : isPaired ? 1 : 0
            });
            if (!state.empty()) name += L"  ·  " + state;
            SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name.c_str()));
        }
        panel.emptyText = panel.radio == RadioState::Off ? L"Bluetooth is turned off." : L"No Bluetooth devices found.";
        Write(panel.summary, panel.radio == RadioState::Off ? L"Bluetooth is off"
            : paired ? std::to_wstring(paired) + L" paired device" + (paired == 1 ? L"" : L"s")
                     : L"Make your device discoverable to pair");
    }
    if (restoreIndex >= 0) SendMessageW(list, LB_SETCURSEL, restoreIndex, 0);
    InvalidateRect(list, nullptr, FALSE);
    UpdateRadio();
    UpdateSelection();
}

void LayoutSearchControls() {
    if (panel.page != Page::Search) return;
    const int rows = std::clamp(static_cast<int>(panel.searchItems.size()), 1, SearchMaxRows);
    const int listH = rows * SearchRowHeight;
    const int W = SearchWidth;
    const int rightEdge = W - PageGutter;
    const int btnY = SearchListTop + listH + 18;
    const int H = SearchPageHeight(rows);

    if (panel.searchLayoutW != W || panel.searchLayoutH != H) {
        auto move = [](HWND w, int x, int y, int cw, int ch) {
            if (w) SetWindowPos(w, nullptr, Px(x), Px(y), Px(cw), Px(ch), SWP_NOZORDER | SWP_NOACTIVATE);
        };
        move(panel.title, 52, 8, 134, 22);
        move(panel.summary, 52, 29, 134, 16);
        move(Item(SearchBrowserBtn), 192, 13, 94, 26);
        move(Item(Settings), rightEdge - 88, 13, 88, 26);
        move(Item(SearchBox), 50, SearchFieldTop + 10, rightEdge - 60, 18);
        move(Item(Devices), 20, SearchListTop + 5, W - 40, listH);
        move(Item(Primary), PageGutter, btnY, 72, 26);
        move(Item(OpenTerminal), 94, btnY, 90, 26);
        move(panel.status, 190, btnY + 5, rightEdge - 190, 16);
        panel.searchLayoutW = W;
        panel.searchLayoutH = H;
        if (panel.panelW != W || panel.panelH != H) {
            panel.panelW = W;
            panel.panelH = H;
            InvalidateRect(panel.window, nullptr, FALSE);
            if (panel.active) ilha::ResizeQuickControls();
        }
    }
}

std::wstring SearchKindTag(SearchKind kind) {
    switch (kind) {
    case SearchKind::WebSearch: return L"Web";
    case SearchKind::App: return L"App";
    case SearchKind::File: return L"File";
    case SearchKind::Folder: return L"Folder";
    case SearchKind::Action: return L"Notch";
    case SearchKind::Math: return L"Calc";
    case SearchKind::Url: return L"Link";
    }
    return L"";
}

int SearchAccentKind(SearchKind kind) {
    switch (kind) {
    case SearchKind::WebSearch:
    case SearchKind::Url: return 1;
    case SearchKind::Math: return 2;
    case SearchKind::Folder: return 3;
    case SearchKind::App:
    case SearchKind::Action: return 4;
    default: return 0;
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
    panel.rowAnims.clear();
    panel.hoverRow = -1;
    SendMessageW(list, WM_SETREDRAW, FALSE, 0);
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int restoreIndex = -1;
    for (size_t i = 0; i < panel.searchItems.size(); ++i) {
        const auto& it = panel.searchItems[i];
        const std::wstring key = it.title + L"|" + it.target;
        if (!prevKey.empty() && key == prevKey) restoreIndex = static_cast<int>(i);
        panel.listRows.push_back({
            it.title,
            it.subtitle,
            SearchKindTag(it.kind),
            it.glyph,
            it.kind == SearchKind::Math,
            false,
            SearchAccentKind(it.kind)
        });
        const std::wstring label = it.title + (it.subtitle.empty() ? L"" : L"  ·  " + it.subtitle);
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    panel.emptyText = panel.searchQuery.empty() ? L"Type to search apps, files, or web shortcuts…" : L"No matching apps, files, or settings.";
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
    const std::wstring browserLabel = ResolveBrowserLabel(SearchBrowser(), SearchBrowserName());
    if (panel.page == Page::Search) {
        Write(panel.summary, L"Apps, files, and the web");
        Write(Item(SearchBrowserBtn), browserLabel);
    } else {
        const auto hk = SearchHotkey();
        Write(panel.summary, FormatHotkey(hk.modifiers, hk.vk) + L" · " + browserLabel);
    }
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
    panel.rowAnims.clear();
    panel.hoverRow = -1;
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    int activeIdx = 0;
    for (size_t i = 0; i < panel.browsers.size(); ++i) {
        const auto& b = panel.browsers[i];
        if (b.selected) activeIdx = static_cast<int>(i);
        const std::wstring detail = b.path.empty() ? L"Follows Windows default browser" : b.path;
        panel.listRows.push_back({
            b.name,
            detail,
            b.selected ? L"Active" : L"",
            static_cast<wchar_t>(b.path.empty() ? 0xE774 : 0xE71D),
            b.selected,
            false,
            b.selected ? 2 : 1
        });
        const std::wstring label = b.name + (b.selected ? L"  ·  Active" : L"");
        SendMessageW(list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    panel.emptyText = L"No browsers found.";
    SendMessageW(list, LB_SETCURSEL, activeIdx, 0);
    InvalidateRect(list, nullptr, FALSE);
    const std::wstring fb = SearchFallback();
    Write(Item(FallbackEngine), fb == L"yt" ? L"YouTube" : fb == L"ddg" ? L"DDG" : L"Google");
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
        Status(L"Select a folder or file for Terminal.");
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
                    panel.wifiOverviewRadio = radio;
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
                panel.btOverviewRadio = radio;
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
                    Write(panel.percent, L"—");
                    Write(panel.summary, L"Brightness is unavailable on this display");
                    Status(L"External monitors may require DDC/CI enabled.");
                } else {
                    Write(panel.summary, L"Built-in or primary display");
                    Status(L"Drag the slider to adjust screen brightness.");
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
                Status(L"Drag the slider to adjust screen brightness.");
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
    Write(panel.summary, panel.audio.available ? panel.audio.output : L"No audio output available");
    if (GetCapture() != Item(Level)) SetSliderPosition(static_cast<int>(panel.audio.volume * 100 + .5f));
    const int pct = static_cast<int>(panel.audio.volume * 100 + .5f);
    Write(panel.percent, panel.audio.available ? std::to_wstring(pct) + L"%" : L"—");
    Write(Item(Mute), panel.audio.muted ? L"Muted" : L"Mute");
    Enable(Mute, panel.audio.available);
    Enable(Level, panel.audio.available);
    if (HWND mute = Item(Mute)) InvalidateRect(mute, nullptr, FALSE);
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
        ? RECT{ Px(14), Px(SearchFieldTop - 2), Px(panel.panelW - 14), Px(SearchFieldTop + SearchFieldHeight + 2) }
        : RECT{ Px(26), Px(94), Px(RightEdge - 10), Px(132) };
    InvalidateRect(panel.window, &box, FALSE);
}

void ShowPageControls(bool show) {
    const int mode = show ? SW_SHOWNA : SW_HIDE;
    for (Control id : { Devices, Primary, Settings, Refresh, RadioToggle, HotspotToggle })
        if (HWND window = Item(id)) ShowWindow(window, mode);
    for (auto label : panel.sectionLabels) ShowWindow(label, mode);
}

void ClosePrompt() {
    ClearField();
    panel.remember = false;
    panel.promptHasInput = false;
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
    }
    ilha::TouchQuickControls();
}

void OpenPrompt(const std::wstring& message, bool input, bool remember, const wchar_t* submit) {
    ShowPageControls(false);
    panel.promptVisible = true;
    panel.promptHasInput = input;
    panel.remember = false;
    Write(panel.summary, message);
    if (input) {
        HWND field = Add(WC_EDITW, L"", WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL,
                         Password, 38, 104, CardWidth - 44, 18);
        SendMessageW(field, EM_SETLIMITTEXT, remember ? 64 : 16, 0);
        SetFocus(field);
    }
    if (remember) Button(Remember, L"Remember this network", 28, 142, 210, 28);
    const int actionY = input ? 184 : 108;
    Button(Submit, submit, 28, actionY, 118, 28);
    Button(Cancel, L"Cancel", 154, actionY, 96, 28);
    if (!input) if (HWND cancel = Item(Cancel)) SetFocus(cancel);
    InvalidateRect(panel.window, nullptr, HighContrast());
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
    if (panel.page == Page::Wifi && static_cast<size_t>(index) < panel.wifi.rows.size()) {
        const auto row = panel.wifi.rows[index];
        if (row.connected) return;
        if (!row.connectable || (!row.open && !row.personal && row.profile.empty())) {
            OpenSettings(L"ms-settings:network-wifi");
        } else if (row.profile.empty() && row.personal) {
            panel.network = row;
            OpenPrompt(L"Password for " + row.name, true, true, L"Connect");
            Status(L"Enter the Wi-Fi security key to connect.");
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
    Populate();
    Status(L"Canceled.");
}

void SetupPage(Page page) {
    const bool returnToCustomize = panel.page == Page::Layout && page == Page::Overview;
    FinishLayoutDrag();
    CancelJob();
    ClearField();
    for (HWND child : panel.controls) DestroyWindow(child);
    panel.controls.clear();
    panel.sectionLabels.clear();
    panel.percent = nullptr;
    panel.network.reset();
    panel.promptVisible = false;
    panel.promptHasInput = false;
    panel.remember = false;
    panel.refresh = false;
    panel.wifiFollowUpScan = false;
    panel.capturingHotkey = false;
    panel.hoverRow = -1;
    panel.controlAnims.clear();
    panel.rowAnims.clear();
    panel.clipRgnRect = {};
    panel.clipRgnArc = -1;
    panel.searchLayoutW = 0;
    panel.searchLayoutH = 0;
    panel.searchDirtyAt = 0;
    panel.statusHoldUntil = 0;
    if (panel.window) KillTimer(panel.window, SearchTimer);
    panel.radio = RadioState::Unknown;
    panel.wifi = {};
    panel.bluetooth.clear();
    panel.outputs.clear();
    panel.searchItems.clear();
    panel.fileItems.clear();
    panel.browsers.clear();
    panel.searchQuery.clear();
    panel.lastFilesQuery.clear();
    panel.listRows.clear();
    panel.emptyText.clear();
    panel.lastOutputName.clear();
    panel.page = page;
    const bool overview = page == Page::Overview;
    if (overview) BuildOverviewGroups();
    if (page != Page::Search) {
        const auto size = PageDimensions(page);
        const bool resized = panel.panelW != size.width || panel.panelH != size.height;
        panel.panelW = size.width;
        panel.panelH = size.height;
        if (resized && panel.active) ilha::ResizeQuickControls();
    }
    const wchar_t* title = L"Quick Controls";
    int titleWidth = panel.panelW - 68;
    switch (page) {
    case Page::Wifi: title = L"Wi-Fi"; titleWidth = 190; break;
    case Page::Bluetooth: title = L"Bluetooth"; titleWidth = 190; break;
    case Page::Sound: title = L"Sound"; titleWidth = 184; break;
    case Page::Display: title = L"Display"; titleWidth = 184; break;
    case Page::Notch: title = L"Notch"; titleWidth = 288; break;
    case Page::Search: title = L"Search"; titleWidth = 134; break;
    case Page::SearchSettings: title = L"Search settings"; titleWidth = 288; break;
    case Page::Layout: title = L"Customize buttons"; titleWidth = 172; break;
    default: break;
    }
    if (!overview) Button(Back, L"Back", PageGutter, 12, 28, 28);
    panel.title = overview ? nullptr : Add(WC_STATICW, title, SS_NOPREFIX | SS_ENDELLIPSIS, 0, 52, 8, titleWidth, 22);
    if (panel.title) SendMessageW(panel.title, WM_SETFONT, reinterpret_cast<WPARAM>(panel.heading), TRUE);
    panel.summary = overview ? nullptr
        : Add(WC_STATICW, L"",
              SS_NOPREFIX | SS_ENDELLIPSIS, 0, 52, 29, titleWidth, 16);
    if (panel.summary) SendMessageW(panel.summary, WM_SETFONT, reinterpret_cast<WPARAM>(panel.support), TRUE);
    panel.status = Add(WC_STATICW, L"",
                       SS_NOPREFIX | SS_ENDELLIPSIS | (page == Page::Search ? SS_RIGHT : 0),
                       StatusText,
                       overview ? OverviewGutter : PageGutter, panel.panelH - 22,
                       panel.panelW - (overview ? 2 * OverviewGutter + CustomizeWidth + 8 : 2 * PageGutter), 16);
    if (panel.status) SendMessageW(panel.status, WM_SETFONT, reinterpret_cast<WPARAM>(panel.support), TRUE);

    switch (page) {
    case Page::Overview:
        panel.searchDirectMode = false;
        for (const auto& group : panel.overviewGroups) {
            const int count = group.Count();
            for (int index = 0; index < count; ++index) {
                const auto& action = group.actions[index];
                const auto* name = action.id == Lyrics
                    ? (shell::Setting(L"lyrics", L"1") == L"0" ? L"Lyrics off" : L"Lyrics on") : action.name;
                const int left = group.width * index / count;
                const int right = group.width * (index + 1) / count;
                Button(action.id, name, group.x + left, group.y, right - left, group.height);
            }
        }
        Button(Customize, L"Customize", panel.panelW - OverviewGutter - CustomizeWidth,
               panel.panelH - 27, CustomizeWidth, 26);
        Status(L"Quick Controls");
        UpdateHotspotButton();
        if (!Busy()) {
            Start([](const auto&) -> Completion {
                auto hs = GetHotspot();
                RadioState wifi = RadioState::Unknown, bt = RadioState::Unknown;
                try { wifi = GetRadio(RadioKind::WiFi); } catch (...) {}
                try { bt = GetRadio(RadioKind::Bluetooth); } catch (...) {}
                return [hs = std::move(hs), wifi, bt]() mutable {
                    if (panel.page != Page::Overview) return;
                    panel.hotspot = std::move(hs);
                    panel.wifiOverviewRadio = wifi;
                    panel.btOverviewRadio = bt;
                    UpdateHotspotButton();
                    if (HWND w = Item(WifiTab)) InvalidateRect(w, nullptr, FALSE);
                    if (HWND b = Item(BluetoothTab)) InvalidateRect(b, nullptr, FALSE);
                };
            });
        }
        break;
    case Page::Layout: {
        Button(ResetLayout, L"Reset layout", RightEdge - 108, 13, 108, 26);
        const auto defaults = ButtonLayout::Defaults();
        Enable(ResetLayout, Layout().header != defaults.header || Layout().controls != defaults.controls);
        Write(panel.summary, L"Drag buttons to rearrange them.");
        SectionLabel(L"Notch header", 18, HeaderY - 23, 190);
        const auto count = std::to_wstring(Layout().header.size()) + L" / " +
            std::to_wstring(ButtonLayout::MaxHeader) + L" slots used";
        if (auto capacity = Add(WC_STATICW, count.c_str(), SS_RIGHT | SS_NOPREFIX, 0, RightEdge - 122, HeaderY - 23, 120, 16)) {
            SendMessageW(capacity, WM_SETFONT, reinterpret_cast<WPARAM>(panel.support), TRUE);
            panel.sectionLabels.push_back(capacity);
        }
        SectionLabel(L"Quick Controls", 18, ControlsY - 23, 200);
        auto addActions = [&](const auto& actions, int top) {
            for (std::size_t i = 0; i < actions.size(); ++i) {
                const auto action = actions[i];
                Button(static_cast<Control>(LayoutFirst + static_cast<int>(action)), Info(action).name,
                    LayoutX + static_cast<int>(i % GridColumns) * LayoutColumn,
                    top + static_cast<int>(i / GridColumns) * LayoutRow, LayoutColumn - 4, LayoutRow - 4);
            }
        };
        addActions(Layout().header, HeaderY);
        addActions(Layout().controls, ControlsY);
        Status(LayoutHelp);
        break;
    }
    case Page::Wifi:
    case Page::Bluetooth: {
        Button(Refresh, L"Refresh", RightEdge - 82, 13, 82, 26);
        if (page == Page::Wifi) {
            constexpr int halfW = (CardWidth - 8) / 2;
            Button(RadioToggle, L"Wi-Fi", PageGutter, 62, halfW, 52);
            Button(HotspotToggle, L"Hotspot", PageGutter + halfW + 8, 62, CardWidth - halfW - 8, 52);
            UpdateHotspotButton();
            SectionLabel(L"Nearby networks", 18, 122, CardWidth - 4);
        } else {
            Button(RadioToggle, L"Bluetooth", PageGutter, 62, CardWidth, 52);
            SectionLabel(L"Devices", 18, 122, CardWidth - 4);
        }
        HWND list = Add(WC_LISTBOXW, L"",
            WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            Devices, 20, 144, CardWidth - 8, 105);
        if (list) {
            SetWindowSubclass(list, ListProc, 1, 0);
            if (!HighContrast()) SetWindowTheme(list, L"DarkMode_Explorer", nullptr);
        }
        Button(Primary, page == Page::Wifi ? L"Connect" : L"Pair device", PageGutter, 262, 166, 28);
        Button(Settings, L"Windows settings", 190, 262, RightEdge - 190, 28);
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
        Button(Settings, L"Settings", RightEdge - 88, 13, 88, 26);
        panel.percent = Add(WC_STATICW, L"", SS_NOPREFIX | SS_RIGHT, PercentText, RightEdge - 156, 71, 70, 18);
        if (panel.percent) SendMessageW(panel.percent, WM_SETFONT, reinterpret_cast<WPARAM>(panel.percentFont ? panel.percentFont : panel.font), TRUE);
        Button(Mute, L"Mute", RightEdge - 80, 68, 68, 24);
        if (HWND slider = Add(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_NOTICKS, Level, 52, 102, RightEdge - 64, 30)) {
            SendMessageW(slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
            SetWindowSubclass(slider, SliderProc, 1, 0);
        }
        SectionLabel(L"Output devices", 18, 151, CardWidth - 4);
        HWND list = Add(WC_LISTBOXW, L"",
            WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            Devices, 20, 174, CardWidth - 8, 105);
        if (list) {
            SetWindowSubclass(list, ListProc, 1, 0);
            if (!HighContrast()) SetWindowTheme(list, L"DarkMode_Explorer", nullptr);
        }
        RefreshAudio(true);
        Status(L"Select an output device to switch.");
        break;
    }
    case Page::Display: {
        Button(Settings, L"Settings", RightEdge - 88, 13, 88, 26);
        panel.percent = Add(WC_STATICW, L"", SS_NOPREFIX | SS_RIGHT, PercentText, RightEdge - 82, 73, 70, 18);
        if (panel.percent) SendMessageW(panel.percent, WM_SETFONT, reinterpret_cast<WPARAM>(panel.percentFont ? panel.percentFont : panel.font), TRUE);
        if (HWND slider = Add(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_NOTICKS, Level, 52, 103, RightEdge - 64, 30)) {
            SendMessageW(slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
            SetWindowSubclass(slider, SliderProc, 1, 0);
            if (panel.brightness) {
                SetSliderPosition(*panel.brightness);
                Write(panel.percent, std::to_wstring(*panel.brightness) + L"%");
                Write(panel.summary, L"Built-in or primary display");
                Status(L"Drag the slider to adjust screen brightness.");
            } else {
                EnableWindow(slider, FALSE);
                Write(panel.summary, L"Checking display brightness…");
            }
        }
        RefreshDevices(false);
        break;
    }
    case Page::Notch: {
        const auto style = shell::Setting(L"ilha_estilo", L"notch");
        panel.activeStyle = style == L"ilha" ? StylePill : style == L"notificacao" ? StyleActivity : StyleNotch;
        UpdateNotchHeader();
        SectionLabel(L"Island shape", 18, 56, CardWidth - 4);
        Button(StyleNotch, L"Notch", 20, 78, 92, 32);
        Button(StylePill, L"Pill", 116, 78, 86, 32);
        Button(StyleActivity, L"Activity only", 206, 78, 130, 32);
        SectionLabel(L"Preferences", 18, 122, CardWidth - 4);
        Button(Themes, L"Theme", 20, 144, CardWidth - 8, 36);
        Button(AutoHide, L"Auto-hide", 20, 183, CardWidth - 8, 36);
        Button(SearchSettingsBtn, L"Search & browser", 20, 222, CardWidth - 8, 36);
        Button(ClickThroughToggle, L"Click-through", 20, 261, CardWidth - 8, 36);
        SectionLabel(L"Transparency", 18, 310, CardWidth - 4);
        Button(TransparencyToggle, L"Transparency mode", 20, 332, CardWidth - 8, 36);
        if (HWND slider = Add(TRACKBAR_CLASSW, L"", WS_TABSTOP | TBS_NOTICKS, Level, 52, 371, RightEdge - 64, 30)) {
            SendMessageW(slider, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
            SetWindowSubclass(slider, SliderProc, 1, 0);
            SetSliderPosition(TransparencyDensity());
        }
        Status(L"Hold Alt to hide notch  ·  Ctrl+Alt+N toggles");
        break;
    }
    case Page::Search: {
        Button(SearchBrowserBtn, L"Default", 192, 13, 94, 26);
        Button(Settings, L"Settings", SearchWidth - PageGutter - 88, 13, 88, 26);
        HWND edit = Add(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, SearchBox, 50, SearchFieldTop + 10, SearchWidth - PageGutter - 60, 18);
        if (edit) SetWindowSubclass(edit, SearchEditProc, 1, 0);
        HWND list = Add(WC_LISTBOXW, L"",
            WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            Devices, 20, SearchListTop + 5, SearchWidth - 40, SearchRowHeight * SearchMaxRows);
        if (list) {
            SetWindowSubclass(list, ListProc, 1, 0);
            if (!HighContrast()) SetWindowTheme(list, L"DarkMode_Explorer", nullptr);
        }
        const int searchBtnY = SearchListTop + SearchRowHeight * SearchMaxRows + 18;
        Button(Primary, L"Open", PageGutter, searchBtnY, 72, 26);
        Button(OpenTerminal, L"Open in terminal", 94, searchBtnY, 90, 26);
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
        SectionLabel(L"Global shortcut", 18, 60, CardWidth - 4);
        Button(HotkeyPreset1, L"Alt+Space", 20, 82, 92, 32);
        Button(HotkeyPreset2, L"Ctrl+Alt+Space", 116, 82, 124, 32);
        Button(HotkeyCapture, L"Custom shortcut", 244, 82, 92, 32);
        SectionLabel(L"Open web links with", 18, 126, CardWidth - 4);
        HWND list = Add(WC_LISTBOXW, L"",
            WS_TABSTOP | WS_VSCROLL | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS,
            Devices, 20, 148, CardWidth - 8, 96);
        if (list) {
            SetWindowSubclass(list, ListProc, 1, 0);
            if (!HighContrast()) SetWindowTheme(list, L"DarkMode_Explorer", nullptr);
        }
        Button(Primary, L"Use app", PageGutter, 254, 88, 28);
        Button(BrowseBrowser, L"Browse .exe…", 110, 254, 120, 28);
        Button(FallbackEngine, L"Google", 236, 254, RightEdge - 236, 28);
        UpdateHotkeyButtons();
        PopulateBrowsers();
        Status(L"Shortcuts: yt, gpt, opus, g, gh, ddg, w, maps, r");
        break;
    }
    }
    if (panel.active && !panel.suppressPageFade && !anim::reduceMotion) {
        panel.pageFadeStart = anim::Now();
        panel.pageAlphaFactor = 0.08f;
        SyncAlpha();
        StartAnimClock();
    } else {
        panel.pageFadeStart = 0;
        panel.pageAlphaFactor = 1.f;
        SyncAlpha();
    }
    InvalidateRect(panel.window, nullptr, HighContrast());
    if (returnToCustomize) SetFocus(Item(Customize));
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

void FinishLayoutDrag() {
    if (!panel.drag) return;
    panel.drag.reset();
    if (HWND captured = GetCapture(); captured && IsChild(panel.window, captured)) ReleaseCapture();
    Status(LayoutHelp);
    RedrawWindow(panel.window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
}

void ApplyLayout(ButtonLayout layout, std::optional<Action> focus = {}) {
    if (!SaveButtonLayout(layout.Save())) {
        StatusHold(L"Couldn’t save the button layout.");
        return;
    }
    Layout() = std::move(layout);
    panel.suppressPageFade = true;
    SetupPage(Page::Layout);
    panel.suppressPageFade = false;
    ilha::ResizeQuickControls();
    if (focus) {
        if (HWND button = Item(static_cast<Control>(LayoutFirst + static_cast<int>(*focus))))
            SetFocus(button);
    } else {
        SetFocus(Item(Back));
    }
    StatusHold(focus ? L"Layout saved." : L"Default layout restored.");
}

void MoveLayoutAction(Action action, bool header, std::size_t index) {
    auto layout = Layout();
    if (layout.Move(action, header, index)) ApplyLayout(std::move(layout), action);
}

std::optional<LayoutDrop> LayoutTarget(Action action, POINT point) {
    const float x = Dip(point.x), y = Dip(point.y);
    if (x < LayoutX - 6 || x > LayoutX + LayoutColumn * GridColumns + 4) return {};
    const bool header = y >= HeaderY - 6 && y < HeaderY + LayoutRow;
    if (!header && (y < ControlsY - 6 || y >= ControlsY + LayoutControlRows() * LayoutRow)) return {};
    const auto& actions = header ? Layout().header : Layout().controls;
    const int row = header ? 0 : std::max(0, static_cast<int>((y - ControlsY) / LayoutRow));
    const auto column = std::clamp(static_cast<int>((x - LayoutX + LayoutColumn / 2) / LayoutColumn),
                                   0, static_cast<int>(GridColumns));
    const bool alreadyInHeader = std::find(actions.begin(), actions.end(), action) != actions.end();
    const auto index = std::min(actions.size(), row * GridColumns + column);
    return LayoutDrop{ header, index, std::min(row, static_cast<int>(index / GridColumns)),
        !header || alreadyInHeader || actions.size() < ButtonLayout::MaxHeader };
}

bool LayoutPointer(HWND button, UINT message, LPARAM l) {
    const int index = GetDlgCtrlID(button) - LayoutFirst;
    if (index < 0 || static_cast<std::size_t>(index) >= Actions.size()) return false;
    const auto action = static_cast<Action>(index);
    if (message == WM_LBUTTONDOWN) {
        POINT point{ GET_X_LPARAM(l), GET_Y_LPARAM(l) };
        MapWindowPoints(button, panel.window, &point, 1);
        SetFocus(button);
        panel.drag = LayoutDrag{ action, point };
        SetCapture(button);
        return true;
    }
    if (!panel.drag || panel.drag->action != action) return false;
    if (message == WM_CAPTURECHANGED || message == WM_CANCELMODE) {
        FinishLayoutDrag();
        return true;
    }
    if (message != WM_MOUSEMOVE && message != WM_LBUTTONUP) return false;
    POINT point{ GET_X_LPARAM(l), GET_Y_LPARAM(l) };
    MapWindowPoints(button, panel.window, &point, 1);
    const bool began = !panel.drag->moving &&
        (std::abs(point.x - panel.drag->origin.x) >= Px(4) || std::abs(point.y - panel.drag->origin.y) >= Px(4));
    if (began) panel.drag->moving = true;
    if (message == WM_LBUTTONUP) {
        const auto target = panel.drag->moving ? LayoutTarget(action, point) : std::nullopt;
        FinishLayoutDrag();
        if (target && target->allowed) MoveLayoutAction(action, target->header, target->index);
        else if (target) StatusHold(L"The notch header is full. Move a button out first.");
        return true;
    }
    if (panel.drag->moving) {
        const auto target = LayoutTarget(action, point);
        const bool changed = target != panel.drag->drop;
        panel.drag->drop = target;
        SetCursor(LoadCursorW(nullptr, panel.drag->drop && panel.drag->drop->allowed ? IDC_SIZEALL : IDC_NO));
        if (changed || began) {
            if (panel.tooltip) SendMessageW(panel.tooltip, TTM_POP, 0, 0);
            if (!target) Status(L"Drag to a section to place the button.");
            else if (!target->allowed) Status(L"The notch header is full.");
            else Status(target->header ? L"Release to place in the notch header." : L"Release to place in Quick Controls.");
            RedrawWindow(panel.window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN);
        }
    }
    return true;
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
            RefreshDevices(true);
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
        if (panel.toggleHotspotPending && !Busy()) {
            panel.toggleHotspotPending = false;
            ToggleHotspot();
        }
        for (Control id : { Prev, Play, Next }) Enable(id, ilha::MediaAvailable());
        Write(Item(Play), ilha::MediaPlaying() ? L"Pause" : L"Play");
        if (GetTickCount64() >= panel.statusHoldUntil)
            Status(ilha::MediaAvailable() ? L"Quick Controls" : L"No media playing");
    } else if (panel.page == Page::Layout && !panel.drag && panel.statusHoldUntil &&
               GetTickCount64() >= panel.statusHoldUntil) {
        StatusHold(LayoutHelp, 0);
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
    } else if (panel.page == Page::Notch) {
        if (!TransparencyMode()) {
            SetTransparencyMode(true);
            RECT iconBox{ Px(26), Px(374), Px(50), Px(398) };
            InvalidateRect(panel.window, &iconBox, FALSE);
        }
        SetTransparencyDensity(value);
        UpdateNotchHeader();
        if (HWND btn = Item(TransparencyToggle)) InvalidateRect(btn, nullptr, FALSE);
        InvalidateRect(slider, nullptr, FALSE);
    }
}

void Command(int id, int notify) {
    if ((id == Password || id == SearchBox) && (notify == EN_SETFOCUS || notify == EN_KILLFOCUS)) {
        InvalidatePromptFrame();
        if (HWND edit = Item(static_cast<Control>(id))) InvalidateRect(edit, nullptr, FALSE);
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
    case Customize:
        SetupPage(Page::Layout);
        SetFocus(Item(Back));
        break;
    case ResetLayout: ApplyLayout(ButtonLayout::Defaults()); break;
    case WifiTab: SetupPage(Page::Wifi); break;
    case BluetoothTab: SetupPage(Page::Bluetooth); break;
    case SoundTab: SetupPage(Page::Sound); break;
    case DisplayTab: SetupPage(Page::Display); break;
    case NotchTab: SetupPage(Page::Notch); break;
    case SearchTab: SetupPage(Page::Search); break;
    case SearchSettingsBtn:
    case SearchBrowserBtn: SetupPage(Page::SearchSettings); break;
    case Timer: ilha::OpenQuickTimer(); break;
    case Shelf: ilha::OpenQuickShelf(); break;
    case HomeShortcut: ilha::OpenQuickHome(); break;
    case ClipboardShortcut: ilha::OpenQuickClipboard(); break;
    case SystemShortcut: ilha::OpenQuickSystem(); break;
    case Prev: ilha::QuickPlayback(3); break;
    case Play: ilha::QuickPlayback(1); break;
    case Next: ilha::QuickPlayback(2); break;
    case Lyrics:
        ToggleLyrics();
        Write(Item(Lyrics), shell::Setting(L"lyrics", L"1") == L"0" ? L"Lyrics off" : L"Lyrics on");
        break;
    case RadioToggle: RequestRadio(); break;
    case HotspotToggle: ToggleHotspot(); break;
    case Refresh: RefreshDevices(true); break;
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
    case Settings:
        switch (panel.page) {
        case Page::Wifi: OpenSettings(L"ms-settings:network-wifi"); break;
        case Page::Bluetooth: OpenSettings(L"ms-settings:bluetooth"); break;
        case Page::Sound: OpenSettings(L"ms-settings:sound"); break;
        case Page::Display: OpenSettings(L"ms-settings:display"); break;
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
        Write(Item(FallbackEngine), next == std::wstring_view(L"yt") ? L"YouTube"
            : next == std::wstring_view(L"ddg") ? L"DDG" : L"Google");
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
        UpdateNotchHeader();
        if (HWND btn = Item(Themes)) InvalidateRect(btn, nullptr, FALSE);
        break;
    case AutoHide:
        panel.modalOpen = true;
        OpenAutoHide(panel.window);
        panel.modalOpen = false;
        if (HWND btn = Item(AutoHide)) InvalidateRect(btn, nullptr, FALSE);
        break;
    case ClickThroughToggle: {
        const bool next = !ClickThrough();
        SetClickThrough(next);
        if (HWND btn = Item(ClickThroughToggle)) InvalidateRect(btn, nullptr, FALSE);
        Status(next ? L"Click-through on  ·  Use Ctrl+Alt+N or Tray to control." : L"Hold Alt to hide notch  ·  Ctrl+Alt+N toggles");
        break;
    }
    case TransparencyToggle: {
        const bool next = !TransparencyMode();
        SetTransparencyMode(next);
        UpdateNotchHeader();
        RECT iconBox{ Px(26), Px(374), Px(50), Px(398) };
        InvalidateRect(panel.window, &iconBox, FALSE);
        if (HWND btn = Item(TransparencyToggle)) InvalidateRect(btn, nullptr, FALSE);
        if (HWND slider = Item(Level)) InvalidateRect(slider, nullptr, FALSE);
        break;
    }
    case StyleNotch:
    case StylePill:
    case StyleActivity:
        panel.activeStyle = id;
        SetNotchStyle(id - StyleNotch);
        UpdateNotchHeader();
        for (Control style : { StyleNotch, StylePill, StyleActivity })
            if (HWND button = Item(style)) InvalidateRect(button, nullptr, FALSE);
        break;
    }
    if (notify != EN_CHANGE && notify != LBN_SETFOCUS && notify != LBN_KILLFOCUS)
        ilha::TouchQuickControls();
}

D2D1_COLOR_F ListAccentColor(int accentKind) {
    switch (accentKind) {
    case 1: return AccentBlue();
    case 2: return AccentGreen();
    case 3: return AccentAmber();
    case 4: return AccentPurple();
    default: return D2D1::ColorF(0.65f, 0.68f, 0.74f, 1.f);
    }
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
        const COLORREF listBg = ChipFill(CardFillPct);
        if (auto* rt = BeginCanvas(widthPx, heightPx, listBg)) {
            auto* br = panel.canvas.brush.get();
            const float wDip = Dip(widthPx), hDip = Dip(heightPx);
            const int rowId = static_cast<int>(item.itemID);
            auto& rowAnim = panel.rowAnims[rowId];
            const float targetHover = hovered ? 1.f : 0.f;
            if (!rowAnim.init || anim::reduceMotion) {
                rowAnim.hover = anim::reduceMotion ? targetHover : 0.f;
                rowAnim.init = true;
            }
            rowAnim.target = targetHover;
            if (!anim::reduceMotion && std::fabs(rowAnim.hover - rowAnim.target) > 0.004f)
                StartAnimClock();

            const D2D1_RECT_F rowRect = D2D1::RectF(1.f, 1.5f, wDip - 1.f, hDip - 1.5f);
            const float rad = Leopard() ? 5.f : 8.f;
            if (selected) DrawChip(rt, br, rowRect, rad, 1.f, 0.f, Leopard() ? 1.f : 0.f);
            else if (rowAnim.hover > 0.005f) {
                br->SetColor(D2D1::ColorF(1, 1, 1, 0.07f * rowAnim.hover));
                rt->FillRoundedRectangle(D2D1::RoundedRect(rowRect, rad, rad), br);
            }

            ListRow meta;
            if (item.itemID < panel.listRows.size()) {
                meta = panel.listRows[item.itemID];
            } else {
                meta.title = text;
            }

            float leftEdge = 10.f;
            if (meta.glyph) {
                const D2D1_COLOR_F accent = ListAccentColor(meta.accentKind);
                const float badgeS = std::min(22.f, hDip - 9.f);
                const float badgeY = (hDip - badgeS) / 2.f;
                const D2D1_RECT_F badgeBox = D2D1::RectF(7.f, badgeY, 7.f + badgeS, badgeY + badgeS);
                const bool coloredBadge = meta.active || meta.accentKind > 0;
                const D2D1_COLOR_F badgeFill = selected && Leopard()
                    ? D2D1::ColorF(1, 1, 1, 0.22f)
                    : coloredBadge ? D2D1::ColorF(accent.r, accent.g, accent.b, meta.active ? 0.24f : 0.16f)
                                   : D2D1::ColorF(1, 1, 1, 0.08f);
                const D2D1_COLOR_F glyphInk = selected && Leopard()
                    ? D2D1::ColorF(1, 1, 1, 0.98f)
                    : coloredBadge ? accent : D2D1::ColorF(0.86f, 0.88f, 0.92f, 0.92f);
                auto glyphSvg = [&](wchar_t g) -> std::string_view {
                    switch (g) {
                    case 0xE701: return ButtonPath(WifiTab);
                    case 0xE702: return ButtonPath(BluetoothTab);
                    case 0xE7F5:
                    case 0xE767: return vector_icons::Sound;
                    case 0xE706: return vector_icons::Display;
                    case 0xE704: return ButtonPath(HotspotToggle);
                    case 0xE9E9: return ButtonPath(NotchTab);
                    case 0xE713: return vector_icons::Gear;
                    case 0xE916: return vector_icons::Timer;
                    case 0xE7B8: return vector_icons::Shelf;
                    case 0xE9D9: return vector_icons::System;
                    case 0xE8B7: return vector_icons::Folder;
                    case 0xE8A5: return vector_icons::File;
                    case 0xE774: return vector_icons::Globe;
                    case 0xE8EF: return vector_icons::Calc;
                    case 0xE71D: return vector_icons::AppWindow;
                    default: return {};
                    }
                };
                DrawIconBadge(rt, br, badgeBox, badgeFill, glyphSvg(meta.glyph), meta.glyph, glyphInk, badgeS / 2.f);
                leftEdge = badgeBox.right + 9.f;
            }

            float rightLimit = wDip - 10.f;
            if (!meta.tag.empty() && panel.canvas.tfBadge) {
                const float tagW = std::min(std::ceil(ui::TextWidth(panel.canvas.tfBadge.get(), meta.tag)) + 12.f, wDip * 0.42f);
                const float tagH = 17.f;
                const float tagY = (hDip - tagH) / 2.f;
                const D2D1_RECT_F tagRect = D2D1::RectF(rightLimit - tagW, tagY, rightLimit, tagY + tagH);
                const D2D1_COLOR_F accent = ListAccentColor(meta.active ? 2 : meta.accentKind);
                const D2D1_COLOR_F pillBg = selected && Leopard()
                    ? D2D1::ColorF(1, 1, 1, 0.22f)
                    : meta.active ? D2D1::ColorF(accent.r, accent.g, accent.b, 0.20f)
                                  : D2D1::ColorF(1, 1, 1, 0.08f);
                const D2D1_COLOR_F pillFg = selected && Leopard()
                    ? D2D1::ColorF(1, 1, 1, 0.96f)
                    : meta.active ? accent : D2DColor(Secondary);
                br->SetColor(pillBg);
                rt->FillRoundedRectangle(D2D1::RoundedRect(tagRect, tagH / 2.f, tagH / 2.f), br);
                panel.canvas.tfBadge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                DrawD2DText(rt, br, panel.canvas.tfBadge.get(), meta.tag, tagRect, pillFg);
                rightLimit = tagRect.left - 6.f;
            }
            if (meta.secured && panel.canvas.factory) {
                const D2D1_RECT_F lockRect = D2D1::RectF(rightLimit - 14.f, (hDip - 14.f) / 2.f, rightLimit, (hDip + 14.f) / 2.f);
                br->SetColor(selected && Leopard() ? D2D1::ColorF(1, 1, 1, 0.88f) : D2DColor(Secondary));
                DrawSvgIcon(rt, br, LockIconPath, lockRect, panel.canvas.factory.get(), panel.canvas.icons, 12.f, 1.8f);
                rightLimit -= 18.f;
            }

            const bool twoLine = !meta.detail.empty() && hDip >= 31.f && panel.canvas.tfRowTitle && panel.canvas.tfRowSub;
            if (twoLine) {
                const float midY = hDip * 0.50f;
                panel.canvas.tfRowTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, panel.canvas.tfRowTitle.get(), meta.title,
                            D2D1::RectF(leftEdge, 2.f, std::max(leftEdge, rightLimit), midY + 1.f),
                            D2DColor(Foreground));
                panel.canvas.tfRowSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, panel.canvas.tfRowSub.get(), meta.detail,
                            D2D1::RectF(leftEdge, midY - 1.f, std::max(leftEdge, rightLimit), hDip - 2.f),
                            selected && Leopard() ? D2D1::ColorF(1, 1, 1, 0.82f) : D2DColor(Secondary));
            } else {
                auto* titleFmt = (meta.active || selected) && panel.canvas.tfChip
                    ? panel.canvas.tfChip.get() : panel.canvas.tfBody.get();
                if (titleFmt) {
                    titleFmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    DrawD2DText(rt, br, titleFmt, meta.title,
                                D2D1::RectF(leftEdge, 0.f, std::max(leftEdge, rightLimit), hDip), D2DColor(Foreground));
                }
            }
            if (focused) {
                br->SetColor(D2D1::ColorF(1, 1, 1, 0.42f));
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

void DrawOverviewGroup(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush,
                       const OverviewGroup& group, float offsetX = 0, float offsetY = 0) {
    D2D1_RECT_F bounds = D2D1::RectF(group.x - offsetX, group.y - offsetY,
        group.x + group.width - offsetX, group.y + group.height - offsetY);
    const float radius = Leopard() ? 6.f : 12.f;
    const bool shortcuts = group.y == 54;
    brush->SetColor(D2DColor(ChipFill(shortcuts ? 5 : 9)));
    rt->FillRoundedRectangle(D2D1::RoundedRect(bounds, radius, radius), brush);
    bounds.left += 0.5f;
    bounds.top += 0.5f;
    bounds.right -= 0.5f;
    bounds.bottom -= 0.5f;
    brush->SetColor(D2D1::ColorF(1, 1, 1, shortcuts ? 0.075f : 0.12f));
    rt->DrawRoundedRectangle(D2D1::RoundedRect(bounds, radius - 0.5f, radius - 0.5f), brush);

    const int count = group.Count();
    if (group.y != 8) return;
    brush->SetColor(D2D1::ColorF(1, 1, 1, 0.10f));
    for (int i = 1; i < count; ++i) {
        const float x = group.x + group.width * i / count - offsetX;
        rt->DrawLine(D2D1::Point2F(x, bounds.top + 9), D2D1::Point2F(x, bounds.bottom - 9), brush);
    }
}

void DrawOverviewButton(ID2D1RenderTarget* rt, ID2D1SolidColorBrush* brush, const DRAWITEMSTRUCT& item,
                        float width, float height, float hoverBlend, float pressBlend, float selectBlend,
                        bool selected, bool disabled) {
    const auto id = item.CtlID;
    POINT origin{};
    MapWindowPoints(item.hwndItem, panel.window, &origin, 1);
    for (const auto& group : panel.overviewGroups) {
        if (std::none_of(group.actions.begin(), group.actions.end(),
                [id](const auto& action) { return action.id == id; })) continue;
        DrawOverviewGroup(rt, brush, group, Dip(origin.x), Dip(origin.y));
        break;
    }

    const bool primary = id == Play;
    const bool focused = (item.itemState & ODS_FOCUS) != 0;
    const auto inset = D2D1::RectF(4, 4, width - 4, height - 4);
    const auto action = D2D1::RoundedRect(inset, 8, 8);
    if (primary) {
        const float restAlpha = 0.22f + 0.14f * hoverBlend;
        const float alpha = disabled ? 0.08f : restAlpha + (0.63f - restAlpha) * pressBlend;
        brush->SetColor(D2D1::ColorF(1, 1, 1, alpha));
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(width / 2, height / 2), 13, 13), brush);
    } else if (hoverBlend > 0.005f || pressBlend > 0.005f || selectBlend > 0.005f) {
        const auto neutral = D2D1::ColorF(1, 1, 1, std::max(0.09f * hoverBlend, 0.18f * pressBlend));
        const float selAlpha = 0.12f + 0.07f * hoverBlend + 0.06f * pressBlend;
        const auto selCol = D2D1::ColorF(0.42f, 0.71f, 0.95f, selAlpha);
        brush->SetColor(LerpColor(neutral, selCol, selectBlend));
        rt->FillRoundedRectangle(action, brush);
    }

    const auto neutralInk = D2D1::ColorF(0.90f, 0.92f, 0.95f);
    const auto selectInk = D2D1::ColorF(0.72f, 0.87f, 1.f);
    const auto ink = disabled ? D2D1::ColorF(0.70f, 0.74f, 0.79f, 0.48f)
        : LerpColor(neutralInk, selectInk, selectBlend);
    brush->SetColor(ink);
    DrawSvgIcon(rt, brush, ButtonPath(id, id == Lyrics && selected), width, height);
    if (id == HotspotToggle && selected && !disabled)
        rt->FillEllipse(D2D1::Ellipse(D2D1::Point2F(width - 9, 9), 1.8f, 1.8f), brush);
    if (focused) {
        brush->SetColor(D2D1::ColorF(0.69f, 0.83f, 1.f, 0.85f));
        rt->DrawRoundedRectangle(action, brush);
    }
}

std::wstring ButtonCaption(HWND window, UINT id, Action editorAction) {
    if (editorAction != Action::Count) {
        constexpr const wchar_t* captions[] {
            L"Home", L"Timer", L"Clipboard", L"Shelf", L"System", L"Wi-Fi", L"Bluetooth", L"Hotspot",
            L"Sound", L"Display", L"Search", L"Notch", L"Previous", L"Play", L"Next", L"Lyrics"
        };
        static_assert(std::size(captions) == Actions.size());
        return captions[static_cast<std::size_t>(editorAction)];
    }
    if (id == OpenTerminal) return L"Terminal";
    if (id == Settings && panel.page == Page::Search) return L"Settings";
    if (id == StyleActivity) return L"Activity only";
    wchar_t text[160]{};
    GetWindowTextW(window, text, static_cast<int>(std::size(text)));
    if (id == HotkeyCapture && std::wstring_view(text) == L"Custom shortcut") return L"Custom…";
    return text;
}

ButtonRole RoleForButton(UINT id, bool editorButton) {
    if (editorButton) return ButtonRole::EditorTile;
    if (id == Back) return ButtonRole::BackCircle;
    if (id == Primary || id == Submit) return ButtonRole::PrimaryCta;
    if (id == RadioToggle || id == HotspotToggle) return ButtonRole::ToggleCard;
    if (id == StyleNotch || id == StylePill || id == StyleActivity ||
        id == HotkeyPreset1 || id == HotkeyPreset2 || id == HotkeyCapture) return ButtonRole::Segment;
    if (panel.page == Page::Notch && (id == Themes || id == AutoHide || id == SearchSettingsBtn ||
                                      id == ClickThroughToggle || id == TransparencyToggle))
        return ButtonRole::SettingsRow;
    if (id == Remember) return ButtonRole::CheckboxRow;
    if (id == Mute) return ButtonRole::MutePill;
    return ButtonRole::SecondaryPill;
}

LRESULT DrawButton(const DRAWITEMSTRUCT& item) {
    if (item.CtlType == ODT_LISTBOX) return DrawListItem(item);
    const bool disabled = (item.itemState & ODS_DISABLED) != 0;
    const bool contrast = HighContrast();
    POINT cursor{};
    const bool hover = !disabled && GetCursorPos(&cursor) && WindowFromPoint(cursor) == item.hwndItem;
    const bool pressed = (item.itemState & ODS_SELECTED) != 0;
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
    const bool overviewWifiOn = panel.page == Page::Overview && item.CtlID == WifiTab &&
        panel.wifiOverviewRadio == RadioState::On;
    const bool overviewBtOn = panel.page == Page::Overview && item.CtlID == BluetoothTab &&
        panel.btOverviewRadio == RadioState::On;
    const bool editorButton = panel.page == Page::Layout && item.CtlID >= LayoutFirst &&
        item.CtlID - LayoutFirst < Actions.size();
    const auto editorAction = editorButton ? static_cast<Action>(item.CtlID - LayoutFirst) : Action::Count;
    const auto id = editorButton ? static_cast<UINT>(Info(editorAction).id) : item.CtlID;
    const bool labeled = panel.page != Page::Overview || id == Customize;
    const auto caption = labeled ? ButtonCaption(item.hwndItem, id, editorAction) : std::wstring{};
    const bool lyricsEnabled = id == Lyrics && shell::Setting(L"lyrics", L"1") != L"0";
    const bool selected = static_cast<int>(id) == panel.activeStyle || hotkeySelected || hotspotSelected ||
        overviewWifiOn || overviewBtOn || (id == RadioToggle && panel.radio == RadioState::On) ||
        (id == Mute && panel.audio.muted) || (id == Remember && panel.remember) || lyricsEnabled ||
        (id == ClickThroughToggle && ClickThrough()) || (id == TransparencyToggle && TransparencyMode());
    const auto& rect = item.rcItem;
    const int widthPx = rect.right - rect.left;
    const int heightPx = rect.bottom - rect.top;
    const ButtonRole role = RoleForButton(id, editorButton);
    auto& anim = panel.controlAnims[item.CtlID];
    const float targetHover = hover ? 1.f : 0.f;
    const float targetPress = pressed ? 1.f : 0.f;
    const float targetSelect = selected ? 1.f : 0.f;
    if (!anim.init || anim::reduceMotion) {
        anim.hover = anim::reduceMotion ? targetHover : 0.f;
        anim.press = anim::reduceMotion ? targetPress : 0.f;
        anim.toggle = targetSelect;
        anim.init = true;
    }
    anim.targetHover = targetHover;
    anim.targetPress = targetPress;
    anim.targetToggle = targetSelect;
    if (!anim::reduceMotion && (std::fabs(anim.hover - anim.targetHover) > 0.004f ||
                                std::fabs(anim.press - anim.targetPress) > 0.004f ||
                                std::fabs(anim.toggle - anim.targetToggle) > 0.004f)) {
        StartAnimClock();
    }
    const float hoverB = anim.hover;
    const float pressB = anim.press;
    const float selectB = anim.toggle;

    const COLORREF clear = contrast ? GetSysColor(COLOR_WINDOW)
        : (role == ButtonRole::EditorTile || role == ButtonRole::Segment ||
           role == ButtonRole::SettingsRow || role == ButtonRole::CheckboxRow ||
           role == ButtonRole::MutePill) ? ChipFill(CardFillPct) : panel.surface;

    if (auto* rt = BeginCanvas(widthPx, heightPx, clear)) {
        auto* br = panel.canvas.brush.get();
        const float wDip = Dip(widthPx), hDip = Dip(heightPx);
        if (!labeled && !contrast) {
            DrawOverviewButton(rt, br, item, wDip, hDip, hoverB, pressB, selectB, selected, disabled);
            EndCanvas(item.hDC, rect.left, rect.top, widthPx, heightPx);
            return TRUE;
        }

        const D2D1_RECT_F full = D2D1::RectF(0.f, 0.f, wDip, hDip);
        const float rad = editorButton ? (Leopard() ? 5.f : 9.f)
            : std::min(ChipRadius(hDip), std::min(wDip, hDip) / 2.f);
        const auto path = ButtonPath(id, lyricsEnabled || (editorButton && id == Lyrics));

        if (contrast) {
            br->SetColor(D2DColor(GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_BTNFACE)));
            rt->FillRoundedRectangle(D2D1::RoundedRect(full, rad, rad), br);
            br->SetColor(D2DColor(GetSysColor(COLOR_BTNTEXT)));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(0.5f, 0.5f, wDip - 0.5f, hDip - 0.5f), rad, rad), br);
            const auto ink = D2DColor(GetSysColor(disabled ? COLOR_GRAYTEXT : selected ? COLOR_HIGHLIGHTTEXT : COLOR_BTNTEXT));
            br->SetColor(ink);
            if (editorButton) {
                DrawSvgIcon(rt, br, path, D2D1::RectF(0, 2, wDip, 25),
                            panel.canvas.factory.get(), panel.canvas.icons, 16.f, 1.9f);
                DrawD2DText(rt, br, panel.canvas.tfTile.get(), caption, D2D1::RectF(1, 25, wDip - 1, hDip - 3), ink);
            } else if (panel.canvas.tfChip && !caption.empty() && role != ButtonRole::BackCircle) {
                panel.canvas.tfChip->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                DrawD2DText(rt, br, panel.canvas.tfChip.get(), caption, D2D1::RectF(4, 0, wDip - 4, hDip), ink);
            } else {
                DrawSvgIcon(rt, br, path, wDip, hDip);
            }
        } else if (role == ButtonRole::BackCircle) {
            const float r = Leopard() ? 6.f : hDip / 2.f;
            DrawChip(rt, br, full, r, hoverB, pressB, 0.f);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.85f + 0.11f * hoverB + 0.04f * pressB * (1.f - hoverB)));
            DrawSvgIcon(rt, br, path, D2D1::RectF(-1.f, 0.f, wDip - 1.f, hDip),
                        panel.canvas.factory.get(), panel.canvas.icons, 15.f, 2.2f);
        } else if (role == ButtonRole::ToggleCard) {
            const float cRad = CardRadius();
            const int cardFill = static_cast<int>(std::lround(5.f + 3.f * hoverB + 2.f * pressB));
            DrawCard(rt, br, full, cRad, cardFill, 0.11f + 0.09f * selectB + 0.03f * hoverB, false);
            const bool isWifi = id == RadioToggle && panel.page == Page::Wifi;
            const bool isBt = id == RadioToggle && panel.page == Page::Bluetooth;
            const bool isHotspot = id == HotspotToggle;
            const bool isBusy = (isHotspot && panel.hotspot.state == HotspotState::Busy) ||
                (!isHotspot && Busy());
            const D2D1_COLOR_F activeColor = isHotspot ? AccentGreen() : AccentBlue();
            const D2D1_COLOR_F badgeBg = (isHotspot && panel.hotspot.state == HotspotState::Busy)
                ? AccentAmber()
                : LerpColor(D2D1::ColorF(1, 1, 1, 0.11f), activeColor, selectB);
            const float badgeS = 28.f;
            const float badgeY = (hDip - badgeS) / 2.f;
            DrawIconBadge(rt, br, D2D1::RectF(10.f, badgeY, 10.f + badgeS, badgeY + badgeS),
                          badgeBg, path, 0, D2D1::ColorF(1, 1, 1, disabled && !selected ? 0.55f : 0.98f),
                          Leopard() ? 7.f : badgeS / 2.f);

            const std::wstring titleText = isWifi ? L"Wi-Fi" : isBt ? L"Bluetooth" : L"Hotspot";
            std::wstring subText;
            if (isHotspot) {
                subText = panel.hotspot.state == HotspotState::On ? L"Sharing"
                    : panel.hotspot.state == HotspotState::Busy ? L"Updating…"
                    : panel.hotspot.state == HotspotState::Unavailable ? L"Unavailable" : L"Off";
            } else {
                subText = panel.radio == RadioState::On ? (isBt ? L"Discoverable" : L"On")
                    : panel.radio == RadioState::Off ? L"Off" : L"Checking…";
            }
            const float switchW = 30.f, switchH = 16.f;
            const float switchX = wDip - 10.f - switchW;
            const float switchY = (hDip - switchH) / 2.f;
            DrawToggleSwitch(rt, br, D2D1::RectF(switchX, switchY, switchX + switchW, switchY + switchH),
                             selectB, activeColor);
            const float textLeft = 10.f + badgeS + 9.f;
            const float textRight = switchX - 6.f;
            if (panel.canvas.tfRowTitle) {
                panel.canvas.tfRowTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, panel.canvas.tfRowTitle.get(), titleText,
                            D2D1::RectF(textLeft, 6.f, textRight, hDip * 0.54f),
                            D2D1::ColorF(1, 1, 1, isBusy ? 0.65f : 0.96f));
            }
            if (panel.canvas.tfRowSub) {
                panel.canvas.tfRowSub->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                const auto onSubColor = D2D1::ColorF(activeColor.r * 0.5f + 0.5f, activeColor.g * 0.5f + 0.5f, activeColor.b * 0.5f + 0.5f, 0.95f);
                DrawD2DText(rt, br, panel.canvas.tfRowSub.get(), subText,
                            D2D1::RectF(textLeft, hDip * 0.48f, textRight, hDip - 6.f),
                            LerpColor(D2DColor(Secondary), onSubColor, selectB));
            }
        } else if (role == ButtonRole::Segment) {
            const float sRad = Leopard() ? 4.f : Glassy() ? hDip / 2.f : 8.f;
            if (Leopard()) {
                if (selectB > 0.01f || hoverB > 0.01f || pressB > 0.01f)
                    DrawChip(rt, br, full, sRad, hoverB, pressB, selectB);
            } else {
                const float selAlpha = 0.17f + 0.04f * hoverB + 0.05f * pressB * (1.f - hoverB);
                const float idleAlpha = std::max(0.08f * hoverB, 0.13f * pressB);
                const float segAlpha = idleAlpha * (1.f - selectB) + selAlpha * selectB;
                if (segAlpha > 0.005f) {
                    br->SetColor(D2D1::ColorF(1, 1, 1, segAlpha));
                    rt->FillRoundedRectangle(D2D1::RoundedRect(full, sRad, sRad), br);
                }
                if (selectB > 0.01f) {
                    if (Glassy()) {
                        vidro::Borda(rt, full, sRad, 1.f, true, panel.theme == Theme::Golden ? 0.9f : 0.6f, true, 0.9f * selectB);
                    } else {
                        br->SetColor(D2D1::ColorF(1, 1, 1, 0.26f * selectB));
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(
                            D2D1::RectF(0.5f, 0.5f, wDip - 0.5f, hDip - 0.5f), sRad - 0.5f, sRad - 0.5f), br, 1.f);
                    }
                }
            }
            const bool showIcon = id == StyleNotch || id == StylePill || id == StyleActivity;
            const float hoverInk = 0.72f + 0.18f * hoverB;
            const auto ink = D2D1::ColorF(1, 1, 1, hoverInk + (1.f - hoverInk) * selectB);
            br->SetColor(ink);
            if (showIcon && panel.canvas.tfChip) {
                constexpr float IconBox = 18.f, Gap = 4.f, Pad = 6.f;
                auto* fmt = panel.canvas.tfChip.get();
                const float avail = std::max(0.f, wDip - IconBox - Gap - 2 * Pad);
                const float textW = std::min(avail, ui::TextWidth(fmt, caption) + 1.f);
                const float left = (wDip - IconBox - Gap - textW) / 2.f;
                DrawSvgIcon(rt, br, path, D2D1::RectF(left, 0, left + IconBox, hDip),
                            panel.canvas.factory.get(), panel.canvas.icons, 15.f, 1.9f);
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, fmt, caption, D2D1::RectF(left + IconBox + Gap, 0, wDip - Pad, hDip), ink);
            } else if (panel.canvas.tfChip) {
                panel.canvas.tfChip->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                DrawD2DText(rt, br, panel.canvas.tfChip.get(), caption, D2D1::RectF(6.f, 0, wDip - 6.f, hDip), ink);
            }
        } else if (role == ButtonRole::SettingsRow) {
            const float rRad = Leopard() ? 4.f : 8.f;
            const float bgAlpha = std::max(0.06f * hoverB, 0.12f * pressB);
            if (bgAlpha > 0.005f) {
                br->SetColor(D2D1::ColorF(1, 1, 1, bgAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(full, rRad, rRad), br);
            }
            const D2D1_COLOR_F teal = D2D1::ColorF(0.20f, 0.78f, 0.90f, 1.f);
            const D2D1_COLOR_F indigo = D2D1::ColorF(0.37f, 0.36f, 0.90f, 1.f);
            const D2D1_COLOR_F badgeColor = id == Themes ? AccentPurple()
                : id == AutoHide ? AccentAmber()
                : id == ClickThroughToggle ? indigo
                : id == TransparencyToggle ? teal : AccentBlue();
            const float badgeS = 24.f;
            const float badgeY = (hDip - badgeS) / 2.f;
            DrawIconBadge(rt, br, D2D1::RectF(10.f, badgeY, 10.f + badgeS, badgeY + badgeS),
                          badgeColor, path, 0, D2D1::ColorF(1, 1, 1, 0.98f), Leopard() ? 6.f : 7.f);
            float rightBound = wDip - 22.f;
            if (id == ClickThroughToggle || id == TransparencyToggle) {
                const float swW = 30.f, swH = 16.f;
                const float swX = wDip - 10.f - swW;
                const float swY = (hDip - swH) / 2.f;
                const D2D1_COLOR_F swColor = id == TransparencyToggle ? teal : indigo;
                DrawToggleSwitch(rt, br, D2D1::RectF(swX, swY, swX + swW, swY + swH), selectB, swColor);
                float valW = 0.f;
                if (id == TransparencyToggle && panel.canvas.tfSupport) {
                    const std::wstring pctLabel = TransparencyMode()
                        ? std::to_wstring(TransparencyDensity()) + L"%" : L"Off";
                    valW = std::min(54.f, std::ceil(ui::TextWidth(panel.canvas.tfSupport.get(), pctLabel)) + 6.f);
                    panel.canvas.tfSupport->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                    DrawD2DText(rt, br, panel.canvas.tfSupport.get(), pctLabel,
                                D2D1::RectF(swX - valW - 8.f, 0, swX - 8.f, hDip),
                                TransparencyMode() ? D2D1::ColorF(0.45f, 0.88f, 0.98f, 0.98f) : D2DColor(Secondary));
                }
                rightBound = swX - valW - 12.f;
            } else {
                const std::wstring rightVal = id == Themes ? ActiveThemeLabel()
                    : id == AutoHide ? ActiveAutoHideLabel()
                    : FormatHotkey(SearchHotkey().modifiers, SearchHotkey().vk);
                const float chevLeft = wDip - 22.f;
                br->SetColor(D2DColor(Secondary));
                DrawSvgIcon(rt, br, ButtonPath(ChevronRight), D2D1::RectF(chevLeft, 0, wDip - 6.f, hDip),
                            panel.canvas.factory.get(), panel.canvas.icons, 13.f, 2.f);
                float valW = 0.f;
                if (panel.canvas.tfSupport && !rightVal.empty()) {
                    valW = std::min(120.f, std::ceil(ui::TextWidth(panel.canvas.tfSupport.get(), rightVal)) + 6.f);
                    panel.canvas.tfSupport->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
                    DrawD2DText(rt, br, panel.canvas.tfSupport.get(), rightVal,
                                D2D1::RectF(chevLeft - valW - 4.f, 0, chevLeft - 2.f, hDip), D2DColor(Secondary));
                }
                rightBound = chevLeft - valW - 10.f;
            }
            if (panel.canvas.tfRowTitle) {
                panel.canvas.tfRowTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, panel.canvas.tfRowTitle.get(), caption,
                            D2D1::RectF(10.f + badgeS + 10.f, 0, rightBound, hDip), D2DColor(Foreground));
            }
        } else if (role == ButtonRole::CheckboxRow) {
            const float rRad = Leopard() ? 4.f : 7.f;
            const float bgAlpha = std::max(0.05f * hoverB, 0.10f * pressB);
            if (bgAlpha > 0.005f) {
                br->SetColor(D2D1::ColorF(1, 1, 1, bgAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(full, rRad, rRad), br);
            }
            const float boxS = 16.f;
            const float boxY = (hDip - boxS) / 2.f;
            const D2D1_RECT_F box = D2D1::RectF(4.f, boxY, 4.f + boxS, boxY + boxS);
            br->SetColor(LerpColor(D2D1::ColorF(1, 1, 1, 0.12f),
                                   Leopard() ? AccentBlue() : D2D1::ColorF(1, 1, 1, 0.94f), selectB));
            rt->FillRoundedRectangle(D2D1::RoundedRect(box, 4.f, 4.f), br);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.30f + 0.10f * selectB));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(box, 4.f, 4.f), br, 1.f);
            if (selectB > 0.01f) {
                auto checkInk = Leopard() ? D2D1::ColorF(1, 1, 1, selectB) : D2D1::ColorF(0.06f, 0.06f, 0.08f, selectB);
                br->SetColor(checkInk);
                DrawSvgIcon(rt, br, ButtonPath(Remember), box, panel.canvas.factory.get(), panel.canvas.icons, 12.f, 2.4f);
            }
            if (panel.canvas.tfBody) {
                panel.canvas.tfBody->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, panel.canvas.tfBody.get(), caption,
                            D2D1::RectF(box.right + 9.f, 0, wDip - 4.f, hDip), D2DColor(Foreground));
            }
        } else if (role == ButtonRole::MutePill) {
            const float mRad = Leopard() ? 5.f : hDip / 2.f;
            if (selectB < 0.99f)
                DrawChip(rt, br, full, mRad, hoverB, pressB, 0.f);
            if (selectB > 0.01f) {
                const float muteAlpha = (0.20f + 0.06f * hoverB + 0.08f * pressB * (1.f - hoverB)) * selectB;
                br->SetColor(D2D1::ColorF(1.f, 0.27f, 0.23f, muteAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(full, mRad, mRad), br);
                br->SetColor(D2D1::ColorF(1.f, 0.42f, 0.38f, 0.55f * selectB));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(0.5f, 0.5f, wDip - 0.5f, hDip - 0.5f), mRad - 0.5f, mRad - 0.5f), br, 1.f);
            }
            const auto offInk = D2D1::ColorF(1, 1, 1, disabled ? 0.42f : 0.92f);
            const auto onInk = D2D1::ColorF(1.f, 0.68f, 0.65f, 1.f);
            const D2D1_COLOR_F ink = LerpColor(offInk, onInk, selectB);
            br->SetColor(ink);
            if (panel.canvas.tfBadge) {
                constexpr float IconBox = 16.f, Gap = 3.f, Pad = 5.f;
                auto* fmt = panel.canvas.tfBadge.get();
                const float avail = std::max(0.f, wDip - IconBox - Gap - 2 * Pad);
                const float labelW = std::min(avail, ui::TextWidth(fmt, caption) + 1.f);
                const float left = (wDip - IconBox - Gap - labelW) / 2.f;
                DrawSvgIcon(rt, br, path, D2D1::RectF(left, 0, left + IconBox, hDip),
                            panel.canvas.factory.get(), panel.canvas.icons, 13.f, 2.f);
                fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, fmt, caption, D2D1::RectF(left + IconBox + Gap, 0, wDip - Pad, hDip), ink);
            }
        } else if (role == ButtonRole::PrimaryCta) {
            const bool statusDone = caption == L"Connected" || caption == L"Paired";
            D2D1_COLOR_F ink = D2D1::ColorF(0.06f, 0.06f, 0.08f, 1.f);
            if (statusDone) {
                const auto green = AccentGreen();
                br->SetColor(D2D1::ColorF(green.r, green.g, green.b, 0.16f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(full, rad, rad), br);
                br->SetColor(D2D1::ColorF(green.r, green.g, green.b, 0.45f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(0.5f, 0.5f, wDip - 0.5f, hDip - 0.5f), std::max(0.f, rad - 0.5f), std::max(0.f, rad - 0.5f)), br, 1.f);
                ink = green;
            } else if (disabled) {
                DrawChip(rt, br, full, rad, 0.f, 0.f, 0.f);
                ink = D2D1::ColorF(1, 1, 1, 0.40f);
            } else if (Leopard()) {
                DrawChip(rt, br, full, rad, hoverB, pressB, 1.f);
                ink = D2D1::ColorF(1, 1, 1, 0.98f);
            } else {
                const float ctaAlpha = 0.95f - 0.05f * hoverB * (1.f - pressB) - 0.15f * pressB;
                br->SetColor(D2D1::ColorF(1, 1, 1, ctaAlpha));
                rt->FillRoundedRectangle(D2D1::RoundedRect(full, rad, rad), br);
            }
            br->SetColor(ink);
            if (panel.canvas.tfChip && !caption.empty()) {
                constexpr std::string_view copyPath =
                    "M 8 8 L 21 8 L 21 21 L 8 21 Z M 4 16 L 3 16 L 3 3 L 16 3 L 16 4";
                const auto ctaPath = statusDone ? std::string_view(ButtonPath(Submit))
                    : id == Primary && panel.page == Page::Search && caption == L"Copy" ? copyPath : path;
                constexpr float IconBox = 18.f, Gap = 4.f, Pad = 8.f;
                auto* fmt = panel.canvas.tfChip.get();
                const float avail = std::max(0.f, wDip - IconBox - Gap - 2 * Pad);
                const float labelW = std::min(avail, ui::TextWidth(fmt, caption) + 1.f);
                const float left = (wDip - IconBox - Gap - labelW) / 2.f;
                if (!ctaPath.empty()) {
                    DrawSvgIcon(rt, br, ctaPath, D2D1::RectF(left, 0, left + IconBox, hDip),
                                panel.canvas.factory.get(), panel.canvas.icons, 15.f, 2.1f);
                    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    DrawD2DText(rt, br, fmt, caption, D2D1::RectF(left + IconBox + Gap, 0, wDip - Pad, hDip), ink);
                } else {
                    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    DrawD2DText(rt, br, fmt, caption, D2D1::RectF(Pad, 0, wDip - Pad, hDip), ink);
                }
            }
        } else if (role == ButtonRole::EditorTile) {
            const bool dragging = panel.drag && panel.drag->moving && panel.drag->action == editorAction;
            DrawCard(rt, br, full, rad, dragging ? 8 : 11 + static_cast<int>(hoverB * 5.f),
                     dragging ? 0.20f : 0.13f + hoverB * 0.09f, false);
            const auto iconInk = D2D1::ColorF(1, 1, 1, dragging ? 0.48f : 0.96f);
            br->SetColor(iconInk);
            DrawSvgIcon(rt, br, path, D2D1::RectF(0, 2, wDip, 25), panel.canvas.factory.get(), panel.canvas.icons, 16.f, 1.9f);
            DrawD2DText(rt, br, panel.canvas.tfTile.get(), caption, D2D1::RectF(1, 25, wDip - 1, hDip - 3), iconInk);
        } else {
            DrawChip(rt, br, full, rad, hoverB, pressB, selectB);
            const auto ink = D2D1::ColorF(1, 1, 1, disabled ? 0.42f : 0.95f);
            br->SetColor(ink);
            if (panel.canvas.tfChip && !caption.empty()) {
                constexpr float IconBox = 18.f, Gap = 4.f, Pad = 6.f;
                auto* fmt = panel.canvas.tfChip.get();
                const float avail = std::max(0.f, wDip - IconBox - Gap - 2 * Pad);
                const float labelWidth = std::min(avail, ui::TextWidth(fmt, caption) + 1.f);
                const float left = (wDip - IconBox - Gap - labelWidth) / 2.f;
                if (!path.empty()) {
                    DrawSvgIcon(rt, br, path, D2D1::RectF(left, 0, left + IconBox, hDip),
                                panel.canvas.factory.get(), panel.canvas.icons, 14.5f, 1.95f);
                    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                    DrawD2DText(rt, br, fmt, caption,
                                D2D1::RectF(left + IconBox + Gap, 0, wDip - Pad, hDip), ink);
                } else {
                    fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    DrawD2DText(rt, br, fmt, caption, D2D1::RectF(Pad, 0, wDip - Pad, hDip), ink);
                }
            } else {
                DrawSvgIcon(rt, br, path, wDip, hDip);
            }
        }

        if (item.itemState & ODS_FOCUS) {
            br->SetColor(contrast ? D2DColor(GetSysColor(COLOR_BTNTEXT)) : editorButton ? AccentBlue()
                : (role == ButtonRole::PrimaryCta && !disabled && !Leopard())
                ? D2D1::ColorF(0.04f, 0.52f, 1.f, 0.85f) : D2D1::ColorF(1, 1, 1, 0.55f));
            const float focusRad = std::max(0.f, rad - 2.f);
            rt->DrawRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(2.f, 2.f, wDip - 2.f, hDip - 2.f), focusRad, focusRad), br, 1.f);
        }
        EndCanvas(item.hDC, rect.left, rect.top, widthPx, heightPx);
        return TRUE;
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
    auto oldFont = SelectObject(item.hDC, labeled ? (editorButton ? panel.support : panel.font) : panel.icons);
    if (labeled) {
        DrawTextW(item.hDC, caption.c_str(), -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    } else {
        wchar_t glyph = ButtonGlyph(item.CtlID);
        if (!glyph) glyph = 0xE946;
        DrawTextW(item.hDC, &glyph, 1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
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

    if (auto* rt = BeginCanvas(widthPx, heightPx, ChipFill(CardFillPct))) {
        auto* br = panel.canvas.brush.get();
        const float wDip = Dip(widthPx), hDip = Dip(heightPx);
        const float trackLeft = Dip(track.left), trackRight = Dip(track.right);
        const float centerY = Dip((thumb.top + thumb.bottom) / 2);
        const float center = trackLeft + (trackRight - trackLeft) * level / 100.f;
        const float halfTrack = 3.5f, knob = 7.f;
        const D2D1_RECT_F rail{ trackLeft, centerY - halfTrack, trackRight, centerY + halfTrack };
        if (Leopard()) {
            br->SetColor(D2D1::ColorF(0, 0, 0, 0.55f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(rail, halfTrack, halfTrack), br);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.22f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(rail, halfTrack, halfTrack), br, 0.75f);
        } else {
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.16f));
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
                const bool dimmedTrack = (panel.page == Page::Sound && panel.audio.muted) ||
                    (panel.page == Page::Notch && !TransparencyMode());
                br->SetColor(dimmedTrack ? D2D1::ColorF(1, 1, 1, 0.28f) : D2D1::ColorF(1, 1, 1, 0.94f));
                rt->FillRoundedRectangle(D2D1::RoundedRect(fillRect, halfTrack, halfTrack), br);
                br->SetColor(D2D1::ColorF(0, 0, 0, 0.35f));
                rt->FillEllipse(D2D1::Ellipse({ center, centerY + 0.5f }, knob + 0.8f, knob + 0.8f), br);
                br->SetColor(dimmedTrack ? D2D1::ColorF(0.72f, 0.75f, 0.80f, 1.f) : D2D1::ColorF(1, 1, 1, 1));
                rt->FillEllipse(D2D1::Ellipse({ center, centerY }, knob, knob), br);
            }
        }
        if (GetFocus() == slider) {
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.45f));
            rt->DrawRoundedRectangle(D2D1::RoundedRect(
                D2D1::RectF(1.f, 1.f, wDip - 1.f, hDip - 1.f), 6.f, 6.f), br, 1.f);
        }
        EndCanvas(draw.hdc, 0, 0, widthPx, heightPx);
        return CDRF_SKIPDEFAULT;
    }

    FillRect(draw.hdc, &bounds, panel.listBrush ? panel.listBrush : panel.background);
    return CDRF_SKIPDEFAULT;
}

D2D1_RECT_F ListFrameRect() {
    const float right = static_cast<float>(RightEdge);
    if (panel.page == Page::Sound) return D2D1::RectF(16.f, 169.f, right, 285.f);
    if (panel.page == Page::Search) {
        const int rows = std::clamp(static_cast<int>(panel.searchItems.size()), 1, SearchMaxRows);
        return D2D1::RectF(16.f, static_cast<float>(SearchListTop),
                           static_cast<float>(SearchWidth - 16),
                           static_cast<float>(SearchListTop + rows * SearchRowHeight + 10));
    }
    if (panel.page == Page::SearchSettings) return D2D1::RectF(16.f, 143.f, right, 249.f);
    return D2D1::RectF(16.f, 139.f, right, 255.f);
}

void PaintContainers(HDC target) {
    RECT client{};
    GetClientRect(panel.window, &client);
    const int widthPx = client.right - client.left;
    const int heightPx = client.bottom - client.top;
    const bool contrast = HighContrast();

    if (panel.page == Page::Overview) {
        if (!contrast) {
            if (auto* rt = BeginCanvas(widthPx, heightPx, panel.surface)) {
                for (const auto& group : panel.overviewGroups)
                    DrawOverviewGroup(rt, panel.canvas.brush.get(), group);
                EndCanvas(target, 0, 0, widthPx, heightPx);
            }
        }
        return;
    }

    if (contrast && panel.page != Page::Layout) {
        HWND list = Item(Devices);
        if (list && IsWindowVisible(list)) {
            const auto r = ListFrameRect();
            RECT box{ Px(static_cast<int>(r.left)), Px(static_cast<int>(r.top)),
                      Px(static_cast<int>(r.right)), Px(static_cast<int>(r.bottom)) };
            FrameRect(target, &box, GetSysColorBrush(COLOR_WINDOWFRAME));
        }
        HWND field = panel.promptVisible ? Item(Password) : (panel.page == Page::Search ? Item(SearchBox) : nullptr);
        if (field && IsWindowVisible(field)) {
            const bool focused = GetFocus() == field;
            RECT box = panel.page == Page::Search
                ? RECT{ Px(16), Px(SearchFieldTop), Px(SearchWidth - 16), Px(SearchFieldTop + SearchFieldHeight) }
                : RECT{ Px(28), Px(96), Px(RightEdge - 12), Px(130) };
            FrameRect(target, &box, GetSysColorBrush(focused ? COLOR_HIGHLIGHT : COLOR_WINDOWFRAME));
        }
        return;
    }

    if (auto* rt = BeginCanvas(widthPx, heightPx, contrast ? GetSysColor(COLOR_WINDOW) : panel.surface)) {
        auto* br = panel.canvas.brush.get();
        const float cardRad = CardRadius();
        const float right = static_cast<float>(RightEdge);

        if (panel.page == Page::Layout) {
            auto zone = [&](bool header, int top, int rows) {
                const auto rect = D2D1::RectF(PageGutter, top - 5.f, PanelWidth - PageGutter, top + rows * LayoutRow + 1.f);
                const auto* drop = panel.drag && panel.drag->drop && panel.drag->drop->header == header
                    ? &*panel.drag->drop : nullptr;
                const auto marker = contrast ? D2DColor(GetSysColor(drop && drop->allowed ? COLOR_HIGHLIGHT : COLOR_WINDOWTEXT))
                    : drop && !drop->allowed ? AccentRed() : AccentBlue();
                if (!contrast) DrawCard(rt, br, rect, cardRad, CardFillPct, 0.13f, false);
                if (drop || contrast) {
                    br->SetColor(drop ? marker : D2DColor(GetSysColor(COLOR_WINDOWFRAME)));
                    rt->DrawRoundedRectangle(D2D1::RoundedRect(rect, cardRad, cardRad), br, drop ? 1.5f : 1.f);
                }
                if (header) {
                    const float slotRad = Leopard() ? 5.f : 9.f;
                    const auto slotInk = contrast ? D2DColor(GetSysColor(COLOR_GRAYTEXT)) : D2D1::ColorF(1, 1, 1, 0.16f);
                    br->SetColor(slotInk);
                    for (std::size_t slot = Layout().header.size(); slot < ButtonLayout::MaxHeader; ++slot) {
                        const float sx = static_cast<float>(LayoutX + slot * LayoutColumn);
                        const float sy = static_cast<float>(top);
                        rt->DrawRoundedRectangle(D2D1::RoundedRect(
                            D2D1::RectF(sx + 0.5f, sy + 0.5f, sx + LayoutColumn - 4.5f, sy + LayoutRow - 4.5f),
                            slotRad, slotRad), br, 1.f);
                        const float cx = sx + (LayoutColumn - 4.f) / 2.f;
                        const float cy = sy + (LayoutRow - 4.f) / 2.f;
                        rt->DrawLine({cx - 4.f, cy}, {cx + 4.f, cy}, br, 1.f);
                        rt->DrawLine({cx, cy - 4.f}, {cx, cy + 4.f}, br, 1.f);
                    }
                }
                if (!drop || !drop->allowed) return;
                const auto col = drop->index - drop->row * GridColumns;
                const float x = LayoutX + col * LayoutColumn - 2.f;
                const float y = top + drop->row * LayoutRow;
                br->SetColor(marker);
                rt->DrawLine({x, y + 5.f}, {x, y + LayoutRow - 9.f}, br, 2.f);
                rt->FillEllipse(D2D1::Ellipse({x, y + 5.f}, 2.f, 2.f), br);
                rt->FillEllipse(D2D1::Ellipse({x, y + LayoutRow - 9.f}, 2.f, 2.f), br);
            };
            zone(true, HeaderY, 1);
            zone(false, ControlsY, LayoutControlRows());
            EndCanvas(target, 0, 0, widthPx, heightPx);
            return;
        }

        if (panel.promptVisible) {
            const float promptBottom = panel.promptHasInput ? 228.f : 154.f;
            DrawCard(rt, br, D2D1::RectF(16.f, 62.f, right, promptBottom), cardRad, CardFillPct, 0.15f, false);
            DrawIconBadge(rt, br, D2D1::RectF(28.f, 70.f, 48.f, 90.f),
                          D2D1::ColorF(AccentBlue().r, AccentBlue().g, AccentBlue().b, 0.22f),
                          panel.promptHasInput ? LockIconPath : ButtonPath(BluetoothTab), 0,
                          AccentBlue(), 6.f);
            if (panel.canvas.tfRowTitle) {
                panel.canvas.tfRowTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, panel.canvas.tfRowTitle.get(),
                            panel.promptHasInput ? L"Security verification" : L"Device confirmation",
                            D2D1::RectF(56.f, 70.f, right - 16.f, 90.f), D2DColor(Foreground));
            }
            if (panel.promptHasInput) {
                HWND field = Item(Password);
                const bool focused = field && GetFocus() == field;
                const D2D1_RECT_F fieldRect = D2D1::RectF(28.f, 96.f, right - 12.f, 130.f);
                const float fRad = Leopard() ? 5.f : 9.f;
                br->SetColor(D2DColor(ChipFill(8)));
                rt->FillRoundedRectangle(D2D1::RoundedRect(fieldRect, fRad, fRad), br);
                br->SetColor(focused ? (Leopard() ? AccentBlue() : D2D1::ColorF(1, 1, 1, 0.85f))
                                     : D2D1::ColorF(1, 1, 1, 0.20f));
                rt->DrawRoundedRectangle(D2D1::RoundedRect(
                    D2D1::RectF(fieldRect.left + 0.5f, fieldRect.top + 0.5f, fieldRect.right - 0.5f, fieldRect.bottom - 0.5f),
                    fRad, fRad), br, focused ? 1.5f : 1.f);
            }
            EndCanvas(target, 0, 0, widthPx, heightPx);
            return;
        }

        if (panel.page == Page::Sound) {
            DrawCard(rt, br, D2D1::RectF(16.f, 62.f, right, 144.f), cardRad, CardFillPct, 0.15f, false);
            if (panel.canvas.tfRowTitle) {
                panel.canvas.tfRowTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, panel.canvas.tfRowTitle.get(), L"Output volume",
                            D2D1::RectF(28.f, 70.f, 180.f, 90.f), D2DColor(Foreground));
            }
            br->SetColor(panel.audio.muted ? D2D1::ColorF(1, 1, 1, 0.45f) : D2D1::ColorF(1, 1, 1, 0.82f));
            DrawSvgIcon(rt, br, ButtonPath(SoundTab), D2D1::RectF(28.f, 107.f, 48.f, 127.f),
                        panel.canvas.factory.get(), panel.canvas.icons, 16.f, 1.9f);
        } else if (panel.page == Page::Display) {
            DrawCard(rt, br, D2D1::RectF(16.f, 62.f, right, 150.f), cardRad, CardFillPct, 0.15f, false);
            if (panel.canvas.tfRowTitle) {
                panel.canvas.tfRowTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                DrawD2DText(rt, br, panel.canvas.tfRowTitle.get(), L"Display brightness",
                            D2D1::RectF(28.f, 72.f, 250.f, 92.f), D2DColor(Foreground));
            }
            br->SetColor(panel.brightness ? D2D1::ColorF(1, 1, 1, 0.85f) : D2D1::ColorF(1, 1, 1, 0.35f));
            DrawSvgIcon(rt, br, SunIconPath, D2D1::RectF(28.f, 108.f, 48.f, 128.f),
                        panel.canvas.factory.get(), panel.canvas.icons, 17.f, 1.9f);
        } else if (panel.page == Page::Notch) {
            DrawCard(rt, br, D2D1::RectF(16.f, 74.f, right, 114.f), cardRad, CardFillPct, 0.15f, false);
            DrawCard(rt, br, D2D1::RectF(16.f, 140.f, right, 302.f), cardRad, CardFillPct, 0.15f, false);
            br->SetColor(D2D1::ColorF(1, 1, 1, 0.09f));
            rt->DrawLine(D2D1::Point2F(56.f, 181.5f), D2D1::Point2F(right - 12.f, 181.5f), br, 1.f);
            rt->DrawLine(D2D1::Point2F(56.f, 220.5f), D2D1::Point2F(right - 12.f, 220.5f), br, 1.f);
            rt->DrawLine(D2D1::Point2F(56.f, 259.5f), D2D1::Point2F(right - 12.f, 259.5f), br, 1.f);
            DrawCard(rt, br, D2D1::RectF(16.f, 328.f, right, 412.f), cardRad, CardFillPct, 0.15f, false);
            br->SetColor(TransparencyMode() ? D2D1::ColorF(0.45f, 0.88f, 0.98f, 0.92f) : D2D1::ColorF(1, 1, 1, 0.40f));
            DrawSvgIcon(rt, br, ButtonPath(TransparencyToggle), D2D1::RectF(28.f, 376.f, 48.f, 396.f),
                        panel.canvas.factory.get(), panel.canvas.icons, 16.f, 1.9f);
        } else if (panel.page == Page::SearchSettings) {
            DrawCard(rt, br, D2D1::RectF(16.f, 78.f, right, 118.f), cardRad, CardFillPct, 0.15f, false);
        } else if (panel.page == Page::Search) {
            HWND field = Item(SearchBox);
            const bool focused = field && GetFocus() == field;
            const D2D1_RECT_F fieldRect = D2D1::RectF(16.f, static_cast<float>(SearchFieldTop),
                                                      static_cast<float>(SearchWidth - 16),
                                                      static_cast<float>(SearchFieldTop + SearchFieldHeight));
            const float fRad = ChipRadius(SearchFieldHeight);
            DrawCard(rt, br, fieldRect, fRad, 8, focused ? 0.30f : 0.18f, false);
            br->SetColor(focused ? D2D1::ColorF(1, 1, 1, 0.90f) : D2DColor(Secondary));
            DrawSvgIcon(rt, br, ButtonPath(SearchTab), D2D1::RectF(26.f, SearchFieldTop + 9.f, 46.f, SearchFieldTop + 29.f),
                        panel.canvas.factory.get(), panel.canvas.icons, 15.f, 2.f);
        }

        HWND list = Item(Devices);
        if (list && IsWindowVisible(list)) {
            DrawCard(rt, br, ListFrameRect(), cardRad, CardFillPct, 0.15f, false);
        }

        EndCanvas(target, 0, 0, widthPx, heightPx);
    }
}

LRESULT CALLBACK Proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_TIMER: if (panel.active && (w == UpdateTimer || w == SearchTimer)) Tick(); return 0;
    case TaskDoneMsg: if (panel.active) Tick(); return 0;
    case AnimFrameMsg: ui::FrameAck(window, AnimFrameMsg); StepAnimations(); return 0;
    case WM_COMMAND: Command(LOWORD(w), HIWORD(w)); return 0;
    case WM_HSCROLL: ChangeLevel(w, reinterpret_cast<HWND>(l)); return 0;
    case WM_MEASUREITEM: {
        auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(l);
        if (measure->CtlID == Devices) {
            const int h = panel.page == Page::Search ? SearchRowHeight
                : panel.page == Page::SearchSettings ? 32 : 35;
            measure->itemHeight = Px(h);
            return TRUE;
        }
        break;
    }
    case WM_DRAWITEM: return DrawButton(*reinterpret_cast<DRAWITEMSTRUCT*>(l));
    case WM_NOTIFY: {
        const auto& notify = *reinterpret_cast<const NMHDR*>(l);
        if (notify.hwndFrom == panel.tooltip && notify.code == TTN_GETDISPINFOW) {
            auto& tip = *reinterpret_cast<NMTTDISPINFOW*>(l);
            GetWindowTextW(reinterpret_cast<HWND>(notify.idFrom), tip.szText, static_cast<int>(std::size(tip.szText)));
            return 0;
        }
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
            SetBkColor(dc, ChipFill(CardFillPct));
            return reinterpret_cast<LRESULT>(panel.listBrush ? panel.listBrush : panel.background);
        }
        if (item == panel.percent) {
            SetTextColor(dc, Foreground);
            SetBkColor(dc, ChipFill(CardFillPct));
            return reinterpret_cast<LRESULT>(panel.listBrush ? panel.listBrush : panel.background);
        }
        const bool isSection = std::find(panel.sectionLabels.begin(), panel.sectionLabels.end(), item) != panel.sectionLabels.end();
        SetTextColor(dc, (item == panel.status || item == panel.summary || isSection) ? Secondary : Foreground);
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
        StopAnimClock();
        ReleaseCanvas();
        if (panel.background) { DeleteObject(panel.background); panel.background = nullptr; }
        if (panel.fieldBrush) { DeleteObject(panel.fieldBrush); panel.fieldBrush = nullptr; }
        if (panel.listBrush) { DeleteObject(panel.listBrush); panel.listBrush = nullptr; }
        if (panel.font) { DeleteObject(panel.font); panel.font = nullptr; }
        if (panel.heading) { DeleteObject(panel.heading); panel.heading = nullptr; }
        if (panel.support) { DeleteObject(panel.support); panel.support = nullptr; }
        if (panel.icons) { DeleteObject(panel.icons); panel.icons = nullptr; }
        if (panel.sectionFont) { DeleteObject(panel.sectionFont); panel.sectionFont = nullptr; }
        if (panel.percentFont) { DeleteObject(panel.percentFont); panel.percentFont = nullptr; }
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
    if (panel.sectionFont) DeleteObject(panel.sectionFont);
    if (panel.percentFont) DeleteObject(panel.percentFont);
    panel.dpi = dpi;
    panel.theme = theme;
    const bool leopard = theme == Theme::Leopard;
    const auto family = leopard ? L"Lucida Sans Unicode" : ui::family.c_str();
    panel.font = CreateFontW(-Px(12), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, family);
    panel.heading = CreateFontW(-Px(15), 0, 0, 0, leopard ? FW_BOLD : FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, family);
    panel.support = CreateFontW(-Px(11), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, family);
    panel.icons = CreateFontW(-Px(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, ui::iconFamily.c_str());
    panel.sectionFont = CreateFontW(-Px(11), 0, 0, 0, leopard ? FW_BOLD : FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, family);
    panel.percentFont = CreateFontW(-Px(13), 0, 0, 0, leopard ? FW_BOLD : FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, 0, 0, family);

    panel.canvas.tfBody = CreateFormat(12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    panel.canvas.tfChip = CreateFormat(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    panel.canvas.tfSupport = CreateFormat(11.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    panel.canvas.tfIcon = CreateFormat(13.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, true);
    panel.canvas.tfTile = CreateFormat(10.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER);
    panel.canvas.tfRowTitle = CreateFormat(12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
    panel.canvas.tfRowSub = CreateFormat(10.5f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_LEADING);
    panel.canvas.tfBadge = CreateFormat(10.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_CENTER);
    panel.canvas.tfSection = CreateFormat(11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING);
}

void RebuildBrushes(COLORREF surface) {
    if (panel.background) DeleteObject(panel.background);
    if (panel.fieldBrush) DeleteObject(panel.fieldBrush);
    if (panel.listBrush) DeleteObject(panel.listBrush);
    panel.surface = surface;
    panel.background = CreateSolidBrush(surface);
    panel.fieldBrush = CreateSolidBrush(ChipFill(8));
    panel.listBrush = CreateSolidBrush(ChipFill(CardFillPct));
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
    if (panel.window) {
        SetLayeredWindowAttributes(panel.window, 0, 255, LWA_ALPHA);
        panel.tooltip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, nullptr,
            WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            panel.window, nullptr, instance, nullptr);
        if (panel.tooltip) SendMessageW(panel.tooltip, TTM_SETDELAYTIME, TTDT_INITIAL, 350);
    }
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
    if (!panel.active && panel.requestedPage)
        return PageDimensions(*panel.requestedPage);
    return { panel.panelW, panel.panelH };
}

const std::vector<Action>& HeaderActions() { return Layout().header; }

void DrawHeaderIcon(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, Action action, D2D1_RECT_F box,
                    bool lyricsEnabled) {
    static winrt::com_ptr<ID2D1Factory> factory;
    static IconCache cache;
    winrt::com_ptr<ID2D1Factory> current;
    target->GetFactory(current.put());
    if (current.get() != factory.get()) {
        cache = {};
        factory = std::move(current);
    }
    box.top -= 2;
    box.bottom += 2;
    DrawSvgIcon(target, brush, ButtonPath(Info(action).id, lyricsEnabled), box, factory.get(), cache);
}

bool ActionAvailable(Action action) {
    return (action != Action::Previous && action != Action::Play && action != Action::Next) || ilha::MediaAvailable();
}

static void OpenPage(Page page) {
    if (!panel.active) panel.requestedPage = page;
    ilha::OpenQuickControls();
    if (panel.active && panel.page != page) SetupPage(page);
}

void CustomizeButtons() { OpenPage(Page::Layout); }

void InvokeHeaderAction(Action action) {
    using A = Action;
    switch (action) {
    case A::Home: ilha::OpenQuickHome(); break;
    case A::Timer: ilha::OpenQuickTimer(); break;
    case A::Clipboard: ilha::OpenQuickClipboard(); break;
    case A::Shelf: ilha::OpenQuickShelf(); break;
    case A::System: ilha::OpenQuickSystem(); break;
    case A::Wifi: OpenPage(Page::Wifi); break;
    case A::Bluetooth: OpenPage(Page::Bluetooth); break;
    case A::Hotspot:
        OpenPage(Page::Overview);
        panel.toggleHotspotPending = true;
        break;
    case A::Sound: OpenPage(Page::Sound); break;
    case A::Display: OpenPage(Page::Display); break;
    case A::Search: ilha::OpenQuickSearch(); break;
    case A::Notch: OpenPage(Page::Notch); break;
    case A::Previous: ilha::QuickPlayback(3); break;
    case A::Play: ilha::QuickPlayback(1); break;
    case A::Next: ilha::QuickPlayback(2); break;
    case A::Lyrics: ToggleLyrics(); break;
    default: break;
    }
}

void OpenSearch(HWND owner) {
    if (!EnsureWindow(owner)) return;
    panel.focusSearchPending = true;
    panel.searchDirectMode = true;
    if (!panel.active) {
        panel.requestedPage = Page::Search;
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
        const Page restore = panel.requestedPage.value_or(panel.active ? panel.page : Page::Overview);
        panel.requestedPage.reset();
        if (!panel.font || dpi != panel.dpi || leopardChanged) RebuildFonts(dpi, theme);
        else panel.theme = theme;
        const bool firstOpen = !panel.active;
        panel.active = true;
        panel.suppressPageFade = firstOpen;
        SetupPage(restore);
        panel.suppressPageFade = false;
        SetTimer(panel.window, UpdateTimer, 100, nullptr);
        Tick();
    } else if (themeChanged || surfaceChanged) {
        panel.theme = theme;
        UpdateNotchHeader();
        RedrawWindow(panel.window, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN);
    }

    panel.outerOpacity = opacity;
    SyncAlpha();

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
        const RECT nextRect{ left, -Px(24), right + 1, bottom + 1 };
        if (!panel.clipped || !EqualRect(&panel.clipRgnRect, &nextRect) || panel.clipRgnArc != arc) {
            HRGN prevRgn = CreateRectRgn(0, 0, 0, 0);
            const int hasPrev = prevRgn ? GetWindowRgn(panel.window, prevRgn) : ERROR;
            panel.clipRgnRect = nextRect;
            panel.clipRgnArc = arc;
            SetWindowRgn(panel.window, CreateRoundRectRgn(nextRect.left, nextRect.top, nextRect.right, nextRect.bottom, arc, arc), FALSE);
            panel.clipped = true;
            if (prevRgn) {
                if (hasPrev != ERROR) {
                    if (HRGN dirty = CreateRoundRectRgn(nextRect.left, nextRect.top, nextRect.right, nextRect.bottom, arc, arc)) {
                        if (CombineRgn(dirty, dirty, prevRgn, RGN_DIFF) != NULLREGION)
                            RedrawWindow(panel.window, nullptr, dirty, RDW_INVALIDATE | RDW_ALLCHILDREN);
                        DeleteObject(dirty);
                    }
                }
                DeleteObject(prevRgn);
            }
        }
    } else if (panel.clipped) {
        HRGN prevRgn = CreateRectRgn(0, 0, 0, 0);
        const int hasPrev = prevRgn ? GetWindowRgn(panel.window, prevRgn) : ERROR;
        SetWindowRgn(panel.window, nullptr, FALSE);
        panel.clipped = false;
        panel.clipRgnRect = {};
        panel.clipRgnArc = -1;
        if (prevRgn) {
            RECT client{};
            GetClientRect(panel.window, &client);
            if (HRGN dirty = CreateRectRgnIndirect(&client)) {
                if (hasPrev == ERROR || CombineRgn(dirty, dirty, prevRgn, RGN_DIFF) != NULLREGION)
                    RedrawWindow(panel.window, nullptr, dirty, RDW_INVALIDATE | RDW_ALLCHILDREN);
                DeleteObject(dirty);
            }
            DeleteObject(prevRgn);
        }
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
    StopAnimClock();
    if (panel.tooltip) SendMessageW(panel.tooltip, TTM_POP, 0, 0);
    if (panel.active && panel.window && IsWindowVisible(panel.window))
        ShowWindow(panel.window, SW_HIDE);
}

void Hide() {
    if (!panel.active) return;
    StopAnimClock();
    panel.active = false;
    panel.suppressPageFade = true;
    panel.pageFadeStart = 0;
    panel.outerOpacity = 1.f;
    panel.pageAlphaFactor = 1.f;
    panel.controlAnims.clear();
    panel.rowAnims.clear();
    panel.clipRgnRect = {};
    panel.clipRgnArc = -1;
    panel.panelW = OverviewWidth;
    panel.panelH = OverviewHeight;
    panel.requestedPage.reset();
    panel.toggleHotspotPending = false;
    FinishLayoutDrag();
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
    panel.promptHasInput = false;
    if (panel.clipped) {
        SetWindowRgn(panel.window, nullptr, FALSE);
        panel.clipped = false;
    }
    if (panel.tooltip) SendMessageW(panel.tooltip, TTM_POP, 0, 0);
    ShowWindow(panel.window, SW_HIDE);
    KillTimer(panel.window, UpdateTimer);
    KillTimer(panel.window, SearchTimer);
    panel.wifi.rows.clear(); panel.wifi.rows.shrink_to_fit();
    panel.bluetooth.clear(); panel.bluetooth.shrink_to_fit();
    panel.outputs.clear(); panel.outputs.shrink_to_fit();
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
    if (Busy() || panel.promptVisible || panel.modalOpen || panel.page == Page::Layout) return true;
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
    if (panel.page == Page::Layout && message.message == WM_KEYDOWN) {
        if (message.wParam == VK_ESCAPE && panel.drag) {
            FinishLayoutDrag();
            return true;
        }
        const int id = GetDlgCtrlID(GetFocus()) - LayoutFirst;
        if (id >= 0 && static_cast<std::size_t>(id) < Actions.size() && GetKeyState(VK_CONTROL) < 0 &&
            (message.wParam == VK_LEFT || message.wParam == VK_RIGHT || message.wParam == VK_UP || message.wParam == VK_DOWN)) {
            const auto action = static_cast<Action>(id);
            const auto& layout = Layout();
            auto inHeader = std::find(layout.header.begin(), layout.header.end(), action);
            const bool header = inHeader != layout.header.end();
            const auto& list = header ? layout.header : layout.controls;
            const auto index = static_cast<std::size_t>(std::find(list.begin(), list.end(), action) - list.begin());
            if (message.wParam == VK_UP && !header) {
                if (layout.header.size() < ButtonLayout::MaxHeader) MoveLayoutAction(action, true, layout.header.size());
                else StatusHold(L"The notch header is full. Move a button out first.");
            } else if (message.wParam == VK_DOWN && header) {
                MoveLayoutAction(action, false, layout.controls.size());
            } else if (message.wParam == VK_LEFT && index > 0) {
                MoveLayoutAction(action, header, index - 1);
            } else if (message.wParam == VK_RIGHT && index + 1 < list.size()) {
                MoveLayoutAction(action, header, index + 2);
            }
            return true;
        }
    }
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
