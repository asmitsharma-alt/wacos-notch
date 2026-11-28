#pragma once

#include <windows.h>
#include <d2d1.h>
#include <string>
#include <vector>
#include "quick_layout.h"

namespace quick {

inline constexpr int PanelWidth = 356;
inline constexpr int PanelHeight = 322;
inline constexpr int SearchWidth = 396;

struct PanelSize { int width = PanelWidth; int height = PanelHeight; };

struct Audio {
    std::wstring output;
    float volume = 0;
    bool muted = false;
    bool available = false;
};

struct AudioOutput {
    std::wstring id;
    std::wstring name;
    bool active = false;
};

Audio AudioState();
std::vector<AudioOutput> AudioOutputs();
bool SetAudioOutput(const std::wstring& id);
void SetVolume(float value);
void ToggleMute();
void SetNotchStyle(int style);
void ChooseTheme(HWND owner);
void OpenAutoHide(HWND owner);
void ToggleLyrics();
bool TransparencyMode();
void SetTransparencyMode(bool on);
int TransparencyDensity();
void SetTransparencyDensity(int density);
bool ClickThrough();
void SetClickThrough(bool on);
bool SaveButtonLayout(const std::wstring& value);
const std::vector<Action>& HeaderActions();
void DrawHeaderIcon(ID2D1RenderTarget* target, ID2D1SolidColorBrush* brush, Action action, D2D1_RECT_F box,
                    bool lyricsEnabled);
bool ActionAvailable(Action action);
void InvokeHeaderAction(Action action);
void CustomizeButtons();

enum class Theme { Sequoia, Tahoe, Golden, Leopard };

void Warm(HWND owner);
PanelSize DesiredSize();
void OpenSearch(HWND owner);
void Show(HWND owner, float offset, COLORREF surface, Theme theme,
          float clipWidth = -1.f, float clipHeight = -1.f, float cornerRadius = 0.f,
          float opacity = 1.f);
void Suspend();
void Hide();
bool InUse();
bool Focused();
bool Translate(MSG& message);

}
