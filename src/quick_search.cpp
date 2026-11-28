#define NOMINMAX
#include "quick_search.h"
#include <oledb.h>
#include <oledberr.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <winhttp.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <malloc.h>
#include <mutex>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_set>

namespace quick {
namespace {

namespace fs = std::filesystem;

constexpr const wchar_t* kAppsPlaceholder = L"";
constexpr int kMaxInstantApps = 8;
constexpr int kMaxFileResults = 20;

std::wstring Lower(std::wstring text) {
    for (auto& ch : text) ch = static_cast<wchar_t>(std::towlower(ch));
    return text;
}

std::wstring Trim(std::wstring_view text) {
    while (!text.empty() && std::iswspace(text.front())) text.remove_prefix(1);
    while (!text.empty() && std::iswspace(text.back())) text.remove_suffix(1);
    return std::wstring(text);
}

std::wstring CollapseSpaces(std::wstring_view text) {
    std::wstring out;
    bool prevSpace = true;
    for (wchar_t ch : text) {
        if (std::iswspace(ch)) {
            if (!prevSpace) { out.push_back(L' '); prevSpace = true; }
        } else {
            out.push_back(ch);
            prevSpace = false;
        }
    }
    if (!out.empty() && out.back() == L' ') out.pop_back();
    return out;
}

bool ContainsCi(std::wstring_view hay, std::wstring_view needle) {
    return Lower(std::wstring(hay)).find(Lower(std::wstring(needle))) != std::wstring::npos;
}

std::string ToUtf8(std::wstring_view w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return {};
    std::string out(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring ToWide(std::string_view s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return {};
    std::wstring out(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

template<typename ViewT>
int ScoreTextMatchView(ViewT titleLower, ViewT queryLower) {
    using CharT = typename ViewT::value_type;
    if (queryLower.empty() || titleLower.empty()) return -1;
    if (titleLower == queryLower) return 1800;

    const auto pos = titleLower.find(queryLower);
    if (pos != ViewT::npos) {
        if (pos == 0) return 1450 - static_cast<int>(std::min<size_t>(titleLower.size(), 60));
        size_t cur = pos;
        while (cur != ViewT::npos) {
            if (titleLower[cur - 1] == CharT(' ')) return 1200 - static_cast<int>(cur - 1);
            cur = titleLower.find(queryLower, cur + 1);
        }
        return 950 - static_cast<int>(pos * 2);
    }

    // Filenames/titles never contain path separators, so skip acronym scan for path fragments.
    if (queryLower.size() > 8 || queryLower.find(CharT('\\')) != ViewT::npos ||
        queryLower.find(CharT('/')) != ViewT::npos) {
        return -1;
    }

    // Acronym / compact subsequence match (e.g. "tm" -> "Task Manager")
    size_t qi = 0;
    bool prevBoundary = true;
    int hitsOnBoundary = 0;
    for (size_t i = 0; i < titleLower.size() && qi < queryLower.size(); ++i) {
        const CharT ch = titleLower[i];
        const unsigned int uch = static_cast<unsigned char>(ch);
        const bool isAlnum = (ch >= CharT('a') && ch <= CharT('z')) ||
            (ch >= CharT('0') && ch <= CharT('9')) ||
            (sizeof(CharT) > 1 ? std::iswalnum(static_cast<wchar_t>(ch)) != 0 : uch >= 0x80);
        const bool isSep = !isAlnum;
        if (!isSep && ch == queryLower[qi]) {
            if (prevBoundary) ++hitsOnBoundary;
            ++qi;
        }
        prevBoundary = isSep;
    }
    if (qi == queryLower.size() && hitsOnBoundary >= std::min<size_t>(2, queryLower.size()))
        return 600 + hitsOnBoundary * 25 - static_cast<int>(std::min<size_t>(titleLower.size(), 50));
    return -1;
}

int ScoreTextMatch(std::wstring_view titleLower, std::wstring_view queryLower) {
    return ScoreTextMatchView(titleLower, queryLower);
}

int ScoreTextMatch(std::string_view titleLower, std::string_view queryLower) {
    return ScoreTextMatchView(titleLower, queryLower);
}

std::vector<std::wstring> SplitWordsLower(const std::wstring& lowerQuery) {
    std::vector<std::wstring> words;
    std::wstring cur;
    for (wchar_t ch : lowerQuery) {
        if (std::iswspace(ch)) {
            if (!cur.empty()) { words.push_back(std::move(cur)); cur.clear(); }
        } else {
            cur.push_back(ch);
        }
    }
    if (!cur.empty()) words.push_back(std::move(cur));
    return words;
}

template<typename ViewT>
size_t FileStemLength(ViewT nameLower) {
    using CharT = typename ViewT::value_type;
    const auto dot = nameLower.rfind(CharT('.'));
    if (dot != ViewT::npos && dot > 0) return dot;
    return nameLower.size();
}

bool IsNoisySystemOrBuildPath(const std::wstring& pathLower) {
    static constexpr const wchar_t* kNoise[] = {
        L"\\appdata\\local\\temp\\",
        L"\\appdata\\local\\packages\\",
        L"\\appdata\\local\\cache",
        L"\\appdata\\local\\microsoft\\",
        L"\\appdata\\local\\google\\",
        L"\\appdata\\local\\bravesoftware\\",
        L"\\appdata\\locallow\\",
        L"\\windows\\winsxs\\",
        L"\\windows\\servicing\\",
        L"\\windows\\installer\\",
        L"\\programdata\\microsoft\\",
        L"\\$recycle.bin\\",
        L"\\system volume information\\",
        L"\\node_modules\\",
        L"\\.git\\",
        L"\\.gradle\\",
        L"\\__pycache__\\",
    };
    for (const auto* pat : kNoise)
        if (pathLower.find(pat) != std::wstring::npos) return true;
    return false;
}

bool ShouldSkipDirectoryName(const std::wstring& lowerName) {
    if (lowerName.empty()) return true;
    if (lowerName.front() == L'.' && lowerName != L".github") return true;
    static constexpr const wchar_t* kSkipDirs[] = {
        L"node_modules", L"appdata", L"$recycle.bin", L"system volume information",
        L"windows", L"programdata", L"recovery", L"__pycache__", L"venv",
        L"cmakefiles", L"x64", L"obj", L"ipch", L"winsxs",
    };
    if (lowerName.ends_with(L".dir")) return true;
    for (const auto* s : kSkipDirs)
        if (lowerName == s) return true;
    return false;
}

bool IsBuildOrTempArtifact(const std::wstring& lowerName) {
    static constexpr const wchar_t* kNoiseExts[] = {
        L".obj", L".pdb", L".ilk", L".tlog", L".idb", L".pch", L".ipdb",
        L".iobj", L".lastbuildstate", L".tmp", L".etl", L".dmp",
    };
    for (const auto* ext : kNoiseExts)
        if (lowerName.ends_with(ext)) return true;
    return false;
}

template<typename ViewT, typename StrT>
int ScoreFileCandidateParts(ViewT nameLower, ViewT stemLower, ViewT pathLower,
                            ViewT qLower, const std::vector<StrT>& words,
                            ViewT joinedNoSpace, int bias) {
    if (words.empty()) return -1;

    int score = -1;
    if (words.size() == 1) {
        const int sName = ScoreTextMatch(nameLower, qLower);
        const int sStem = ScoreTextMatch(stemLower, qLower);
        score = std::max(sName, sStem);
        if (score >= 0 && stemLower == qLower) score = std::max(score, 1900);
        if (score < 0 && pathLower.find(qLower) != ViewT::npos) {
            // Secondary match in folder ancestry (e.g. searching parent project name).
            score = 420;
        }
    } else {
        int nameHits = 0;
        int base = 0;
        for (const auto& w : words) {
            const ViewT wv(w);
            const int s = std::max(ScoreTextMatch(nameLower, wv), ScoreTextMatch(stemLower, wv));
            if (s >= 0) {
                ++nameHits;
                base += s;
            } else if (pathLower.find(wv) != ViewT::npos) {
                base += 420;
            } else {
                return -1;
            }
        }
        score = base / static_cast<int>(words.size()) + (nameHits == static_cast<int>(words.size()) ? 260 : 0);
        if (!joinedNoSpace.empty() && stemLower.find(joinedNoSpace) != ViewT::npos) score += 200;
    }

    if (score < 0) return -1;
    return std::max(1, score + bias);
}

int ScoreFileCandidate(const std::wstring& nameLower, const std::wstring& pathLower,
                       const std::wstring& qLower, const std::vector<std::wstring>& words,
                       bool isDir, const std::wstring& userProfileLower) {
    std::wstring joined;
    if (words.size() > 1) {
        for (const auto& w : words) joined += w;
    }
    int bias = isDir ? 90 : 0;
    if (!userProfileLower.empty() && pathLower.starts_with(userProfileLower)) bias += 70;
    if (IsBuildOrTempArtifact(nameLower)) bias -= 350;
    const std::wstring_view stem(nameLower.data(), FileStemLength(std::wstring_view(nameLower)));
    return ScoreFileCandidateParts(std::wstring_view(nameLower), stem, std::wstring_view(pathLower),
                                   std::wstring_view(qLower), words, std::wstring_view(joined), bias);
}

std::wstring FormatDisplayFolder(const fs::path& fullPath, const std::wstring& userProfile) {
    fs::path parent = fullPath.parent_path();
    if (parent.empty()) return fullPath.wstring();
    std::wstring pStr = parent.wstring();
    if (!userProfile.empty() && pStr.size() >= userProfile.size() &&
        _wcsnicmp(pStr.c_str(), userProfile.c_str(), userProfile.size()) == 0) {
        std::wstring tail = pStr.substr(userProfile.size());
        if (tail.empty()) return L"~";
        return L"~" + tail;
    }
    std::vector<std::wstring> parts;
    for (fs::path cur = parent; !cur.empty() && parts.size() < 2; ) {
        auto fn = cur.filename().wstring();
        if (fn.empty()) {
            parts.push_back(cur.wstring());
            break;
        }
        parts.push_back(std::move(fn));
        fs::path up = cur.parent_path();
        if (up == cur) break;
        cur = std::move(up);
    }
    std::reverse(parts.begin(), parts.end());
    std::wstring compact;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (i && !compact.ends_with(L'\\')) compact.push_back(L'\\');
        compact += parts[i];
    }
    return compact.empty() ? pStr : compact;
}

struct SiteShortcut {
    const wchar_t* key;
    const wchar_t* name;
    const wchar_t* searchUrl;
    const wchar_t* homeUrl;
    bool isPrompt = false;
};

constexpr SiteShortcut kSites[] = {
    { L"yt",   L"YouTube",     L"https://www.youtube.com/results?search_query=",       L"https://www.youtube.com",  false },
    { L"gpt",  L"ChatGPT",     L"https://chatgpt.com/?q=",                             L"https://chatgpt.com",      true  },
    { L"opus", L"Claude",      L"https://claude.ai/new?q=",                          L"https://claude.ai",        true  },
    { L"g",    L"Google",      L"https://www.google.com/search?q=",                    L"https://www.google.com",   false },
    { L"gh",   L"GitHub",      L"https://github.com/search?q=",                        L"https://github.com",       false },
    { L"ddg",  L"DuckDuckGo",  L"https://duckduckgo.com/?q=",                          L"https://duckduckgo.com",   false },
    { L"w",    L"Wikipedia",   L"https://en.wikipedia.org/wiki/Special:Search?search=", L"https://en.wikipedia.org", false },
    { L"maps", L"Google Maps", L"https://www.google.com/maps/search/",                 L"https://maps.google.com",  false },
    { L"r",    L"Reddit",      L"https://www.reddit.com/search/?q=",                   L"https://www.reddit.com",   false },
};

const SiteShortcut* FindSite(std::wstring_view keyLower) {
    for (const auto& s : kSites)
        if (keyLower == s.key) return &s;
    return nullptr;
}

bool TryParseSiteBang(const std::wstring& trimmed, const SiteShortcut*& siteOut, std::wstring& termOut) {
    const std::wstring norm = CollapseSpaces(trimmed);
    const std::wstring low = Lower(norm);
    if (norm.empty()) return false;

    if (const auto* exact = FindSite(low)) {
        siteOut = exact;
        termOut.clear();
        return true;
    }
    const auto firstSpace = norm.find(L' ');
    if (firstSpace != std::wstring::npos) {
        if (const auto* head = FindSite(low.substr(0, firstSpace))) {
            siteOut = head;
            termOut = Trim(norm.substr(firstSpace + 1));
            return !termOut.empty();
        }
    }
    const auto lastSpace = norm.rfind(L' ');
    if (lastSpace != std::wstring::npos) {
        if (const auto* tail = FindSite(low.substr(lastSpace + 1))) {
            siteOut = tail;
            termOut = Trim(norm.substr(0, lastSpace));
            return !termOut.empty();
        }
    }
    return false;
}

bool LooksLikeUrl(const std::wstring& trimmed, std::wstring& urlOut) {
    if (trimmed.empty() || std::any_of(trimmed.begin(), trimmed.end(), [](wchar_t c) {
        return std::iswspace(c) || std::iswcntrl(c) || c == L'"' || c == L'\\';
    })) return false;
    const std::wstring low = Lower(trimmed);
    const bool explicitScheme = low.starts_with(L"http://") || low.starts_with(L"https://");
    if (!explicitScheme && low.find(L"://") != low.npos) return false;
    auto url = explicitScheme ? trimmed : L"https://" + trimmed;
    URL_COMPONENTS parts{ sizeof(parts) };
    parts.dwHostNameLength = parts.dwUserNameLength = parts.dwPasswordLength = -1;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &parts) || !parts.dwHostNameLength ||
        parts.dwUserNameLength || parts.dwPasswordLength) return false;
    if (!explicitScheme) {
        const std::wstring_view host(parts.lpszHostName, parts.dwHostNameLength);
        const auto dot = host.rfind(L'.');
        if (dot == host.npos || dot == 0 || host.size() - dot < 3 ||
            !std::all_of(host.begin(), host.end(), [](wchar_t c) {
                return std::iswalnum(c) || c == L'.' || c == L'-';
            })) return false;
    }
    urlOut = std::move(url);
    return true;
}

// Simple recursive-descent math expression evaluator (+ - * / % parentheses).
struct MathParser {
    std::wstring_view s;
    size_t pos = 0;
    bool ok = true;

    void Skip() { while (pos < s.size() && std::iswspace(s[pos])) ++pos; }
    double ParseExpr() {
        double v = ParseTerm();
        while (ok) {
            Skip();
            if (pos < s.size() && s[pos] == L'+') { ++pos; v += ParseTerm(); }
            else if (pos < s.size() && s[pos] == L'-') { ++pos; v -= ParseTerm(); }
            else break;
        }
        return v;
    }
    double ParseTerm() {
        double v = ParseFactor();
        while (ok) {
            Skip();
            if (pos < s.size() && s[pos] == L'*') { ++pos; v *= ParseFactor(); }
            else if (pos < s.size() && s[pos] == L'/') {
                ++pos;
                double d = ParseFactor();
                if (d == 0.0) ok = false;
                else v /= d;
            } else if (pos < s.size() && s[pos] == L'%') {
                ++pos;
                double d = ParseFactor();
                if (d == 0.0) ok = false;
                else v = std::fmod(v, d);
            } else break;
        }
        return v;
    }
    double ParseFactor() {
        Skip();
        if (pos < s.size() && s[pos] == L'-') { ++pos; return -ParseFactor(); }
        if (pos < s.size() && s[pos] == L'+') { ++pos; return ParseFactor(); }
        if (pos < s.size() && s[pos] == L'(') {
            ++pos;
            double v = ParseExpr();
            Skip();
            if (pos >= s.size() || s[pos] != L')') ok = false;
            else ++pos;
            return v;
        }
        const size_t start = pos;
        bool seenDot = false;
        while (pos < s.size() && (std::iswdigit(s[pos]) || (s[pos] == L'.' && !seenDot))) {
            if (s[pos] == L'.') seenDot = true;
            ++pos;
        }
        if (pos == start) { ok = false; return 0.0; }
        wchar_t* endPtr = nullptr;
        std::wstring buf(s.substr(start, pos - start));
        double val = std::wcstod(buf.c_str(), &endPtr);
        if (!endPtr || *endPtr != L'\0') ok = false;
        return val;
    }
};

std::wstring FormatNumber(double v) {
    if (!std::isfinite(v)) return {};
    if (std::fabs(v) < 1e15) {
        const auto rounded = std::llround(v);
        if (std::fabs(v - rounded) < 1e-9) return std::to_wstring(rounded);
    }
    wchar_t buf[64]{};
    swprintf_s(buf, L"%.6g", v);
    return buf;
}

bool TryEvaluateMath(const std::wstring& trimmed, std::wstring& resultOut) {
    if (trimmed.size() < 3 || trimmed.size() > 512) return false;
    bool hasOp = false;
    for (wchar_t c : trimmed) {
        if (c == L'+' || c == L'-' || c == L'*' || c == L'/' || c == L'%' || c == L'(' || c == L')') hasOp = true;
        else if (!(std::iswdigit(c) || c == L'.' || std::iswspace(c))) return false;
    }
    if (!hasOp) return false;
    MathParser p{ trimmed };
    double val = p.ParseExpr();
    p.Skip();
    if (!p.ok || p.pos != trimmed.size()) return false;
    resultOut = FormatNumber(val);
    return !resultOut.empty();
}

struct CachedApp {
    std::wstring name, nameLower, target, detail;
};

std::mutex g_appsMutex;
std::vector<CachedApp> g_localApps;
std::atomic_bool g_appsLoaded{ false };
std::atomic_bool g_appsLoading{ false };

struct CompactFileEntry {
    uint32_t origOff = 0, lowOff = 0;
    uint16_t origLen = 0, lowLen = 0;
    uint16_t nameOffOrig = 0, nameOffLow = 0, stemLenLow = 0;
    int16_t scoreBias = 0;
    bool isDir = false;
};

struct FileArena {
    std::string orig;
    std::string low;
    std::vector<CompactFileEntry> entries;
    std::wstring userProfile;
};

std::mutex g_filesMutex;
std::shared_ptr<const FileArena> g_cachedFiles;
std::atomic_bool g_filesLoading{ false };
std::atomic<ULONGLONG> g_filesBuiltAt{ 0 };
constexpr size_t kMaxCachedFileEntries = 18000;

std::shared_ptr<const FileArena> GetCachedFilesSnapshot() {
    std::lock_guard lock(g_filesMutex);
    return g_cachedFiles;
}

std::wstring GetUserProfileDir() {
    if (PWSTR raw = nullptr; SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &raw)) && raw) {
        std::wstring p(raw);
        CoTaskMemFree(raw);
        return p;
    }
    return {};
}

bool SkipShortcutName(const std::wstring& lowerName) {
    return lowerName.find(L"uninstall") != std::wstring::npos ||
           lowerName.find(L"remove ") != std::wstring::npos ||
           lowerName.find(L"readme") != std::wstring::npos ||
           lowerName.find(L"release notes") != std::wstring::npos ||
           lowerName.find(L"documentation") != std::wstring::npos;
}

void CollectFolderShortcuts(const KNOWNFOLDERID& folderId, const wchar_t* tag,
                            std::vector<CachedApp>& out, std::unordered_set<std::wstring>& seenNames) {
    PWSTR raw = nullptr;
    if (FAILED(SHGetKnownFolderPath(folderId, 0, nullptr, &raw)) || !raw) return;
    fs::path root(raw);
    CoTaskMemFree(raw);
    std::error_code ec;
    for (fs::recursive_directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
         it != end; it.increment(ec)) {
        if (ec) { ec.clear(); continue; }
        if (!it->is_regular_file(ec)) continue;
        const auto ext = Lower(it->path().extension().wstring());
        if (ext != L".lnk" && ext != L".exe" && ext != L".url") continue;
        const std::wstring stem = it->path().stem().wstring();
        const std::wstring stemLower = Lower(stem);
        if (stem.empty() || SkipShortcutName(stemLower)) continue;
        if (!seenNames.insert(stemLower).second) continue;
        out.push_back({ stem, stemLower, it->path().wstring(), tag });
    }
}

void CollectAppPathsHive(HKEY rootHive, std::vector<CachedApp>& out, std::unordered_set<std::wstring>& seenNames) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(rootHive, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths",
                      0, KEY_READ, &key) != ERROR_SUCCESS) return;
    wchar_t sub[256]{};
    DWORD index = 0;
    for (;;) {
        DWORD subLen = static_cast<DWORD>(std::size(sub));
        if (RegEnumKeyExW(key, index++, sub, &subLen, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        HKEY appKey = nullptr;
        if (RegOpenKeyExW(key, sub, 0, KEY_READ, &appKey) != ERROR_SUCCESS) continue;
        wchar_t path[1024]{};
        DWORD size = sizeof(path);
        const LSTATUS ok = RegGetValueW(appKey, nullptr, nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
                                        nullptr, path, &size);
        RegCloseKey(appKey);
        if (ok != ERROR_SUCCESS) continue;
        std::wstring clean = Trim(path);
        if (clean.size() >= 2 && clean.front() == L'"' && clean.back() == L'"')
            clean = clean.substr(1, clean.size() - 2);
        if (clean.empty() || GetFileAttributesW(clean.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        std::wstring stem = fs::path(clean).stem().wstring();
        if (stem.empty()) stem = fs::path(sub).stem().wstring();
        const std::wstring stemLower = Lower(stem);
        if (SkipShortcutName(stemLower) || !seenNames.insert(stemLower).second) continue;
        out.push_back({ stem, stemLower, clean, L"App" });
    }
    RegCloseKey(key);
}

void RebuildLocalAppsSync() {
    std::vector<CachedApp> list;
    std::unordered_set<std::wstring> seenNames;
    CollectFolderShortcuts(FOLDERID_CommonPrograms, L"App", list, seenNames);
    CollectFolderShortcuts(FOLDERID_Programs, L"App", list, seenNames);
    CollectFolderShortcuts(FOLDERID_Desktop, L"Desktop", list, seenNames);
    CollectAppPathsHive(HKEY_CURRENT_USER, list, seenNames);
    CollectAppPathsHive(HKEY_LOCAL_MACHINE, list, seenNames);
    std::sort(list.begin(), list.end(), [](const CachedApp& a, const CachedApp& b) {
        return a.nameLower < b.nameLower;
    });
    {
        std::lock_guard lock(g_appsMutex);
        g_localApps = std::move(list);
    }
    g_appsLoaded = true;
    g_appsLoading = false;
}

struct BuiltinAction {
    const wchar_t* title;
    const wchar_t* subtitle;
    const wchar_t* target;
    const wchar_t* keywords;
    wchar_t glyph;
};

constexpr BuiltinAction kActions[] = {
    { L"Wi-Fi Controls",       L"Quick Controls",   L"notch:wifi",           L"wifi wireless network internet",       0xE701 },
    { L"Bluetooth Controls",   L"Quick Controls",   L"notch:bluetooth",      L"bluetooth pair headphones",            0xE702 },
    { L"Sound & Audio Output", L"Quick Controls",   L"notch:sound",          L"sound audio volume speaker mute",      0xE767 },
    { L"Display Brightness",   L"Quick Controls",   L"notch:display",        L"display brightness screen monitor",    0xE706 },
    { L"Search Settings & Browser", L"Notch Settings", L"notch:searchsettings", L"search settings browser hotkey shortcut", 0xE713 },
    { L"Notch Theme & Style",  L"Quick Controls",   L"notch:notch",          L"notch pill theme auto hide",           0xE9E9 },
    { L"Timer",                L"Notch",            L"notch:timer",          L"timer countdown alarm",                0xE916 },
    { L"File Shelf",           L"Notch",            L"notch:shelf",          L"shelf files drop",                     0xE7B8 },
    { L"Windows Settings",     L"System Settings",  L"ms-settings:",         L"settings preferences system",          0xE713 },
    { L"Windows Wi-Fi Settings", L"System Settings", L"ms-settings:network-wifi", L"windows wifi network settings",   0xE713 },
    { L"Mobile Hotspot Settings", L"System Settings", L"ms-settings:network-mobilehotspot", L"hotspot mobile tether share wifi", 0xE704 },
    { L"Windows Bluetooth Settings", L"System Settings", L"ms-settings:bluetooth", L"windows bluetooth settings",     0xE713 },
    { L"Windows Sound Settings", L"System Settings", L"ms-settings:sound",   L"windows sound audio settings",         0xE713 },
    { L"Windows Display Settings", L"System Settings", L"ms-settings:display", L"windows display resolution settings", 0xE713 },
    { L"Default Apps Settings", L"System Settings", L"ms-settings:defaultapps", L"default apps browser file association", 0xE713 },
    { L"Installed Apps",       L"System Settings",  L"ms-settings:appsfeatures", L"installed apps programs uninstall", 0xE713 },
    { L"Power & Battery",      L"System Settings",  L"ms-settings:powersleep", L"power battery sleep screen",         0xE713 },
    { L"Windows Update",       L"System Settings",  L"ms-settings:windowsupdate", L"windows update check",            0xE713 },
    { L"Task Manager",         L"Windows Tool",     L"taskmgr.exe",          L"task manager cpu memory process",      0xE9D9 },
    { L"Control Panel",        L"Windows Tool",     L"control.exe",          L"control panel classic settings",       0xE713 },
};

std::wstring SqlEscapeLike(std::wstring_view text) {
    std::wstring out;
    out.reserve(text.size() + 8);
    for (wchar_t ch : text) {
        if (ch == L'\'') out += L"''";
        else if (ch == L'%' || ch == L'_' || ch == L'[' || ch == L']') {
            out.push_back(L'[');
            out.push_back(ch);
            out.push_back(L']');
        } else if (!std::iswcntrl(ch)) {
            out.push_back(ch);
        }
    }
    return out;
}

void QueryWindowsSearch(const std::wstring& query, const std::atomic_bool& cancel,
                        std::vector<SearchItem>& out, std::unordered_set<std::wstring>& seenPaths,
                        const std::wstring& userProfile) {
    if (query.size() < 2 || cancel) return;
    CLSID clsid{};
    if (FAILED(CLSIDFromProgID(L"Search.CollatorDSO", &clsid))) return;

    IDBInitialize* dbInit = nullptr;
    if (FAILED(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, IID_IDBInitialize, reinterpret_cast<void**>(&dbInit))))
        return;

    struct ReleaseGuard { IUnknown* ptr; ~ReleaseGuard() { if (ptr) ptr->Release(); } } initGuard{ dbInit };

    if (FAILED(dbInit->Initialize())) return;
    IDBCreateSession* createSession = nullptr;
    if (FAILED(dbInit->QueryInterface(IID_IDBCreateSession, reinterpret_cast<void**>(&createSession)))) return;
    ReleaseGuard sessFacGuard{ createSession };

    IDBCreateCommand* createCmd = nullptr;
    if (FAILED(createSession->CreateSession(nullptr, IID_IDBCreateCommand, reinterpret_cast<IUnknown**>(&createCmd))))
        return;
    ReleaseGuard sessGuard{ createCmd };

    ICommandText* cmdText = nullptr;
    if (FAILED(createCmd->CreateCommand(nullptr, IID_ICommandText, reinterpret_cast<IUnknown**>(&cmdText)))) return;
    ReleaseGuard cmdGuard{ cmdText };

    const std::wstring qLower = Lower(query);
    const auto words = SplitWordsLower(qLower);
    if (words.empty()) return;

    std::wstring whereClause;
    for (size_t i = 0; i < words.size() && i < 4; ++i) {
        const std::wstring esc = SqlEscapeLike(words[i]);
        if (esc.empty()) continue;
        if (!whereClause.empty()) whereClause += L" AND ";
        whereClause += L"(System.ItemNameDisplay LIKE '%" + esc + L"%' OR System.ItemPathDisplay LIKE '%" + esc + L"%')";
    }
    if (whereClause.empty()) return;

    const std::wstring sql =
        L"SELECT TOP 60 System.ItemNameDisplay, System.ItemPathDisplay, System.ItemTypeText "
        L"FROM SystemIndex WHERE " + whereClause + L" "
        L"AND (System.FileExtension IS NULL OR System.FileExtension <> '.lnk') "
        L"ORDER BY System.Search.Rank DESC, System.DateModified DESC";

    // DBGUID_DEFAULT {c8b521fb-5cf3-11ce-ade5-00aa0044773d}
    static constexpr GUID kDbGuidDefault = { 0xc8b521fb, 0x5cf3, 0x11ce, { 0xad, 0xe5, 0x00, 0xaa, 0x00, 0x44, 0x77, 0x3d } };
    if (FAILED(cmdText->SetCommandText(kDbGuidDefault, sql.c_str()))) return;

    IRowset* rowset = nullptr;
    if (FAILED(cmdText->Execute(nullptr, IID_IRowset, nullptr, nullptr, reinterpret_cast<IUnknown**>(&rowset))) || !rowset)
        return;
    ReleaseGuard rsGuard{ rowset };

    IAccessor* accessor = nullptr;
    if (FAILED(rowset->QueryInterface(IID_IAccessor, reinterpret_cast<void**>(&accessor)))) return;
    ReleaseGuard accGuard{ accessor };

    struct RowBuf {
        DBSTATUS sName, sPath, sType;
        wchar_t name[260];
        wchar_t path[1024];
        wchar_t type[128];
    };
    DBBINDING bindings[3]{};
    auto setBinding = [](DBBINDING& b, DBORDINAL ord, DBBYTEOFFSET offVal, DBLENGTH maxBytes, DBBYTEOFFSET offStat) {
        b.iOrdinal = ord;
        b.obValue = offVal;
        b.obStatus = offStat;
        b.dwPart = DBPART_VALUE | DBPART_STATUS;
        b.dwMemOwner = DBMEMOWNER_CLIENTOWNED;
        b.eParamIO = DBPARAMIO_NOTPARAM;
        b.cbMaxLen = maxBytes;
        b.wType = DBTYPE_WSTR;
    };
    setBinding(bindings[0], 1, offsetof(RowBuf, name), sizeof(RowBuf::name), offsetof(RowBuf, sName));
    setBinding(bindings[1], 2, offsetof(RowBuf, path), sizeof(RowBuf::path), offsetof(RowBuf, sPath));
    setBinding(bindings[2], 3, offsetof(RowBuf, type), sizeof(RowBuf::type), offsetof(RowBuf, sType));

    HACCESSOR hAcc = 0;
    if (FAILED(accessor->CreateAccessor(DBACCESSOR_ROWDATA, 3, bindings, sizeof(RowBuf), &hAcc, nullptr))) return;

    const std::wstring profileLower = Lower(userProfile);
    constexpr DBCOUNTITEM kBatchSize = 60;
    HROW rows[60]{};
    HROW* pRows = rows;
    DBCOUNTITEM obtained = 0;
    if (SUCCEEDED(rowset->GetNextRows(DB_NULL_HCHAPTER, 0, kBatchSize, &obtained, &pRows))) {
        for (DBCOUNTITEM i = 0; i < obtained && !cancel; ++i) {
            RowBuf buf{};
            if (SUCCEEDED(rowset->GetData(rows[i], hAcc, &buf)) &&
                buf.sName == DBSTATUS_S_OK && buf.sPath == DBSTATUS_S_OK) {
                std::wstring path = buf.path;
                std::wstring name = buf.name;
                if (path.empty()) continue;
                const std::wstring pathLow = Lower(path);
                if (IsNoisySystemOrBuildPath(pathLow)) continue;
                if (!seenPaths.insert(pathLow).second) continue;

                const DWORD attrs = GetFileAttributesW(path.c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES) continue;
                const bool isDir = (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
                const std::wstring nameLow = Lower(name);
                int score = ScoreFileCandidate(nameLow, pathLow, qLower, words, isDir, profileLower);
                if (score < 0) continue;

                out.push_back({
                    isDir ? SearchKind::Folder : SearchKind::File,
                    name,
                    FormatDisplayFolder(path, userProfile),
                    path,
                    L"",
                    static_cast<wchar_t>(isDir ? 0xE8B7 : 0xE8A5),
                    score
                });
            }
        }
        rowset->ReleaseRows(obtained, rows, nullptr, nullptr, nullptr);
    }
    accessor->ReleaseAccessor(hAcc, nullptr);
}

template<class Callback>
void WalkFilesystemBfs(const std::atomic_bool& cancel, int maxEntries, ULONGLONG budgetMs,
                       const std::wstring& userProfile, Callback&& onEntry) {
    struct Node { std::wstring dir; int depth; int maxDepth; };
    std::deque<Node> queue;
    std::unordered_set<std::wstring> queuedDirs;

    auto enqueueKnown = [&](const KNOWNFOLDERID& id, int maxDepth) {
        PWSTR raw = nullptr;
        if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &raw)) && raw) {
            std::wstring p(raw);
            CoTaskMemFree(raw);
            if (!p.empty() && queuedDirs.insert(Lower(p)).second)
                queue.push_back({ std::move(p), 0, maxDepth });
        }
    };

    enqueueKnown(FOLDERID_Desktop, 7);
    enqueueKnown(FOLDERID_Documents, 7);
    enqueueKnown(FOLDERID_Downloads, 7);
    enqueueKnown(FOLDERID_Pictures, 5);
    enqueueKnown(FOLDERID_Videos, 5);
    enqueueKnown(FOLDERID_Music, 4);
    if (!userProfile.empty() && queuedDirs.insert(Lower(userProfile)).second)
        queue.push_back({ userProfile, 0, 4 });

    wchar_t driveBuf[256]{};
    const DWORD dLen = GetLogicalDriveStringsW(static_cast<DWORD>(std::size(driveBuf)), driveBuf);
    for (const wchar_t* p = driveBuf; dLen > 0 && *p; p += wcslen(p) + 1) {
        if (GetDriveTypeW(p) != DRIVE_FIXED) continue;
        std::wstring drv = p;
        while (drv.size() > 3 && drv.back() == L'\\') drv.pop_back();
        const bool isSystemDrive = !drv.empty() && std::towupper(drv[0]) == L'C';
        const int maxD = isSystemDrive ? 4 : 6;
        if (queuedDirs.insert(Lower(drv)).second)
            queue.push_back({ std::move(drv), 0, maxD });
    }

    int visited = 0;
    const ULONGLONG deadline = GetTickCount64() + budgetMs;
    while (!queue.empty() && !cancel && visited < maxEntries && GetTickCount64() <= deadline) {
        Node cur = std::move(queue.front());
        queue.pop_front();
        if (cur.depth > cur.maxDepth) continue;

        std::wstring pattern = cur.dir;
        if (!pattern.ends_with(L'\\')) pattern.push_back(L'\\');
        pattern.push_back(L'*');

        WIN32_FIND_DATAW ffd{};
        HANDLE hFind = FindFirstFileExW(pattern.c_str(), FindExInfoBasic, &ffd,
                                        FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
        if (hFind == INVALID_HANDLE_VALUE) continue;

        do {
            if (cancel || ++visited >= maxEntries || GetTickCount64() > deadline) break;
            if (ffd.cFileName[0] == L'.' &&
                (ffd.cFileName[1] == L'\0' || (ffd.cFileName[1] == L'.' && ffd.cFileName[2] == L'\0'))) {
                continue;
            }
            const bool isDir = (ffd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            const bool isReparse = (ffd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
            if (isDir && isReparse) continue;

            std::wstring name = ffd.cFileName;
            std::wstring nameLow = Lower(name);
            if (isDir && ShouldSkipDirectoryName(nameLow)) continue;
            if (!isDir && (ffd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) != 0) continue;

            std::wstring fullPath = cur.dir;
            if (!fullPath.ends_with(L'\\')) fullPath.push_back(L'\\');
            fullPath += name;

            std::wstring pathLow = Lower(fullPath);
            if (isDir && cur.depth < cur.maxDepth && !IsNoisySystemOrBuildPath(pathLow + L"\\")) {
                if (queuedDirs.insert(pathLow).second)
                    queue.push_back({ fullPath, cur.depth + 1, cur.maxDepth });
            }

            if (nameLow.ends_with(L".lnk")) continue;
            onEntry(std::move(name), std::move(nameLow), std::move(pathLow), std::move(fullPath), isDir);
        } while (FindNextFileW(hFind, &ffd));
        FindClose(hFind);
    }
}

void RebuildFileIndexSync() {
    const std::wstring userProfile = GetUserProfileDir();
    const std::wstring profileLower = Lower(userProfile);
    auto next = std::make_shared<FileArena>();
    next->userProfile = userProfile;
    next->orig.reserve(720000);
    next->low.reserve(720000);
    next->entries.reserve(8192);

    const std::atomic_bool neverCancel{ false };
    WalkFilesystemBfs(neverCancel, static_cast<int>(kMaxCachedFileEntries), 2000, userProfile,
                      [&](std::wstring, std::wstring nameLow, std::wstring pathLow,
                          std::wstring fullPath, bool isDir) {
        if (!isDir && IsBuildOrTempArtifact(nameLow)) return;
        const std::string origUtf8 = ToUtf8(fullPath);
        const std::string lowUtf8 = ToUtf8(pathLow);
        if (origUtf8.empty() || lowUtf8.empty() || origUtf8.size() > 65000 || lowUtf8.size() > 65000) return;

        const size_t origSlash = origUtf8.rfind('\\');
        const size_t lowSlash = lowUtf8.rfind('\\');
        const uint16_t nameOffOrig = origSlash == std::string::npos ? 0 : static_cast<uint16_t>(origSlash + 1);
        const uint16_t nameOffLow = lowSlash == std::string::npos ? 0 : static_cast<uint16_t>(lowSlash + 1);
        const std::string_view lowNameView(lowUtf8.data() + nameOffLow, lowUtf8.size() - nameOffLow);
        const uint16_t stemLenLow = static_cast<uint16_t>(FileStemLength(lowNameView));
        int16_t bias = isDir ? 90 : 0;
        if (!profileLower.empty() && pathLow.starts_with(profileLower)) bias += 70;

        CompactFileEntry e{};
        e.origOff = static_cast<uint32_t>(next->orig.size());
        e.lowOff = static_cast<uint32_t>(next->low.size());
        e.origLen = static_cast<uint16_t>(origUtf8.size());
        e.lowLen = static_cast<uint16_t>(lowUtf8.size());
        e.nameOffOrig = nameOffOrig;
        e.nameOffLow = nameOffLow;
        e.stemLenLow = stemLenLow;
        e.scoreBias = bias;
        e.isDir = isDir;

        next->orig.append(origUtf8);
        next->low.append(lowUtf8);
        next->entries.push_back(e);
    });
    next->orig.shrink_to_fit();
    next->low.shrink_to_fit();
    next->entries.shrink_to_fit();
    {
        std::lock_guard lock(g_filesMutex);
        g_cachedFiles = std::move(next);
    }
    g_filesBuiltAt = GetTickCount64();
    g_filesLoading = false;
    _heapmin();
}

void QueryDeepFilesystemBfs(const std::wstring& query, const std::atomic_bool& cancel,
                            std::vector<SearchItem>& out, std::unordered_set<std::wstring>& seenPaths,
                            const std::wstring& userProfile) {
    if (query.size() < 2 || cancel) return;
    const std::wstring qLower = Lower(query);
    const auto words = SplitWordsLower(qLower);
    if (words.empty()) return;
    const std::wstring profileLower = Lower(userProfile);

    WalkFilesystemBfs(cancel, 22000, 350, userProfile,
                      [&](std::wstring name, std::wstring nameLow, std::wstring pathLow,
                          std::wstring fullPath, bool isDir) {
        const int score = ScoreFileCandidate(nameLow, pathLow, qLower, words, isDir, profileLower);
        if (score < 0) return;
        if (!seenPaths.insert(pathLow).second) return;
        out.push_back({
            isDir ? SearchKind::Folder : SearchKind::File,
            std::move(name),
            FormatDisplayFolder(fullPath, userProfile),
            std::move(fullPath),
            L"",
            static_cast<wchar_t>(isDir ? 0xE8B7 : 0xE8A5),
            score
        });
    });
}

std::wstring ExtractExeFromCommand(std::wstring_view cmd) {
    std::wstring trimmed = Trim(cmd);
    if (trimmed.empty()) return {};
    if (trimmed.front() == L'"') {
        const auto endQuote = trimmed.find(L'"', 1);
        if (endQuote != std::wstring::npos) return trimmed.substr(1, endQuote - 1);
    }
    const auto exePos = Lower(trimmed).find(L".exe");
    if (exePos != std::wstring::npos) return trimmed.substr(0, exePos + 4);
    const auto space = trimmed.find(L' ');
    return space == std::wstring::npos ? trimmed : trimmed.substr(0, space);
}

std::wstring FriendlyExeName(const std::wstring& exePath) {
    DWORD handle = 0;
    DWORD infoSize = GetFileVersionInfoSizeW(exePath.c_str(), &handle);
    if (infoSize > 0) {
        std::vector<BYTE> data(infoSize);
        if (GetFileVersionInfoW(exePath.c_str(), 0, infoSize, data.data())) {
            struct LangCodePage { WORD lang, cp; };
            LangCodePage* lp = nullptr;
            UINT lpLen = 0;
            if (VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<LPVOID*>(&lp), &lpLen) &&
                lpLen >= sizeof(LangCodePage)) {
                wchar_t sub[64]{};
                swprintf_s(sub, L"\\StringFileInfo\\%04x%04x\\FileDescription", lp[0].lang, lp[0].cp);
                LPWSTR value = nullptr;
                UINT valueLen = 0;
                if (VerQueryValueW(data.data(), sub, reinterpret_cast<LPVOID*>(&value), &valueLen) && value && *value)
                    return Trim(value);
            }
        }
    }
    std::wstring stem = fs::path(exePath).stem().wstring();
    if (!stem.empty()) stem[0] = static_cast<wchar_t>(std::towupper(stem[0]));
    return stem.empty() ? exePath : stem;
}

void ScanStartMenuInternet(HKEY rootHive, std::vector<BrowserOption>& out, std::unordered_set<std::wstring>& seenPaths) {
    HKEY root = nullptr;
    if (RegOpenKeyExW(rootHive, L"SOFTWARE\\Clients\\StartMenuInternet", 0, KEY_READ, &root) != ERROR_SUCCESS) return;
    wchar_t keyName[256]{};
    DWORD idx = 0;
    for (;;) {
        DWORD len = static_cast<DWORD>(std::size(keyName));
        if (RegEnumKeyExW(root, idx++, keyName, &len, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        wchar_t cmd[1024]{};
        DWORD cmdSize = sizeof(cmd);
        const std::wstring cmdSub = std::wstring(keyName) + L"\\shell\\open\\command";
        if (RegGetValueW(root, cmdSub.c_str(), nullptr, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ,
                         nullptr, cmd, &cmdSize) != ERROR_SUCCESS) continue;
        std::wstring exe = ExtractExeFromCommand(cmd);
        if (exe.empty() || GetFileAttributesW(exe.c_str()) == INVALID_FILE_ATTRIBUTES) continue;
        if (!seenPaths.insert(Lower(exe)).second) continue;

        wchar_t disp[256]{};
        DWORD dispSize = sizeof(disp);
        std::wstring name;
        if (RegGetValueW(root, keyName, nullptr, RRF_RT_REG_SZ, nullptr, disp, &dispSize) == ERROR_SUCCESS && *disp)
            name = Trim(disp);
        if (name.empty()) name = FriendlyExeName(exe);
        out.push_back({ name, exe, false });
    }
    RegCloseKey(root);
}

void AddFallbackBrowserPaths(std::vector<BrowserOption>& out, std::unordered_set<std::wstring>& seenPaths) {
    PWSTR localApp = nullptr, progFiles = nullptr, progFilesX86 = nullptr;
    SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp);
    SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &progFiles);
    SHGetKnownFolderPath(FOLDERID_ProgramFilesX86, 0, nullptr, &progFilesX86);

    const fs::path roots[] = {
        progFiles ? fs::path(progFiles) : fs::path{},
        progFilesX86 ? fs::path(progFilesX86) : fs::path{},
        localApp ? fs::path(localApp) : fs::path{},
    };
    constexpr std::pair<const wchar_t*, const wchar_t*> candidates[] = {
        { L"Brave Browser",   L"BraveSoftware\\Brave-Browser\\Application\\brave.exe" },
        { L"Google Chrome",   L"Google\\Chrome\\Application\\chrome.exe" },
        { L"Microsoft Edge",  L"Microsoft\\Edge\\Application\\msedge.exe" },
        { L"Mozilla Firefox", L"Mozilla Firefox\\firefox.exe" },
        { L"Zen Browser",     L"Zen Browser\\zen.exe" },
        { L"Opera",           L"Programs\\Opera\\opera.exe" },
        { L"Vivaldi",         L"Vivaldi\\Application\\vivaldi.exe" },
    };
    for (const auto& [label, rel] : candidates) {
        for (const auto& base : roots) {
            if (base.empty()) continue;
            fs::path p = base / rel;
            std::error_code ec;
            if (fs::is_regular_file(p, ec)) {
                std::wstring pathStr = p.wstring();
                if (seenPaths.insert(Lower(pathStr)).second)
                    out.push_back({ label, pathStr, false });
                break;
            }
        }
    }
    if (localApp) CoTaskMemFree(localApp);
    if (progFiles) CoTaskMemFree(progFiles);
    if (progFilesX86) CoTaskMemFree(progFilesX86);
}

bool CopyTextToClipboard(const std::wstring& text) {
    if (!OpenClipboard(nullptr)) return false;
    EmptyClipboard();
    const SIZE_T bytes = (text.size() + 1) * sizeof(wchar_t);
    HGLOBAL mem = GlobalAlloc(GMEM_MOVEABLE, bytes);
    if (!mem) { CloseClipboard(); return false; }
    if (void* ptr = GlobalLock(mem)) {
        memcpy(ptr, text.c_str(), bytes);
        GlobalUnlock(mem);
    }
    SetClipboardData(CF_UNICODETEXT, mem);
    CloseClipboard();
    return true;
}

}

std::wstring EncodeUrlComponent(const std::wstring& text) {
    if (text.empty()) return {};
    const int needed = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                                           nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string utf8(needed, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        utf8.data(), needed, nullptr, nullptr);
    static constexpr wchar_t kHex[] = L"0123456789ABCDEF";
    std::wstring out;
    out.reserve(utf8.size() * 3);
    for (unsigned char c : utf8) {
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~') {
            out.push_back(static_cast<wchar_t>(c));
        } else {
            out.push_back(L'%');
            out.push_back(kHex[(c >> 4) & 0xF]);
            out.push_back(kHex[c & 0xF]);
        }
    }
    return out;
}

