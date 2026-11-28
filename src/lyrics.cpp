#define NOMINMAX
#include "lyrics.h"
#include <windows.h>
#include <shlwapi.h>
#include <winhttp.h>
#include <xmllite.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <algorithm>
#include <cmath>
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
        ? std::wstring(value.GetString()) : std::wstring{};
}

std::wstring Decode(std::string_view body) {
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, body.data(), static_cast<int>(body.size()), nullptr, 0);
    if (!count) return {};
    std::wstring json(count, L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, body.data(), static_cast<int>(body.size()), json.data(), count))
        return {};
    return json;
}

winrt::Windows::Data::Json::JsonObject ParseJson(std::string_view body) {
    using namespace winrt::Windows::Data::Json;
    JsonObject record{nullptr};
    if (!JsonObject::TryParse(Decode(body), record)) return nullptr;
    return record;
}

std::shared_ptr<lyrics::Sheet> ParseLrc(std::wstring_view synced, std::wstring_view plain) {
    auto sheet = std::make_shared<lyrics::Sheet>();
    int offset = 0;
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
        EachLine(plain, [&](std::wstring_view line) {
            if (!line.empty() && sheet->plain.size() < 1000) sheet->plain.emplace_back(line.substr(0, 350));
        });
    }
    return sheet->Empty() ? nullptr : sheet;
}

std::shared_ptr<const lyrics::Sheet> ParseLrclib(std::string_view body) {
    auto record = ParseJson(body);
    if (!record || record.GetNamedBoolean(L"instrumental", false)) return {};
    return ParseLrc(TextField(record, L"syncedLyrics"), TextField(record, L"plainLyrics"));
}

// Providers use media-clock times and second or millisecond offsets.
std::optional<int> TtmlTime(std::wstring_view text) {
    constexpr int maxTime = 24 * 60 * 60 * 1000;
    if (text.ends_with(L"ms")) {
        auto millis = Number(text.substr(0, text.size() - 2));
        return millis && *millis <= maxTime ? millis : std::nullopt;
    }
    int minutes = 0;
    const bool isClock = text.find(L':') != text.npos;
    if (text.ends_with(L's')) {
        text.remove_suffix(1);
    } else if (isClock) {
        auto colon = text.rfind(L':');
        auto prefix = text.substr(0, colon);
        text.remove_prefix(colon + 1);
        auto first = prefix.find(L':');
        auto mins = Number(first == prefix.npos ? prefix : prefix.substr(first + 1));
        auto hours = first == prefix.npos ? std::optional<int>(0) : Number(prefix.substr(0, first));
        if (!mins || !hours || *hours > 24 || *mins > 1440 || (first != prefix.npos && *mins >= 60))
            return std::nullopt;
        minutes = *hours * 60 + *mins;
    }
    auto dot = text.find(L'.');
    auto seconds = Number(text.substr(0, dot));
    if (!seconds || *seconds > maxTime / 1000 || (isClock && *seconds >= 60)) return std::nullopt;
    int millis = 0;
    if (dot != text.npos) {
        auto fraction = text.substr(dot + 1);
        if (fraction.empty() || fraction.find_first_not_of(L"0123456789") != fraction.npos) return std::nullopt;
        int place = 100;
        for (auto digit : fraction.substr(0, 3)) {
            millis += (digit - L'0') * place;
            place /= 10;
        }
    }
    int result = (minutes * 60 + *seconds) * 1000 + millis;
    return result <= maxTime ? std::optional<int>(result) : std::nullopt;
}

std::wstring XmlAttribute(IXmlReader* reader, const wchar_t* name, const wchar_t* ns = L"") {
    if (reader->MoveToAttributeByName(name, ns) != S_OK) return {};
    const wchar_t* value = nullptr;
    UINT length = 0;
    std::wstring result;
    if (SUCCEEDED(reader->GetValue(&value, &length)) && length) result.assign(value, length);
    reader->MoveToElement();
    return result;
}

