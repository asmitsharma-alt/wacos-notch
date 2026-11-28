#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace lyrics {

struct Track {
    std::wstring title;
    std::wstring artist;
    std::wstring album;
    int seconds = 0;

    bool operator==(const Track&) const = default;
};

struct Span {
    int begin;
    int end;
    std::uint32_t offset;
    std::uint32_t length;
};

struct Line {
    int milliseconds;
    std::wstring text;
    int end = 0;
    std::vector<Span> spans;
};

struct Credit {
    std::wstring sourceName;
    std::wstring sourceUrl;
    std::wstring submitterName;
    std::wstring submitterUrl;
};

enum class Timing { None, Plain, Line, Word };

struct Sheet {
    std::vector<Line> synced;
    std::vector<std::wstring> plain;
    std::optional<Credit> credit;

    bool Empty() const { return synced.empty() && plain.empty(); }
    Timing Quality() const;
};

struct Lookup {
    std::shared_ptr<const Sheet> sheet;
    std::chrono::seconds retryAfter{};
    bool cacheable = false;
};

enum class Provider { Lrclib, BetterLyrics, Unison, LrcRed, BiniLyrics, LyricsPlus, Genius };

Lookup Find(const Track& track, Provider provider = Provider::Lrclib,
            const std::wstring& setting = {});

}