void WarmSearchCache() {
    if (!g_appsLoaded && !g_appsLoading.exchange(true))
        std::thread([] { RebuildLocalAppsSync(); }).detach();
    const bool stale = !g_filesBuiltAt || (GetTickCount64() - g_filesBuiltAt > 60000);
    if (stale && !g_filesLoading.exchange(true))
        std::thread([] { RebuildFileIndexSync(); }).detach();
}

void RefreshLocalAppsCache() {
    if (g_appsLoading.exchange(true)) return;
    std::thread([] { RebuildLocalAppsSync(); }).detach();
}

std::vector<SearchItem> QueryInstant(const std::wstring& query, const std::wstring& fallbackBang,
                                     const std::wstring& browserLabel) {
    if (!g_appsLoaded && !g_appsLoading) WarmSearchCache();

    const std::wstring trimmed = Trim(query);
    std::vector<SearchItem> results;
    if (trimmed.empty()) {
        results.push_back({ SearchKind::WebSearch, L"Search YouTube: type 'scoopcast yt'",
                            L"Browser: " + browserLabel, L"https://www.youtube.com", L"", 0xE774, 900 });
        for (size_t i = 0; i < 6; ++i) {
            const auto& act = kActions[i];
            results.push_back({ SearchKind::Action, act.title, act.subtitle, act.target, L"", act.glyph, 800 - static_cast<int>(i) });
        }
        return results;
    }

    const std::wstring qLower = Lower(trimmed);

    // 1. Site search shortcuts (e.g., "scoopcast yt" or "yt scoopcast")
    const SiteShortcut* bangSite = nullptr;
    std::wstring bangTerm;
    if (TryParseSiteBang(trimmed, bangSite, bangTerm)) {
        if (bangTerm.empty()) {
            results.push_back({ SearchKind::WebSearch,
                                std::wstring(L"Open ") + bangSite->name,
                                browserLabel + L" · " + bangSite->homeUrl,
                                bangSite->homeUrl,
                                L"",
                                0xE774,
                                2300 });
        } else {
            const std::wstring title = bangSite->isPrompt
                ? std::wstring(L"Ask ") + bangSite->name + L": \"" + bangTerm + L"\""
                : std::wstring(L"Search ") + bangSite->name + L" for \"" + bangTerm + L"\"";
            results.push_back({ SearchKind::WebSearch,
                                title,
                                browserLabel,
                                std::wstring(bangSite->searchUrl) + EncodeUrlComponent(bangTerm),
                                L"",
                                0xE774,
                                2500 });
        }
    }

    // 2. Direct URL (e.g., "github.com" or "https://...")
    std::wstring directUrl;
    if (LooksLikeUrl(trimmed, directUrl)) {
        results.push_back({ SearchKind::Url,
                            L"Open " + trimmed,
                            browserLabel + L" · " + directUrl,
                            directUrl,
                            L"",
                            0xE774,
                            2250 });
    }

    // 2b. Direct local folder or file path (supports quoted "Copy as path")
    {
        std::wstring pathProbe = trimmed;
        if (pathProbe.size() >= 2 && pathProbe.front() == L'"' && pathProbe.back() == L'"')
            pathProbe = pathProbe.substr(1, pathProbe.size() - 2);
        if (pathProbe.size() >= 3 && ((std::iswalpha(pathProbe[0]) && pathProbe[1] == L':') || pathProbe.starts_with(L"\\\\"))) {
            std::error_code ec;
            if (fs::exists(pathProbe, ec)) {
                const bool isDir = fs::is_directory(pathProbe, ec);
                fs::path p(pathProbe);
                std::wstring title = p.filename().wstring();
                if (title.empty()) title = pathProbe;
                std::wstring parent = p.parent_path().wstring();
                results.push_back({
                    isDir ? SearchKind::Folder : SearchKind::File,
                    title,
                    parent.empty() ? pathProbe : parent,
                    pathProbe,
                    L"",
                    static_cast<wchar_t>(isDir ? 0xE8B7 : 0xE8A5),
                    2450
                });
            }
        }
    }

    // 3. Inline Math calculation
    std::wstring mathResult;
    if (TryEvaluateMath(trimmed, mathResult)) {
        results.push_back({ SearchKind::Math,
                            L"= " + mathResult,
                            L"Copy answer",
                            mathResult,
                            L"",
                            0xE8EF,
                            2400 });
    }

    // 4. Quick Controls & Windows Settings matches
    for (const auto& act : kActions) {
        int s1 = ScoreTextMatch(Lower(act.title), qLower);
        int s2 = ContainsCi(act.keywords, trimmed) ? 850 : -1;
        int score = std::max(s1, s2);
        if (score > 0) {
            results.push_back({ SearchKind::Action, act.title, act.subtitle, act.target, L"", act.glyph, score });
        }
    }

    // 5. Local Desktop Apps (no Microsoft Store / UWP)
    {
        std::vector<SearchItem> appHits;
        std::lock_guard lock(g_appsMutex);
        for (const auto& app : g_localApps) {
            int score = ScoreTextMatch(app.nameLower, qLower);
            if (score > 0) {
                appHits.push_back({ SearchKind::App, app.name, app.detail, app.target, L"", 0xE71D, score });
            }
        }
        std::sort(appHits.begin(), appHits.end(), [](const SearchItem& a, const SearchItem& b) {
            return a.score != b.score ? a.score > b.score : a.title < b.title;
        });
        if (appHits.size() > kMaxInstantApps) appHits.resize(kMaxInstantApps);
        results.insert(results.end(), std::make_move_iterator(appHits.begin()), std::make_move_iterator(appHits.end()));
    }

    // 5b. Instant In-Memory Local Files & Folders (< 2 ms, compact UTF-8 arena)
    if (trimmed.size() >= 2 && !(bangSite && !bangTerm.empty())) {
        if (auto snap = GetCachedFilesSnapshot()) {
            const auto wideWords = SplitWordsLower(qLower);
            if (!wideWords.empty()) {
                const std::string qLowUtf8 = ToUtf8(qLower);
                std::vector<std::string> wordsUtf8;
                wordsUtf8.reserve(wideWords.size());
                std::string joinedUtf8;
                for (const auto& w : wideWords) {
                    wordsUtf8.push_back(ToUtf8(w));
                    if (wideWords.size() > 1) joinedUtf8 += wordsUtf8.back();
                }

                std::vector<std::string> existingTargets;
                for (const auto& r : results) {
                    if (r.kind == SearchKind::File || r.kind == SearchKind::Folder)
                        existingTargets.push_back(ToUtf8(Lower(r.target)));
                }
                const bool singleNoAcronym = wordsUtf8.size() == 1 &&
                    (qLowUtf8.size() > 8 || qLowUtf8.find('\\') != std::string::npos || qLowUtf8.find('/') != std::string::npos);

                struct TopHit { int score; size_t idx; size_t nameLen; };
                std::vector<TopHit> topHits;
                topHits.reserve(kMaxFileResults + 1);
                auto worseHit = [](const TopHit& a, const TopHit& b) {
                    return a.score != b.score ? a.score > b.score : a.nameLen < b.nameLen;
                };

                const auto& arena = *snap;
                for (size_t i = 0; i < arena.entries.size(); ++i) {
                    const auto& e = arena.entries[i];
                    const std::string_view pathLow(arena.low.data() + e.lowOff, e.lowLen);
                    const std::string_view nameLow(pathLow.data() + e.nameOffLow, e.lowLen - e.nameOffLow);
                    if (topHits.size() == kMaxFileResults && singleNoAcronym && topHits.front().score > 580) {
                        if (nameLow.find(qLowUtf8) == std::string_view::npos) continue;
                    }
                    bool allInPath = true;
                    for (const auto& w : wordsUtf8) {
                        if (pathLow.find(w) == std::string_view::npos) { allInPath = false; break; }
                    }
                    if (!allInPath) continue;
                    if (!existingTargets.empty() &&
                        std::find(existingTargets.begin(), existingTargets.end(), pathLow) != existingTargets.end()) {
                        continue;
                    }

                    const std::string_view stemLow(nameLow.data(), e.stemLenLow);
                    const int score = ScoreFileCandidateParts(nameLow, stemLow, pathLow,
                                                              std::string_view(qLowUtf8), wordsUtf8,
                                                              std::string_view(joinedUtf8), e.scoreBias);
                    if (score <= 0) continue;

                    const size_t nameLenOrig = static_cast<size_t>(e.origLen - e.nameOffOrig);
                    const TopHit cand{ score, i, nameLenOrig };
                    if (topHits.size() < kMaxFileResults) {
                        topHits.push_back(cand);
                        if (topHits.size() == kMaxFileResults)
                            std::make_heap(topHits.begin(), topHits.end(), worseHit);
                    } else if (worseHit(cand, topHits.front())) {
                        std::pop_heap(topHits.begin(), topHits.end(), worseHit);
                        topHits.back() = cand;
                        std::push_heap(topHits.begin(), topHits.end(), worseHit);
                    }
                }
                std::sort(topHits.begin(), topHits.end(), worseHit);
                for (const auto& h : topHits) {
                    const auto& e = arena.entries[h.idx];
                    const std::string_view fullOrig(arena.orig.data() + e.origOff, e.origLen);
                    const std::string_view nameOrig(fullOrig.data() + e.nameOffOrig, e.origLen - e.nameOffOrig);
                    std::wstring fullWide = ToWide(fullOrig);
                    std::wstring nameWide = ToWide(nameOrig);
                    results.push_back({
                        e.isDir ? SearchKind::Folder : SearchKind::File,
                        std::move(nameWide),
                        FormatDisplayFolder(fullWide, arena.userProfile),
                        std::move(fullWide),
                        L"",
                        static_cast<wchar_t>(e.isDir ? 0xE8B7 : 0xE8A5),
                        h.score
                    });
                }
            }
        }
    }

    // 6. General fallback web search using user's default fallback engine
    if (!bangSite || bangTerm.empty()) {
        const auto* fb = FindSite(Lower(fallbackBang));
        if (!fb) fb = &kSites[1]; // Google
        results.push_back({ SearchKind::WebSearch,
                            std::wstring(L"Search ") + fb->name + L" for \"" + trimmed + L"\"",
                            browserLabel + L" · Shortcut 'yt' for YouTube",
                            std::wstring(fb->searchUrl) + EncodeUrlComponent(trimmed),
                            L"",
                            0xE774,
                            120 });
    }

    std::sort(results.begin(), results.end(), [](const SearchItem& a, const SearchItem& b) {
        return a.score != b.score ? a.score > b.score : a.title < b.title;
    });
    return results;
}