bool ParseTtml(const std::wstring& xml, lyrics::Sheet& sheet) {
    int bytes = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, xml.data(),
                                    static_cast<int>(xml.size()), nullptr, 0, nullptr, nullptr);
    if (!bytes || xml.find(L'\0') != xml.npos) return false;
    std::string utf8(bytes, '\0');
    if (!WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, xml.data(), static_cast<int>(xml.size()),
                             utf8.data(), bytes, nullptr, nullptr)) return false;
    winrt::com_ptr<IStream> stream;
    stream.attach(SHCreateMemStream(reinterpret_cast<const BYTE*>(utf8.data()), bytes));
    winrt::com_ptr<IXmlReader> reader;
    if (!stream || FAILED(CreateXmlReader(__uuidof(IXmlReader), reader.put_void(), nullptr)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)) ||
        FAILED(reader->SetProperty(XmlReaderProperty_MaxElementDepth, 32)) ||
        FAILED(reader->SetInput(stream.get()))) return false;

    constexpr std::wstring_view ttml = L"http://www.w3.org/ns/ttml";
    lyrics::Line line{};
    lyrics::Span span{};
    UINT paragraphDepth = 0, spanDepth = 0, skippedDepth = 0, bodyDepth = 0;
    XmlNodeType type{};
    HRESULT status;
    while ((status = reader->Read(&type)) == S_OK) {
        UINT depth = 0;
        if (FAILED(reader->GetDepth(&depth))) return false;
        // XmlLite reports an end element one level below its opening element.
        if (type == XmlNodeType_EndElement) --depth;
        if (skippedDepth) {
            if (type == XmlNodeType_EndElement && depth == skippedDepth) skippedDepth = 0;
            continue;
        }
        if (type == XmlNodeType_Element && !reader->IsEmptyElement()) {
            const wchar_t* local = nullptr;
            const wchar_t* ns = nullptr;
            if (FAILED(reader->GetLocalName(&local, nullptr)) ||
                FAILED(reader->GetNamespaceUri(&ns, nullptr)) || ns != ttml) continue;
            std::wstring_view name(local);
            if (name == L"body" && depth == 1) bodyDepth = depth;
            if (!bodyDepth) continue;
            if (name == L"p" && !paragraphDepth) {
                auto begin = TtmlTime(XmlAttribute(reader.get(), L"begin"));
                auto end = TtmlTime(XmlAttribute(reader.get(), L"end"));
                if (!begin || !end || *end <= *begin) continue;
                line = { *begin, {}, *end };
                paragraphDepth = depth;
            } else if (name == L"span" && paragraphDepth) {
                auto role = XmlAttribute(reader.get(), L"role", L"http://www.w3.org/ns/ttml#metadata");
                if (role == L"x-bg" || role == L"x-translation" || role == L"x-roman") {
                    skippedDepth = depth;
                    continue;
                }
                if (spanDepth) continue;
                auto begin = TtmlTime(XmlAttribute(reader.get(), L"begin"));
                auto end = TtmlTime(XmlAttribute(reader.get(), L"end"));
                if (begin && end && *begin >= line.milliseconds && *end <= line.end && *end > *begin) {
                    span = { *begin, *end, static_cast<std::uint32_t>(line.text.size()), 0 };
                    spanDepth = depth;
                }
            }
        } else if (type == XmlNodeType_EndElement) {
            if (spanDepth && depth == spanDepth) {
                span.length = static_cast<std::uint32_t>(line.text.size()) - span.offset;
                while (span.length && line.text[span.offset + span.length - 1] == L' ') --span.length;
                while (span.length && line.text[span.offset] == L' ') { ++span.offset; --span.length; }
                if (span.length) line.spans.push_back(span);
                spanDepth = 0;
            }
            if (paragraphDepth && depth == paragraphDepth) {
                if (!line.text.empty() && line.text.back() == L' ') line.text.pop_back();
                if (!line.text.empty()) {
                    if (sheet.synced.size() >= 1000) return false;
                    sheet.synced.push_back(std::move(line));
                }
                paragraphDepth = 0;
            }
            if (depth == bodyDepth) bodyDepth = 0;
        } else if (paragraphDepth && (type == XmlNodeType_Text || type == XmlNodeType_CDATA ||
                                      type == XmlNodeType_Whitespace)) {
            const wchar_t* text = nullptr;
            UINT length = 0;
            if (FAILED(reader->GetValue(&text, &length))) return false;
            for (auto ch : std::wstring_view(text, length)) {
                if (ch == L' ' || ch == L'\r' || ch == L'\n' || ch == L'\t') {
                    if (line.text.empty() || line.text.back() == L' ') continue;
                    ch = L' ';
                }
                if (line.text.size() >= 1024) return false;
                line.text += ch;
            }
        }
    }
    if (status != S_FALSE || sheet.synced.empty()) return false;
    std::stable_sort(sheet.synced.begin(), sheet.synced.end(),
                     [](const auto& a, const auto& b) { return a.milliseconds < b.milliseconds; });
    return true;
}

