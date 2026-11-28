#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace quick {
enum class Action {
    Home, Timer, Clipboard, Shelf, System, Wifi, Bluetooth, Hotspot, Sound, Display,
    Search, Notch, Previous, Play, Next, Lyrics, Count
};

struct ButtonLayout {
    static constexpr std::size_t MaxHeader = 6;
    std::vector<Action> header;
    std::vector<Action> controls;

    static ButtonLayout Defaults() {
        using A = Action;
        return {{ A::Home, A::Timer, A::Clipboard, A::Shelf, A::System },
                { A::Wifi, A::Bluetooth, A::Hotspot, A::Sound, A::Display, A::Search, A::Notch,
                  A::Previous, A::Play, A::Next, A::Lyrics }};
    }

    static constexpr std::array<std::wstring_view, static_cast<std::size_t>(Action::Count)> Keys{
        L"home", L"timer", L"clipboard", L"shelf", L"system", L"wifi", L"bluetooth", L"hotspot", L"sound",
        L"display", L"search", L"notch", L"previous", L"play", L"next", L"lyrics"
    };

    static ButtonLayout Load(std::wstring_view setting) {
        const auto divider = setting.find(L'|');
        if (divider == setting.npos) return Defaults();
        ButtonLayout layout;
        std::array<bool, Keys.size()> used{};
        auto read = [&](std::wstring_view value, auto& list) {
            while (!value.empty()) {
                const auto comma = value.find(L',');
                auto key = value.substr(0, comma);
                auto found = std::find(Keys.begin(), Keys.end(), key);
                if (found != Keys.end()) {
                    auto index = static_cast<std::size_t>(found - Keys.begin());
                    if (!used[index]) {
                        list.push_back(static_cast<Action>(index));
                        used[index] = true;
                    }
                }
                if (comma == value.npos) break;
                value.remove_prefix(comma + 1);
            }
        };
        read(setting.substr(0, divider), layout.header);
        read(setting.substr(divider + 1), layout.controls);
        if (layout.header.size() > MaxHeader) {
            layout.controls.insert(layout.controls.begin(), layout.header.begin() + MaxHeader, layout.header.end());
            layout.header.resize(MaxHeader);
        }
        for (std::size_t i = 0; i < used.size(); ++i)
            if (!used[i]) layout.controls.push_back(static_cast<Action>(i));
        return layout;
    }

    std::wstring Save() const {
        std::wstring value;
        auto append = [&](const auto& list) {
            for (std::size_t i = 0; i < list.size(); ++i) {
                if (i) value += L',';
                value += Keys[static_cast<std::size_t>(list[i])];
            }
        };
        append(header);
        value += L'|';
        append(controls);
        return value;
    }

    // The index is a gap between items, including the gap after the last item.
    bool Move(Action action, bool toHeader, std::size_t index) {
        auto& target = toHeader ? header : controls;
        auto& other = toHeader ? controls : header;
        auto it = std::find(target.begin(), target.end(), action);
        if (index > target.size()) return false;
        if (it != target.end()) {
            const auto from = static_cast<std::size_t>(it - target.begin());
            if (index == from || index == from + 1) return false;
            target.erase(it);
            if (index > from) --index;
        } else {
            if (toHeader && target.size() >= MaxHeader) return false;
            auto from = std::find(other.begin(), other.end(), action);
            if (from == other.end()) return false;
            other.erase(from);
        }
        target.insert(target.begin() + index, action);
        return true;
    }
};
}