std::vector<SearchItem> QueryFiles(const std::wstring& query, const std::atomic_bool& cancel) {
    const std::wstring trimmed = Trim(query);
    if (trimmed.size() < 2 || cancel) return {};

    const SiteShortcut* ignoredSite = nullptr;
    std::wstring ignoredTerm;
    if (TryParseSiteBang(trimmed, ignoredSite, ignoredTerm) && !ignoredTerm.empty())
        return {};

    const std::wstring userProfile = GetUserProfileDir();
    std::vector<SearchItem> files;
    std::unordered_set<std::wstring> seenPaths;
    QueryWindowsSearch(trimmed, cancel, files, seenPaths, userProfile);
    if (!cancel)
        QueryDeepFilesystemBfs(trimmed, cancel, files, seenPaths, userProfile);

    std::sort(files.begin(), files.end(), [](const SearchItem& a, const SearchItem& b) {
        return a.score != b.score ? a.score > b.score : a.title.size() != b.title.size()
            ? a.title.size() < b.title.size() : a.title < b.title;
    });
    if (files.size() > kMaxFileResults) files.resize(kMaxFileResults);
    return files;
}

std::wstring FolderForSearchItem(const SearchItem& item) {
    if (item.target.empty()) return {};
    std::error_code ec;
    if (item.kind == SearchKind::Folder) {
        if (fs::is_directory(item.target, ec)) return item.target;
        return {};
    }
    if (item.kind == SearchKind::File) {
        fs::path parent = fs::path(item.target).parent_path();
        if (!parent.empty() && fs::is_directory(parent, ec)) return parent.wstring();
    }
    return {};
}