std::shared_ptr<lyrics::Sheet> TtmlSheet(const std::wstring& xml, lyrics::Credit credit) {
    if (xml.empty()) return {};
    auto sheet = std::make_shared<lyrics::Sheet>();
    if (!ParseTtml(xml, *sheet)) return {};
    sheet->credit = std::move(credit);
    return sheet;
}

std::shared_ptr<const lyrics::Sheet> ParseUnison(std::string_view body) {
    using namespace winrt::Windows::Data::Json;
    auto record = ParseJson(body);
    if (!record || !record.GetNamedBoolean(L"success", false)) return {};
    auto data = record.GetNamedObject(L"data", nullptr);
    if (!data) return {};
    auto submitter = data.GetNamedObject(L"submitter", nullptr);
    if (!submitter) return {};
    auto video = TextField(data, L"videoId");
    auto key = TextField(submitter, L"keyId");
    auto name = TextField(submitter, L"displayName");
    if (video.size() != 11 ||
        video.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789_-") != video.npos ||
        key.size() != 64 || key.find_first_not_of(L"0123456789abcdefABCDEF") != key.npos ||
        name.empty() || name.size() > 120 || name.find(L'\0') != name.npos) return {};
    lyrics::Credit credit{ L"Lyrics from Unison", L"https://unison.betterlyrics.org/song/" + video,
                           std::move(name), L"https://unison.betterlyrics.org/curator/" + key };
    const auto format = TextField(data, L"format");
    const auto content = TextField(data, L"lyrics");
    if (format == L"ttml") return TtmlSheet(content, std::move(credit));
    std::shared_ptr<lyrics::Sheet> sheet;
    if (format == L"lrc") sheet = ParseLrc(content, {});
    else if (format == L"plain") sheet = ParseLrc({}, content);
    if (sheet) sheet->credit = std::move(credit);
    return sheet;
}

using Parser = std::shared_ptr<const lyrics::Sheet> (*)(std::string_view);

struct Response {
    std::string body;
    std::chrono::seconds retryAfter{};
    bool cacheable = false;
};

