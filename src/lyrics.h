#pragma once

#include <chrono>
#include <memory>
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

struct Line {
    int milliseconds;
    std::wstring text;
};

struct Sheet {
    std::vector<Line> synced;
    std::vector<std::wstring> plain;

    bool Empty() const { return synced.empty() && plain.empty(); }
};

struct Lookup {
    std::shared_ptr<const Sheet> sheet;
    std::chrono::seconds retryAfter{};
    bool cacheable = false;
};

Lookup Find(const Track& track);

}
