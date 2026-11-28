#pragma once

#include <d2d1.h>
#include <algorithm>
#include <charconv>
#include <map>
#include <string_view>
#include <utility>

namespace vector_icons {

inline constexpr std::string_view Home = "M 3 11 L 12 3 L 21 11 M 5 9 L 5 21 L 10 21 L 10 15 L 14 15 L 14 21 L 19 21 L 19 9";
inline constexpr std::string_view Timer = "M 20 13 Q 20 21 12 21 Q 4 21 4 13 Q 4 5 12 5 Q 20 5 20 13 Z M 9 2 L 15 2 M 12 8 L 12 13 L 16 15";
inline constexpr std::string_view Clipboard = "M 8 5 L 5 5 L 5 21 L 19 21 L 19 5 L 16 5 M 8 3 L 16 3 L 16 7 L 8 7 Z M 8 12 L 16 12 M 8 16 L 14 16";
inline constexpr std::string_view Copy = "M 8 8 L 21 8 L 21 21 L 8 21 Z M 4 16 L 3 16 L 3 3 L 16 3 L 16 4";
inline constexpr std::string_view Check = "M 4 12 L 9 17 L 20 6";
inline constexpr std::string_view Close = "M 6 6 L 18 18 M 18 6 L 6 18";
inline constexpr std::string_view Shelf = "M 3 14 L 6 6 L 18 6 L 21 14 L 21 20 L 3 20 Z M 3 14 L 8 14 L 10 17 L 14 17 L 16 14 L 21 14";
inline constexpr std::string_view File = "M 6 3 L 14 3 L 19 8 L 19 21 L 6 21 Z M 14 3 L 14 8 L 19 8";
inline constexpr std::string_view Folder = "M 3 6 L 10 6 L 12 8.5 L 21 8.5 L 21 19 L 3 19 Z";
inline constexpr std::string_view System = "M 3 4 L 21 4 L 21 20 L 3 20 Z M 6 13 L 9 13 L 11 8 L 14 16 L 16 12 L 18 12";
inline constexpr std::string_view QuickSliders = "M 4 7 L 20 7 M 4 17 L 20 17 M 9 4 L 9 10 M 15 14 L 15 20";
inline constexpr std::string_view Gear =
    "M 12 8.5 Q 15.5 8.5 15.5 12 Q 15.5 15.5 12 15.5 Q 8.5 15.5 8.5 12 Q 8.5 8.5 12 8.5 Z "
    "M 12 2.5 L 12 5 M 12 19 L 12 21.5 M 2.5 12 L 5 12 M 19 12 L 21.5 12 "
    "M 5.3 5.3 L 7.1 7.1 M 16.9 16.9 L 18.7 18.7 M 18.7 5.3 L 16.9 7.1 M 7.1 16.9 L 5.3 18.7 "
    "M 12 5 Q 19 5 19 12 Q 19 19 12 19 Q 5 19 5 12 Q 5 5 12 5 Z";
inline constexpr std::string_view Play = "M 7 4 L 20 12 L 7 20 Z";
inline constexpr std::string_view Pause = "M 7 4.5 L 10.5 4.5 L 10.5 19.5 L 7 19.5 Z M 13.5 4.5 L 17 4.5 L 17 19.5 L 13.5 19.5 Z";
inline constexpr std::string_view Previous = "M 5 5 L 5 19 M 19 5 L 8 12 L 19 19 Z";
inline constexpr std::string_view Next = "M 19 5 L 19 19 M 5 5 L 16 12 L 5 19 Z";
inline constexpr std::string_view Shuffle =
    "M 16 4 L 21 4 L 21 9 M 4 19 L 9 19 L 15 9 L 21 4 "
    "M 4 5 L 9 5 L 11 8 M 14 15 L 16 19 L 21 19 M 18 16 L 21 19 L 18 22";
inline constexpr std::string_view Display = "M 3 4 L 21 4 L 21 17 L 3 17 Z M 12 17 L 12 21 M 7 21 L 17 21";
inline constexpr std::string_view Info = "M 12 3 Q 21 3 21 12 Q 21 21 12 21 Q 3 21 3 12 Q 3 3 12 3 Z M 12 11 L 12 16 M 12 7.8 L 12 8.1";
inline constexpr std::string_view Globe = "M 21 12 Q 21 21 12 21 Q 3 21 3 12 Q 3 3 12 3 Q 21 3 21 12 Z M 3 12 L 21 12 M 12 3 Q 4 12 12 21 Q 20 12 12 3";
inline constexpr std::string_view Calc = "M 5 3 L 19 3 L 19 21 L 5 21 Z M 8 7 L 16 7 M 8 12 L 10 12 M 14 12 L 16 12 M 8 16 L 10 16 M 14 16 L 16 16";
inline constexpr std::string_view AppWindow = "M 4 5 L 20 5 L 20 19 L 4 19 Z M 4 9 L 20 9";
inline constexpr std::string_view Sound = "M 3 9 L 7 9 L 12 5 L 12 19 L 7 15 L 3 15 Z M 16 8 Q 20 12 16 16 M 19 5 Q 25 12 19 19";
inline constexpr std::string_view SoundLow = "M 3 9 L 7 9 L 12 5 L 12 19 L 7 15 L 3 15 Z M 16 9 Q 19 12 16 15";
inline constexpr std::string_view Mute = "M 3 9 L 7 9 L 12 5 L 12 19 L 7 15 L 3 15 Z M 16 9 L 22 15 M 22 9 L 16 15";
inline constexpr std::string_view CapsLock = "M 12 4 L 4 12 L 9 12 L 9 18 L 15 18 L 15 12 L 20 12 Z M 9 21 L 15 21";
inline constexpr std::string_view Bolt = "M 13 2 L 5 13 L 12 13 L 11 22 L 19 11 L 12 11 Z";
inline constexpr std::string_view Battery = "M 3 7 L 19 7 L 19 17 L 3 17 Z M 19 10 L 21 10 L 21 14 L 19 14 M 6 10 L 13 10 L 13 14 L 6 14 Z";
inline constexpr std::string_view Download = "M 12 4 L 12 15 M 7 11 L 12 16 L 17 11 M 5 20 L 19 20";
inline constexpr std::string_view MusicNote =
    "M 9 18 Q 9 21 6.5 21 Q 4 21 4 18.5 Q 4 16 6.5 16 Q 8 16 9 17 L 9 6 L 19 4 L 19 16 "
    "Q 19 19 16.5 19 Q 14 19 14 16.5 Q 14 14 16.5 14 Q 18 14 19 15";
inline constexpr std::string_view Transparency =
    "M 14 9 Q 14 14 9 14 Q 4 14 4 9 Q 4 4 9 4 Q 14 4 14 9 Z "
    "M 20 15 Q 20 20 15 20 Q 10 20 10 15 Q 10 10 15 10 Q 20 10 20 15 Z";
inline constexpr std::string_view PassThrough =
    "M 5 3 L 5 17 L 9 13.5 L 12 19.5 L 14.5 18.5 L 11.5 12.5 L 16.5 12.5 Z "
    "M 15 4 L 20 4 M 15 8 L 21 8";

inline ID2D1PathGeometry* ParseGeometry(ID2D1Factory* factory, std::string_view path, bool filled) {
    if (!factory || path.empty()) return nullptr;
    struct Key {
        ID2D1Factory* factory;
        std::string_view path;
        bool filled;
        bool operator<(const Key& o) const {
            if (factory != o.factory) return factory < o.factory;
            if (filled != o.filled) return filled < o.filled;
            return path < o.path;
        }
    };
    static std::map<Key, ID2D1PathGeometry*> cache;
    auto it = cache.find({ factory, path, filled });
    if (it != cache.end()) return it->second;

    ID2D1PathGeometry* geo = nullptr;
    ID2D1GeometrySink* sink = nullptr;
    if (FAILED(factory->CreatePathGeometry(&geo)) || FAILED(geo->Open(&sink))) {
        if (geo) geo->Release();
        return nullptr;
    }
    if (filled) sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    const char* pos = path.data();
    const char* end = pos + path.size();
    auto skip = [&] { while (pos != end && (*pos == ' ' || *pos == ',')) ++pos; };
    auto number = [&] {
        skip();
        float value = 0.f;
        auto res = std::from_chars(pos, end, value);
        pos = res.ptr;
        return value;
    };
    auto point = [&] {
        const float x = number();
        return D2D1::Point2F(x, number());
    };
    bool open = false;
    const auto figBegin = filled ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW;
    for (skip(); pos != end; skip()) {
        switch (*pos++) {
        case 'M':
            if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->BeginFigure(point(), figBegin);
            open = true;
            break;
        case 'L':
            sink->AddLine(point());
            break;
        case 'Q': {
            auto c = point();
            sink->AddQuadraticBezier(D2D1::QuadraticBezierSegment(c, point()));
            break;
        }
        case 'Z':
            if (open) {
                sink->EndFigure(D2D1_FIGURE_END_CLOSED);
                open = false;
            }
            break;
        default:
            sink->Release();
            geo->Release();
            return nullptr;
        }
    }
    if (open) sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (FAILED(sink->Close())) {
        sink->Release();
        geo->Release();
        return nullptr;
    }
    sink->Release();
    cache[{ factory, path, filled }] = geo;
    return geo;
}

inline ID2D1StrokeStyle* RoundStroke(ID2D1Factory* factory) {
    if (!factory) return nullptr;
    static std::map<ID2D1Factory*, ID2D1StrokeStyle*> strokes;
    auto it = strokes.find(factory);
    if (it != strokes.end()) return it->second;
    ID2D1StrokeStyle* ss = nullptr;
    auto props = D2D1::StrokeStyleProperties(
        D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    if (SUCCEEDED(factory->CreateStrokeStyle(props, nullptr, 0, &ss))) strokes[factory] = ss;
    return ss;
}

inline void Draw(ID2D1RenderTarget* rt, ID2D1Brush* brush, std::string_view path, D2D1_RECT_F bounds,
                 float maxSize = 16.f, float strokeWidth = 1.9f, bool filled = false) {
    if (!rt || !brush || path.empty()) return;
    ID2D1Factory* factory = nullptr;
    rt->GetFactory(&factory);
    if (!factory) return;
    ID2D1PathGeometry* geo = ParseGeometry(factory, path, filled);
    ID2D1StrokeStyle* ss = filled ? nullptr : RoundStroke(factory);
    factory->Release();
    if (!geo) return;

    const float w = bounds.right - bounds.left;
    const float h = bounds.bottom - bounds.top;
    const float size = std::min({ w, h, maxSize });
    if (size <= 0.f) return;

    D2D1_MATRIX_3X2_F old{};
    rt->GetTransform(&old);
    const float scale = size / 24.f;
    rt->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) *
                     D2D1::Matrix3x2F::Translation(bounds.left + (w - size) * 0.5f,
                                                   bounds.top + (h - size) * 0.5f) * old);
    if (filled) rt->FillGeometry(geo, brush);
    else rt->DrawGeometry(geo, brush, strokeWidth, ss);
    rt->SetTransform(old);
}

}  // namespace vector_icons