Response Fetch(const wchar_t* host, const std::wstring& path, int receiveTimeout,
               const std::wstring& contact = {}) {
    using namespace std::chrono_literals;
    std::wstring agent = L"WacOS Notch v1.2.4 (https://github.com/asmitsharma-alt/wacos-notch";
    if (!contact.empty()) agent += L"; " + contact;
    agent += L")";
    HttpHandle session{WinHttpOpen(agent.c_str(),
                                   WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)};
    if (!session || !WinHttpSetTimeouts(session, 2000, 2500, 2500, receiveTimeout)) return {};
    HttpHandle connection{WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0)};
    if (!connection) return {};
    const wchar_t* accepted[] = { L"application/json", L"application/ttml+xml", L"application/xml", nullptr };
    HttpHandle request{WinHttpOpenRequest(connection, L"GET", path.c_str(), nullptr, nullptr, accepted,
                                          WINHTTP_FLAG_SECURE | WINHTTP_FLAG_ESCAPE_DISABLE)};
    if (!request) return {};
    DWORD disabled = WINHTTP_DISABLE_REDIRECTS | WINHTTP_DISABLE_COOKIES | WINHTTP_DISABLE_AUTHENTICATION;
    if (!WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disabled, sizeof(disabled)) ||
        !WinHttpSendRequest(request, nullptr, 0, nullptr, 0, 0, 0) || !WinHttpReceiveResponse(request, nullptr)) return {};
    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr))
        return {};
    if (status == 404 || status == 401 || status == 403) return { {}, 0s, true };
    if (status == 429) {
        DWORD seconds = 0;
        size = sizeof(seconds);
        if (WinHttpQueryHeaders(request, WINHTTP_QUERY_RETRY_AFTER | WINHTTP_QUERY_FLAG_NUMBER,
                                nullptr, &seconds, &size, nullptr)) return { {}, std::chrono::seconds(seconds), false };
        return { {}, 60s, false };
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
    return { std::move(body), 0s, true };
}

lyrics::Lookup Request(const wchar_t* host, const std::wstring& path, Parser parse, int receiveTimeout = 1800) {
    auto response = Fetch(host, path, receiveTimeout);
    auto sheet = response.body.empty() ? nullptr : parse(response.body);
    return { std::move(sheet), response.retryAfter, response.cacheable };
}

std::shared_ptr<const lyrics::Sheet> ParseBetterLyrics(std::string_view body) {
    auto json = ParseJson(body);
    return json ? TtmlSheet(TextField(json, L"ttml"),
                            { L"Better Lyrics", L"https://betterlyrics.org/" }) : nullptr;
}

using winrt::Windows::Data::Json::JsonObject;
using winrt::Windows::Data::Json::JsonValueType;

JsonObject FirstObject(const JsonObject& json, const wchar_t* name) {
    auto array = json ? json.GetNamedArray(name, nullptr) : nullptr;
    if (!array || !array.Size() || array.GetAt(0).ValueType() != JsonValueType::Object) return nullptr;
    return array.GetObjectAt(0);
}

int Milliseconds(const JsonObject& object, const wchar_t* field) {
    auto value = object.GetNamedValue(field, nullptr);
    if (!value || value.ValueType() != JsonValueType::Number) return -1;
    const double number = value.GetNumber();
    return std::isfinite(number) && number >= 0 && number <= 86400000 ? static_cast<int>(number) : -1;
}

std::shared_ptr<const lyrics::Sheet> ParseLyricsPlus(std::string_view body) {
    auto json = ParseJson(body);
    if (!json) return {};
    auto source = json.GetNamedValue(L"data", nullptr);
    auto rows = json.GetNamedArray(L"lyrics", nullptr);
    if (!rows && source) {
        if (source.ValueType() == JsonValueType::Array) rows = source.GetArray();
        else if (source.ValueType() == JsonValueType::Object) rows = source.GetObject().GetNamedArray(L"lyrics", nullptr);
    }
    if (!rows || rows.Size() > 1000) return {};
    const auto type = TextField(json, L"type");
    auto sheet = std::make_shared<lyrics::Sheet>();
    for (const auto& row : rows) {
        if (row.ValueType() != JsonValueType::Object) continue;
        auto record = row.GetObject();
        int start = Milliseconds(record, L"time");
        if (start < 0 || type == L"Static" || type == L"static") {
            auto text = TextField(record, L"text");
            if (!text.empty()) sheet->plain.emplace_back(text.substr(0, 350));
            continue;
        }
        int end = Milliseconds(record, L"endTime");
        int duration = Milliseconds(record, L"duration");
        if (end <= start && duration > 0) end = start + duration;
        lyrics::Line line{ start, {}, end > start ? end : 0 };
        auto words = record.GetNamedArray(L"syllabus", nullptr);
        if (!words) words = record.GetNamedArray(L"words", nullptr);
        if (words && words.Size() <= 350 && type != L"Line" && type != L"line") {
            for (const auto& word : words) {
                if (word.ValueType() != JsonValueType::Object) continue;
                auto item = word.GetObject();
                if (item.GetNamedBoolean(L"isBackground", false)) continue;
                auto text = TextField(item, L"text");
                if (text.empty() || line.text.size() + text.size() > 1024 || text.find(L'\0') != text.npos) continue;
                int begin = Milliseconds(item, L"time");
                int length = Milliseconds(item, L"duration");
                if (begin >= start && length > 0 && (!line.end || begin + length <= line.end + 30) && !Trim(text).empty())
                    line.spans.push_back({ begin, begin + length, static_cast<uint32_t>(line.text.size()),
                                           static_cast<uint32_t>(text.size()) });
                line.text += text;
            }
        }
        if (line.text.empty() || line.spans.empty()) line.text = TextField(record, L"text").substr(0, 350);
        if (!line.text.empty()) sheet->synced.push_back(std::move(line));
    }
    if (sheet->Empty()) return {};
    if (!sheet->synced.empty()) sheet->plain.clear();
    std::stable_sort(sheet->synced.begin(), sheet->synced.end(),
                     [](const auto& a, const auto& b) { return a.milliseconds < b.milliseconds; });
    sheet->credit = lyrics::Credit{ L"LyricsPlus", L"https://github.com/ibratabian17/LyricsPlus" };
    return sheet;
}