bool ResolveTerminalCommand(const std::wstring& folderPath, std::wstring& exeOut, std::wstring& argsOut) {
    std::error_code ec;
    if (folderPath.empty() || !fs::is_directory(folderPath, ec)) return false;
    std::wstring clean = fs::path(folderPath).lexically_normal().wstring();
    while (clean.size() > 3 && (clean.back() == L'\\' || clean.back() == L'/')) clean.pop_back();

    // Avoid a trailing backslash right before the closing quote on drive roots (e.g., C:\").
    std::wstring quotedArg = clean;
    if (!quotedArg.empty() && quotedArg.back() == L'\\') quotedArg.push_back(L'.');

    wchar_t wtBuf[MAX_PATH]{};
    std::wstring wtPath;
    PWSTR localApp = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &localApp)) && localApp) {
        fs::path candidate = fs::path(localApp) / L"Microsoft\\WindowsApps\\wt.exe";
        CoTaskMemFree(localApp);
        if (fs::is_regular_file(candidate, ec)) wtPath = candidate.wstring();
    }
    if (wtPath.empty() && SearchPathW(nullptr, L"wt.exe", nullptr, _countof(wtBuf), wtBuf, nullptr) > 0)
        wtPath = wtBuf;

    if (!wtPath.empty()) {
        exeOut = std::move(wtPath);
        argsOut = L"-d \"" + quotedArg + L"\"";
        return true;
    }

    exeOut = L"powershell.exe";
    argsOut = L"-NoExit";
    return true;
}

