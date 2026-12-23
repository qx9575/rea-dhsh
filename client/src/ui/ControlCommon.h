#pragma once

#include "platform/Win32Window.h"
#include "render/Image.h"
#include "render/SoftwareRenderer.h"
#include "script/ScpParser.h"
#include "ui/Widget.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dhsh::ctl_detail {

inline std::string trim_copy(std::string_view value) {
    const auto ws = [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    std::size_t begin = 0;
    while (begin < value.size() && ws(value[begin])) ++begin;
    std::size_t end = value.size();
    while (end > begin && ws(value[end - 1])) --end;
    return std::string(value.substr(begin, end - begin));
}

inline std::string lower_copy(std::string_view value) {
    std::string out(value);
    std::transform(out.begin(), out.end(), out.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return out;
}

inline bool parse_int_value(std::string_view text, int& out) {
    const std::string part = trim_copy(scp_unquote(text));
    if (part.empty()) return false;
    try {
        std::size_t used = 0;
        const bool hex = part.find("0x") != std::string::npos
            || part.find("0X") != std::string::npos;
        const long value = std::stol(part, &used, hex ? 16 : 10);
        if (used != part.size() || value < -2147483648L || value > 2147483647L) {
            return false;
        }
        out = static_cast<int>(value);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

inline bool parse_bool_prop(const ScpNode& node, const char* key, bool fallback) {
    const std::string* raw = node.property(key);
    if (raw == nullptr) return fallback;
    const std::string v = lower_copy(scp_unquote(*raw));
    if (v == "1" || v == "true" || v == "yes") return true;
    if (v == "0" || v == "false" || v == "no") return false;
    return fallback;
}

inline int parse_int_prop(const ScpNode& node, const char* key, int fallback) {
    const std::string* raw = node.property(key);
    int value = 0;
    if (raw != nullptr && parse_int_value(*raw, value)) return value;
    return fallback;
}

inline std::vector<int> parse_csv_ints(const std::string* raw) {
    std::vector<int> result;
    if (raw == nullptr) return result;
    const std::string unquoted = trim_copy(scp_unquote(*raw));
    std::size_t pos = 0;
    const std::string_view view(unquoted);
    while (pos <= view.size()) {
        const std::size_t comma = view.find(',', pos);
        const std::string_view part = view.substr(pos,
            comma == std::string_view::npos ? std::string_view::npos : comma - pos);
        int value = 0;
        if (parse_int_value(part, value)) result.push_back(value);
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    return result;
}

struct ArgbColor {
    COLORREF color = RGB(255, 255, 255);
    unsigned alpha = 255;
};

inline ArgbColor parse_color_value(std::string_view text, ArgbColor fallback) {
    const std::string s = trim_copy(scp_unquote(text));
    if (s.empty()) return fallback;
    if (s.find(',') != std::string::npos) {
        const auto parts = parse_csv_ints(&s);
        if (parts.size() >= 3) {
            return {RGB(std::clamp(parts[0], 0, 255), std::clamp(parts[1], 0, 255),
                std::clamp(parts[2], 0, 255)), 255U};
        }
        return fallback;
    }
    try {
        std::size_t used = 0;
        const unsigned long v = std::stoul(s, &used, 16);
        if (used != s.size()) return fallback;
        // Native SCP highlight colors are 0xAARRGGBB (e.g. 0x800000ff 50% blue,
        // 0xff00ffff opaque cyan).
        const unsigned a = (v >> 24) & 0xffU;
        const unsigned r = (v >> 16) & 0xffU;
        const unsigned g = (v >> 8) & 0xffU;
        const unsigned b = v & 0xffU;
        return {RGB(r, g, b), a};
    } catch (const std::exception&) {
        return fallback;
    }
}

inline ArgbColor parse_color_prop(const ScpNode& node, const char* key, ArgbColor fallback) {
    const std::string* raw = node.property(key);
    return raw != nullptr ? parse_color_value(*raw, fallback) : fallback;
}

inline LogicalRect intersect_rect(const LogicalRect& a, const LogicalRect& b) {
    const int x0 = std::max(a.x, b.x);
    const int y0 = std::max(a.y, b.y);
    const int x1 = std::min<int>(a.x + a.width, b.x + b.width);
    const int y1 = std::min<int>(a.y + a.height, b.y + b.height);
    return {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

inline bool rects_overlap(const LogicalRect& a, const LogicalRect& b) {
    return a.x < b.x + b.width && a.x + a.width > b.x
        && a.y < b.y + b.height && a.y + a.height > b.y;
}

inline LogicalRect client_area_rel(const Widget& widget) {
    const auto& c = widget.client_rect();
    const int w = c.has_value() ? (c->width > 0 ? c->width : widget.bounds().width)
                                : widget.bounds().width;
    const int h = c.has_value() ? (c->height > 0 ? c->height : widget.bounds().height)
                                : widget.bounds().height;
    return {c.has_value() ? c->x : 0, c.has_value() ? c->y : 0, w, h};
}

inline LogicalRect client_area_abs(const Widget& widget) {
    const LogicalRect c = client_area_rel(widget);
    return {widget.bounds().x + c.x, widget.bounds().y + c.y, c.width, c.height};
}

inline LogicalRect renderer_clip(const SoftwareRenderer& renderer) {
    return {0, 0, static_cast<int>(renderer.width()), static_cast<int>(renderer.height())};
}

inline bool fill_rect_clipped(SoftwareRenderer& renderer, const LogicalRect& rect,
    const LogicalRect& clip, COLORREF color, unsigned alpha) {
    const LogicalRect cut = intersect_rect(intersect_rect(rect, clip),
        renderer_clip(renderer));
    if (cut.width <= 0 || cut.height <= 0 || alpha == 0) return false;
    alpha = std::min(255U, alpha);
    Image img;
    img.width = static_cast<std::uint32_t>(cut.width);
    img.height = static_cast<std::uint32_t>(cut.height);
    img.rgba.assign(static_cast<std::size_t>(img.width) * img.height * 4, std::byte{0});
    for (std::size_t i = 0; i < img.rgba.size(); i += 4) {
        img.rgba[i] = static_cast<std::byte>(GetRValue(color));
        img.rgba[i + 1] = static_cast<std::byte>(GetGValue(color));
        img.rgba[i + 2] = static_cast<std::byte>(GetBValue(color));
        img.rgba[i + 3] = static_cast<std::byte>(alpha);
    }
    return renderer.draw(img, cut.x, cut.y);
}

inline bool draw_image_clipped(SoftwareRenderer& renderer, const Image& src,
    LogicalPoint pos, const LogicalRect& clip) {
    const LogicalRect bounds{pos.x, pos.y, static_cast<int>(src.width),
        static_cast<int>(src.height)};
    const LogicalRect cut = intersect_rect(intersect_rect(bounds, clip),
        renderer_clip(renderer));
    if (cut.width <= 0 || cut.height <= 0) return false;
    if (cut.x == bounds.x && cut.y == bounds.y
        && cut.width == bounds.width && cut.height == bounds.height) {
        return renderer.draw(src, bounds.x, bounds.y);
    }
    Image sub;
    sub.width = static_cast<std::uint32_t>(cut.width);
    sub.height = static_cast<std::uint32_t>(cut.height);
    sub.rgba.resize(static_cast<std::size_t>(sub.width) * sub.height * 4);
    for (int y = 0; y < cut.height; ++y) {
        for (int x = 0; x < cut.width; ++x) {
            const std::size_t si = (static_cast<std::size_t>(cut.y - bounds.y + y)
                * src.width + (cut.x - bounds.x + x)) * 4;
            const std::size_t di = (static_cast<std::size_t>(y) * sub.width + x) * 4;
            for (int c = 0; c < 4; ++c) sub.rgba[di + c] = src.rgba[si + c];
        }
    }
    return renderer.draw(sub, cut.x, cut.y);
}

// Draws one single-line text run in window coordinates using the native small
// font. text_width <= 0 uses `max_width`; alignment is 0 left, 1 center, 2 right
// (Windows DT_LEFT / DT_CENTER / DT_RIGHT low bits).
inline bool draw_text_line(SoftwareRenderer& renderer, std::string_view text,
    int x, int y, int max_width, const LogicalRect& clip, COLORREF color, int align = 0) {
    if (text.empty() || max_width <= 0) return false;
    const LogicalRect avail{x, y, max_width, 20};
    const LogicalRect cut = intersect_rect(avail, clip);
    if (cut.width <= 0 || cut.height <= 0) return false;
    int draw_x = x;
    const int natural_w = measure_ui_text_width(text);
    if (align == 1) draw_x = x + std::max(0, (max_width - natural_w) / 2);
    else if (align == 2) draw_x = x + std::max(0, max_width - natural_w - 2);
    draw_x = std::max(draw_x, cut.x);
    const int draw_w = std::max(1, x + max_width - draw_x);
    const LogicalRect bounds{draw_x, y, draw_w, 20};
    const Image text_image = rasterize_text_image(text, bounds, cut, color);
    if (text_image.width == 0 || text_image.height == 0) return false;
    return renderer.draw(text_image, cut.x, cut.y);
}

} // namespace dhsh::ctl_detail