std::shared_ptr<const lyrics::Sheet> ParseGenius(std::string_view body) {
    auto json = ParseJson(body);
    if (!json) return {};
    auto sheet = std::make_shared<lyrics::Sheet>();
    EachLine(TextField(json, L"lyrics"), [&](std::wstring_view line) {
        if (!line.empty() && !line.starts_with(L'[') && sheet->plain.size() < 1000)
            sheet->plain.emplace_back(line.substr(0, 350));
    });
    if (sheet->Empty()) return {};
    sheet->credit = lyrics::Credit{ L"Genius", L"https://genius.com/" };
    return sheet;
}

bool ValidContact(const std::wstring& contact) {
    auto at = contact.find(L'@');
    return contact.size() <= 254 && at != contact.npos && at > 0 && contact.find(L'.', at) != contact.npos &&
        contact.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789@._+-") == contact.npos;
}

bool Isrc(const std::wstring& id) {
    return id.size() == 12 && id.find_first_not_of(L"ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789") == id.npos;
}

lyrics::Lookup FetchLrcRed(const std::wstring& path, const std::wstring& contact,
                           const std::wstring& sourceUrl, bool throughBini = false) {
    auto r = Fetch(L"lrc.red", path, 1700, contact);
    auto sheet = TtmlSheet(Decode(r.body), { throughBini ? L"BiniLyrics · lrc.red" : L"lrc.red", sourceUrl });
    return { std::move(sheet), r.retryAfter, r.cacheable };
}

lyrics::Lookup FindLrcRed(const std::wstring& query, const std::wstring& contact, int duration) {
    if (!ValidContact(contact)) return { nullptr, {}, true };
    auto r = Fetch(L"lrc.red", L"/match.json?" + query, 1700, contact);
    auto hit = FirstObject(ParseJson(r.body), L"hits");
    if (!hit) return { nullptr, r.retryAfter, r.cacheable };
    const auto id = TextField(hit, L"isrc");
    const auto seconds = hit.GetNamedNumber(L"duration", 0);
    if (!Isrc(id) || (duration > 0 && seconds > 0 && std::abs(duration - seconds) > 3))
        return { nullptr, {}, true };
    return FetchLrcRed(L"/s/" + id + L".ttml", contact, L"https://lrc.red/s/" + id);
}