bool OpenFolderInTerminal(const std::wstring& folderPath, std::wstring& errorOut) {
    std::wstring exe, args;
    if (!ResolveTerminalCommand(folderPath, exe, args)) {
        errorOut = L"Selected item is not a valid folder.";
        return false;
    }
    std::wstring clean = fs::path(folderPath).lexically_normal().wstring();
    while (clean.size() > 3 && (clean.back() == L'\\' || clean.back() == L'/')) clean.pop_back();
    const INT_PTR rc = reinterpret_cast<INT_PTR>(ShellExecuteW(
        nullptr, L"open", exe.c_str(), args.empty() ? nullptr : args.c_str(), clean.c_str(), SW_SHOWNORMAL));
    if (rc <= 32) {
        errorOut = L"Windows could not open Terminal for this folder.";
        return false;
    }
    return true;
}

bool ExecuteSearchItem(const SearchItem& item, const std::wstring& browserExe, std::wstring& errorOut) {
    if (item.kind == SearchKind::Math) {
        if (!CopyTextToClipboard(item.target)) {
            errorOut = L"Could not copy result to clipboard.";
            return false;
        }
        return true;
    }
    if (item.kind == SearchKind::WebSearch || item.kind == SearchKind::Url) {
        std::wstring url;
        if (!LooksLikeUrl(item.target, url)) {
            errorOut = L"Enter a valid HTTP or HTTPS link.";
            return false;
        }
        if (!browserExe.empty()) {
            const DWORD attrs = GetFileAttributesW(browserExe.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES) {
                errorOut = L"Selected browser app was not found: " + browserExe;
                return false;
            }
            const std::wstring param = L"\"" + url + L"\"";
            const INT_PTR rc = reinterpret_cast<INT_PTR>(ShellExecuteW(
                nullptr, L"open", browserExe.c_str(), param.c_str(), nullptr, SW_SHOWNORMAL));
            if (rc <= 32) {
                errorOut = L"Windows could not launch the selected browser.";
                return false;
            }
            return true;
        }
        const INT_PTR rc = reinterpret_cast<INT_PTR>(ShellExecuteW(
            nullptr, L"open", url.c_str(), nullptr, nullptr, SW_SHOWNORMAL));
        if (rc <= 32) {
            errorOut = L"Windows could not open the web link.";
            return false;
        }
        return true;
    }

    const INT_PTR rc = reinterpret_cast<INT_PTR>(ShellExecuteW(
        nullptr, L"open", item.target.c_str(),
        item.args.empty() ? nullptr : item.args.c_str(), nullptr, SW_SHOWNORMAL));
    if (rc <= 32) {
        errorOut = L"Windows could not open " + item.title + L".";
        return false;
    }
    return true;
}

