#define NOMINMAX
#include "lyrics.h"
#include <windows.h>
#include <winhttp.h>
#include <winrt/Windows.Data.Json.h>
#include <algorithm>
#include <optional>
#include <string_view>

namespace {

struct HttpHandle {
    HINTERNET value;
    ~HttpHandle() { if (value) WinHttpCloseHandle(value); }
    operator HINTERNET() const { return value; }
};

std::wstring Encode(std::wstring_view text) {
    if (text.empty()) return {};
    int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                                    static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (!count) return {};
    std::string utf8(count, '\0');
    WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(),
                        static_cast<int>(text.size()), utf8.data(), count, nullptr, nullptr);
    constexpr wchar_t hex[] = L"0123456789ABCDEF";
    std::wstring encoded;
    for (unsigned char ch : utf8) {
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') ||
            ch == '-' || ch == '_' || ch == '.' || ch == '~') encoded += ch;
        else {
            encoded += L'%';
            encoded += hex[ch >> 4];
            encoded += hex[ch & 15];
        }
    }
    return encoded;
}

std::optional<int> Number(std::wstring_view text) {
    if (text.empty() || text.size() > 8) return std::nullopt;
    int value = 0;
    for (wchar_t ch : text) {
        if (ch < L'0' || ch > L'9') return std::nullopt;
        value = value * 10 + ch - L'0';
    }
    return value;
}

std::optional<int> Timestamp(std::wstring_view tag) {
    auto colon = tag.find(L':');
    if (colon == tag.npos || colon > 3) return std::nullopt;
    auto minutes = Number(tag.substr(0, colon));
    auto secondsText = tag.substr(colon + 1);
    auto dot = secondsText.find_first_of(L".:");
    auto seconds = Number(secondsText.substr(0, dot));
    if (!minutes || !seconds || *seconds >= 60) return std::nullopt;
    auto fraction = dot == tag.npos ? std::wstring_view{} : secondsText.substr(dot + 1, 3);
    auto millisecond = fraction.empty() ? std::optional<int>(0) : Number(fraction);
    if (!millisecond) return std::nullopt;
    if (fraction.size() == 1) *millisecond *= 100;
    if (fraction.size() == 2) *millisecond *= 10;
    return (*minutes * 60 + *seconds) * 1000 + *millisecond;
}

std::wstring_view Trim(std::wstring_view line) {
    auto start = line.find_first_not_of(L" \t\r\uFEFF");
    if (start == line.npos) return {};
    return line.substr(start, line.find_last_not_of(L" \t\r") - start + 1);
}

template<class Callback>
void EachLine(std::wstring_view text, Callback process) {
    while (!text.empty()) {
        auto end = text.find(L'\n');
        process(Trim(text.substr(0, end)));
        if (end == text.npos) return;
        text.remove_prefix(end + 1);
    }
}

std::wstring TextField(const winrt::Windows::Data::Json::JsonObject& record, const wchar_t* name) {
    using namespace winrt::Windows::Data::Json;
    auto value = record.GetNamedValue(name, nullptr);
    return value && value.ValueType() == JsonValueType::String
        ? std::wstring(value.GetString().c_str()) : std::wstring{};
}