lyrics::Lookup FindBini(const std::wstring& query, const std::wstring& contact) {
    auto r = Fetch(L"lyrics-api.binimum.org", L"/?" + query, 1700);
    auto result = FirstObject(ParseJson(r.body), L"results");
    if (!result) return { nullptr, r.retryAfter, r.cacheable };
    auto url = TextField(result, L"lyricsUrl");
    constexpr std::wstring_view lrcPrefix = L"https://lrc.red/s/";
    if (url.starts_with(lrcPrefix) && url.ends_with(L".ttml") && ValidContact(contact)) {
        const auto id = url.substr(lrcPrefix.size(), url.size() - lrcPrefix.size() - 5);
        if (Isrc(id)) return FetchLrcRed(L"/s/" + id + L".ttml", contact, L"https://lrc.red/s/" + id, true);
    }
    // The lookup may return a URL. Only retrieve lyrics from the provider's known HTTPS hosts.
    for (const auto* host : { L"lyrics-api.binimum.org", L"lyrics.binimum.org" }) {
        const std::wstring prefix = std::wstring(L"https://") + host + L"/";
        if (!url.starts_with(prefix) || url.size() > 512 || url.find_first_of(L"\\\r\n\t ") != url.npos) continue;
        auto file = Fetch(host, url.substr(prefix.size() - 1), 1700);
        auto sheet = TtmlSheet(Decode(file.body), { L"BiniLyrics", L"https://lyrics.binimum.org/" });
        return { std::move(sheet), file.retryAfter, file.cacheable };
    }
    return { nullptr, {}, true };
}

}

lyrics::Lookup lyrics::Find(const Track& track, Provider provider, const std::wstring& contact) {
    if (track.title.empty() || track.artist.empty() || track.title.size() > 180 ||
        track.artist.size() > 180 || track.album.size() > 180) return { nullptr, {}, true };
    const auto title = Encode(track.title);
    const auto artist = Encode(track.artist);
    if (title.empty() || artist.empty()) return { nullptr, {}, true };
    const auto album = Encode(track.album);
    const auto duration = track.seconds > 0 && track.seconds <= 3600 ? std::to_wstring(track.seconds) : L"";
    auto extras = [&](const wchar_t* albumKey, const wchar_t* durationKey) {
        std::wstring result;
        if (!album.empty()) result += albumKey + album;
        if (!duration.empty()) result += durationKey + duration;
        return result;
    };
    const auto songArtist = title + L"&artist=" + artist;
    try {
        switch (provider) {
        case Provider::Lrclib:
            return Request(L"lrclib.net", L"/api/get?track_name=" + title + L"&artist_name=" + artist +
                           extras(L"&album_name=", L"&duration="), ParseLrclib, 2200);
        case Provider::BetterLyrics:
            return Request(L"api.betterlyrics.org", L"/getLyrics?s=" + title + L"&a=" + artist +
                           extras(L"&al=", L"&d="), ParseBetterLyrics);
        case Provider::Unison:
            return Request(L"unison.betterlyrics.org", L"/lyrics?song=" + songArtist +
                           extras(L"&album=", L"&duration="), ParseUnison);
        case Provider::LrcRed:
            return FindLrcRed(L"track=" + songArtist + extras(L"&album=", L"&duration="), contact, track.seconds);
        case Provider::BiniLyrics:
            return FindBini(L"track=" + songArtist + extras(L"&album=", L"&duration="), contact);
        case Provider::LyricsPlus: {
            const auto path = L"/v2/lyrics/get?title=" + songArtist + extras(L"&album=", L"&duration=");
            return Request(L"lyricsplus.prjktla.my.id", path, ParseLyricsPlus);
        }
        case Provider::Genius:
            return Request(L"fetch-genius.samidy.workers.dev", L"/?title=" + songArtist, ParseGenius);
        }
    } catch (const winrt::hresult_error&) {}
    return {};
}

lyrics::Timing lyrics::Sheet::Quality() const {
    if (std::any_of(synced.begin(), synced.end(), [](const auto& line) { return !line.spans.empty(); }))
        return Timing::Word;
    if (!synced.empty()) return Timing::Line;
    return plain.empty() ? Timing::None : Timing::Plain;
}
