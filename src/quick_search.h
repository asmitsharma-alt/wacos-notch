#pragma once

#include <windows.h>
#include <atomic>
#include <string>
#include <vector>

namespace quick {

enum class SearchKind { WebSearch, App, File, Folder, Action, Math, Url };

struct SearchItem {
    SearchKind kind = SearchKind::File;
    std::wstring title;
    std::wstring subtitle;
    std::wstring target;
    std::wstring args;
    wchar_t glyph = 0;
    int score = 0;
};

struct BrowserOption {
    std::wstring name;
    std::wstring path;
    bool selected = false;
};

struct HotkeyConfig {
    UINT modifiers = MOD_ALT;
    UINT vk = VK_SPACE;
};

void WarmSearchCache();
void RefreshLocalAppsCache();
std::vector<SearchItem> QueryInstant(const std::wstring& query, const std::wstring& fallbackBang = L"g",
                                     const std::wstring& browserLabel = L"Default");
std::vector<SearchItem> QueryFiles(const std::wstring& query, const std::atomic_bool& cancel);
std::wstring FolderForSearchItem(const SearchItem& item);
bool ResolveTerminalCommand(const std::wstring& folderPath, std::wstring& exeOut, std::wstring& argsOut);
bool OpenFolderInTerminal(const std::wstring& folderPath, std::wstring& errorOut);
bool ExecuteSearchItem(const SearchItem& item, const std::wstring& browserExe, std::wstring& errorOut);
std::vector<BrowserOption> InstalledBrowsers(const std::wstring& selectedExe, const std::wstring& selectedName = {});
std::wstring ResolveBrowserLabel(const std::wstring& exePath, const std::wstring& storedName = {});
std::wstring FormatHotkey(UINT modifiers, UINT vk);
std::wstring EncodeUrlComponent(const std::wstring& text);

// Implemented by the host (standalone.cpp) so Quick Controls can manage the global shortcut.
HotkeyConfig SearchHotkey();
bool SetSearchHotkey(UINT modifiers, UINT vk, std::wstring& status);
std::wstring SearchBrowser();
std::wstring SearchBrowserName();
void SetSearchBrowser(const std::wstring& exePath, const std::wstring& name);
std::wstring SearchFallback();
void SetSearchFallback(const std::wstring& key);
void OpenSearch(HWND owner);

}