std::shared_ptr<const lyrics::Sheet> Parse(std::string_view body) {
    using namespace winrt::Windows::Data::Json;
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, body.data(), static_cast<int>(body.size()), nullptr, 0);
    if (!count) return {};
    std::wstring json(count, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, body.data(), static_cast<int>(body.size()), json.data(), count))
        return {};
    JsonObject record{nullptr};
    if (!JsonObject::TryParse(json, record)) return {};
    auto instrumental = record.GetNamedValue(L"instrumental", nullptr);
    if (instrumental && instrumental.ValueType() == JsonValueType::Boolean && instrumental.GetBoolean()) return {};

    auto sheet = std::make_shared<lyrics::Sheet>();
    int offset = 0;
    auto synced = TextField(record, L"syncedLyrics");
    EachLine(synced, [&](std::wstring_view line) {
        if (line.starts_with(L"[offset:") && line.ends_with(L']')) {
            auto value = line.substr(8, line.size() - 9);
            bool negative = value.starts_with(L'-');
            if (negative || value.starts_with(L'+')) value.remove_prefix(1);
            if (auto number = Number(value)) offset = *number * (negative ? -1 : 1);
            return;
        }
        std::vector<int> times;
        while (line.starts_with(L'[') && times.size() < 16) {
            auto close = line.find(L']');
            if (close == line.npos) break;
            auto time = Timestamp(line.substr(1, close - 1));
            if (!time) break;
            times.push_back(*time);
            line.remove_prefix(close + 1);
        }
        for (int time : times) {
            if (sheet->synced.size() >= 1000) break;
            sheet->synced.push_back({ time, std::wstring(Trim(line).substr(0, 350)) });
        }
    });
    if (std::any_of(sheet->synced.begin(), sheet->synced.end(), [](const auto& line) { return !line.text.empty(); })) {
        for (auto& line : sheet->synced) line.milliseconds = std::max(0, line.milliseconds - offset);
        std::stable_sort(sheet->synced.begin(), sheet->synced.end(),
                         [](const auto& a, const auto& b) { return a.milliseconds < b.milliseconds; });
    } else {
        sheet->synced.clear();
        auto plain = TextField(record, L"plainLyrics");
        EachLine(plain, [&](std::wstring_view line) {
            if (!line.empty() && sheet->plain.size() < 1000) sheet->plain.emplace_back(line.substr(0, 350));
        });
    }
    return sheet->Empty() ? nullptr : sheet;
}

}

lyrics::Lookup lyrics::Find(const Track& track) {
    using namespace std::chrono_literals;
    if (track.title.empty() || track.artist.empty() || track.title.size() > 180 ||
        track.artist.size() > 180 || track.album.size() > 180) return { nullptr, 0s, true };
    auto title = Encode(track.title);
    auto artist = Encode(track.artist);
    if (title.empty() || artist.empty()) return { nullptr, 0s, true };
    auto path = L"/api/get?track_name=" + title + L"&artist_name=" + artist;
    if (!track.album.empty()) path += L"&album_name=" + Encode(track.album);
    if (track.seconds > 0 && track.seconds <= 3600) path += L"&duration=" + std::to_wstring(track.seconds);

    HttpHandle session{WinHttpOpen(L"WacOS Notch v1.2.4 (https://github.com/asmitsharma-alt/wacos-notch)",
                                   WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
    if (!session || !WinHttpSetTimeouts(session, 2000, 2500, 2500, 3000)) return {};
    HttpHandle connection{WinHttpConnect(session, L"lrclib.net", INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection) return {};
    const wchar_t* accepted[] = { L"application/json", nullptr };
    HttpHandle request{WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr, nullptr, accepted,
                                          WINHTTP_FLAG_SECURE | WINHTTP_FLAG_ESCAPE_DISABLE)};
    if (!request) return {};
    DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSendRequest(request, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request, nullptr)) return {};
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr))
        return {};
    if (status == 404) return { nullptr, 0s, true };
    if (status == 429) {
        DWORD seconds = 0;
        size = sizeof(seconds);
        if (WinHttpQueryHeaders(request, WINHTTP_QUERY_RETRY_AFTER | WINHTTP_QUERY_FLAG_NUMBER,
                                nullptr, &seconds, &size, nullptr)) return { nullptr, std::chrono::seconds(seconds), false };
        return { nullptr, 60s, false };
    }
    if (status != 200) return {};

    constexpr size_t maxBody = 512 * 1024;
    std::string body;
    char buffer[4096];
    auto deadline = std::chrono::steady_clock::now() + 4s;
    for (;;) {
        DWORD bytes = 0;
        if (std::chrono::steady_clock::now() >= deadline ||
            !WinHttpReadData(request, buffer, sizeof(buffer), &bytes) || body.size() + bytes > maxBody) return {};
        if (!bytes) break;
        body.append(buffer, bytes);
    }
    try { return { Parse(body), 0s, true }; }
    catch (const winrt::hresult_error&) { return {}; }
}