std::vector<BrowserOption> InstalledBrowsers(const std::wstring& selectedExe, const std::wstring& selectedName) {
    std::vector<BrowserOption> list;
    list.push_back({ L"System default", L"", selectedExe.empty() });
    std::unordered_set<std::wstring> seenPaths;
    ScanStartMenuInternet(HKEY_CURRENT_USER, list, seenPaths);
    ScanStartMenuInternet(HKEY_LOCAL_MACHINE, list, seenPaths);
    AddFallbackBrowserPaths(list, seenPaths);

    const std::wstring selLow = Lower(selectedExe);
    bool matched = selectedExe.empty();
    for (auto& b : list) {
        if (!b.path.empty() && Lower(b.path) == selLow) {
            b.selected = true;
            matched = true;
        }
    }
    if (!matched) {
        list.push_back({ ResolveBrowserLabel(selectedExe, selectedName), selectedExe, true });
    }
    return list;
}

std::wstring ResolveBrowserLabel(const std::wstring& exePath, const std::wstring& storedName) {
    if (exePath.empty()) return L"Default";
    if (!storedName.empty()) return storedName;
    if (GetFileAttributesW(exePath.c_str()) != INVALID_FILE_ATTRIBUTES)
        return FriendlyExeName(exePath);
    std::wstring stem = fs::path(exePath).stem().wstring();
    return stem.empty() ? L"Custom" : stem;
}

std::wstring FormatHotkey(UINT modifiers, UINT vk) {
    std::wstring out;
    if (modifiers & MOD_CONTROL) out += L"Ctrl+";
    if (modifiers & MOD_ALT) out += L"Alt+";
    if (modifiers & MOD_SHIFT) out += L"Shift+";
    if (modifiers & MOD_WIN) out += L"Win+";

    if (vk == VK_SPACE) return out + L"Space";
    if (vk == VK_RETURN) return out + L"Enter";
    if (vk == VK_TAB) return out + L"Tab";
    if ((vk >= 'A' && vk <= 'Z') || (vk >= '0' && vk <= '9')) {
        out.push_back(static_cast<wchar_t>(vk));
        return out;
    }
    if (vk >= VK_F1 && vk <= VK_F12)
        return out + L"F" + std::to_wstring(vk - VK_F1 + 1);
    const UINT scan = MapVirtualKeyW(vk, MAPVK_VK_TO_VSC);
    wchar_t name[64]{};
    if (scan && GetKeyNameTextW(static_cast<LONG>(scan << 16), name, static_cast<int>(std::size(name))) > 0)
        return out + name;
    return out + L"Key " + std::to_wstring(vk);
}

}
