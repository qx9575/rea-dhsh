#include "ui/ScpWindow.h"
#include "ui/ControlCommon.h"
#include "ui/LocalRadioGroup.h"
#include "ui/ListView.h"
#include "ui/RadioGroup.h"
#include "ui/RichText.h"
#include "ui/RateBar.h"
#include "ui/ScrollControl.h"
#include "ui/Spin.h"
#include "ui/TreeView.h"
#include "ui/TxtList.h"

#include "formats/A16.h"
#include "formats/Apg.h"
#include "platform/WicImage.h"
#include "resource/NzDecoder.h"
#include "resource/ResourceError.h"
#include "script/FsLuaHost.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <exception>
#include <functional>
#include <limits>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace dhsh {
namespace {

using ProfileClock = std::chrono::steady_clock;

double profile_ms(ProfileClock::time_point start) {
    return std::chrono::duration<double, std::milli>(ProfileClock::now() - start).count();
}

std::string trim(std::string_view value) {
    std::size_t begin = 0;
    while (begin < value.size()
        && std::isspace(static_cast<unsigned char>(value[begin]))) {
        ++begin;
    }
    std::size_t end = value.size();
    while (end > begin
        && std::isspace(static_cast<unsigned char>(value[end - 1]))) {
        --end;
    }
    return std::string(value.substr(begin, end - begin));
}

std::string lower(std::string_view value) {
    std::string result(value);
    std::transform(result.begin(), result.end(), result.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return result;
}

bool is_hidden(const ScpNode& node) {
    const std::string* value = node.property("HIDE");
    if (value == nullptr) {
        return false;
    }
    const std::string normalized = lower(scp_unquote(*value));
    return normalized == "1" || normalized == "true" || normalized == "yes";
}

std::int32_t checked_coordinate(long long value) {
    if (value < std::numeric_limits<std::int32_t>::min()
        || value > std::numeric_limits<std::int32_t>::max()) {
        throw std::out_of_range("SCP RECT coordinate is out of range");
    }
    return static_cast<std::int32_t>(value);
}

LogicalRect parse_rect(const ScpNode& node) {
    const std::string* property = node.property("RECT");
    if (property == nullptr) {
        return {};
    }
    std::array<long long, 4> values{};
    std::size_t position = 0;
    for (std::size_t index = 0; index < values.size(); ++index) {
        const std::size_t comma = property->find(',', position);
        const std::string part = trim(std::string_view(*property).substr(position,
            comma == std::string::npos ? std::string_view::npos : comma - position));
        std::size_t consumed = 0;
        values[index] = std::stoll(part, &consumed);
        if (consumed != part.size()) {
            throw std::invalid_argument("invalid SCP RECT component");
        }
        if (index + 1 < values.size()) {
            if (comma == std::string::npos) {
                throw std::invalid_argument("SCP RECT requires four components");
            }
            position = comma + 1;
        } else if (comma != std::string::npos) {
            throw std::invalid_argument("SCP RECT has too many components");
        }
    }
    if (values[2] < 0 || values[3] < 0) {
        throw std::invalid_argument("SCP RECT dimensions cannot be negative");
    }
    return {checked_coordinate(values[0]), checked_coordinate(values[1]),
        checked_coordinate(values[2]), checked_coordinate(values[3])};
}

std::uint16_t read_u16(std::span<const std::byte> data, std::size_t offset) {
    return static_cast<std::uint16_t>(std::to_integer<unsigned>(data[offset]))
        | static_cast<std::uint16_t>(std::to_integer<unsigned>(data[offset + 1])) << 8;
}

Image decode_tga(std::span<const std::byte> data) {
    if (data.size() < 18) {
        throw std::invalid_argument("TGA header is truncated");
    }
    const std::uint8_t id_length = std::to_integer<std::uint8_t>(data[0]);
    const std::uint8_t color_map = std::to_integer<std::uint8_t>(data[1]);
    const std::uint8_t kind = std::to_integer<std::uint8_t>(data[2]);
    const std::uint16_t width = read_u16(data, 12);
    const std::uint16_t height = read_u16(data, 14);
    const std::uint8_t depth = std::to_integer<std::uint8_t>(data[16]);
    const std::uint8_t descriptor = std::to_integer<std::uint8_t>(data[17]);
    if (color_map != 0 || (kind != 2 && kind != 10)
        || (depth != 24 && depth != 32) || width == 0 || height == 0) {
        throw std::invalid_argument("only uncompressed or RLE true-color TGA is supported");
    }
    const std::size_t pixel_count = static_cast<std::size_t>(width) * height;
    if (pixel_count > 64U * 1024U * 1024U / 4U) {
        throw std::invalid_argument("TGA dimensions exceed the image budget");
    }
    const std::size_t bytes_per_pixel = depth / 8;
    std::size_t position = 18U + id_length;
    std::vector<std::array<std::uint8_t, 4>> pixels;
    pixels.reserve(pixel_count);
    const auto read_pixel = [&]() {
        if (position + bytes_per_pixel > data.size()) {
            throw std::invalid_argument("TGA pixel data is truncated");
        }
        std::array<std::uint8_t, 4> pixel{
            std::to_integer<std::uint8_t>(data[position + 2]),
            std::to_integer<std::uint8_t>(data[position + 1]),
            std::to_integer<std::uint8_t>(data[position]),
            depth == 32 ? std::to_integer<std::uint8_t>(data[position + 3])
                        : static_cast<std::uint8_t>(255),
        };
        position += bytes_per_pixel;
        return pixel;
    };
    if (kind == 2) {
        while (pixels.size() < pixel_count) {
            pixels.push_back(read_pixel());
        }
    } else {
        while (pixels.size() < pixel_count) {
            if (position >= data.size()) {
                throw std::invalid_argument("TGA RLE data is truncated");
            }
            const std::uint8_t control = std::to_integer<std::uint8_t>(data[position++]);
            const std::size_t count = static_cast<std::size_t>(control & 0x7fU) + 1U;
            if (count > pixel_count - pixels.size()) {
                throw std::invalid_argument("TGA RLE packet exceeds the image");
            }
            if ((control & 0x80U) != 0) {
                const auto pixel = read_pixel();
                pixels.insert(pixels.end(), count, pixel);
            } else {
                for (std::size_t index = 0; index < count; ++index) {
                    pixels.push_back(read_pixel());
                }
            }
        }
    }

    Image image;
    image.width = width;
    image.height = height;
    image.rgba.resize(pixel_count * 4);
    const bool top_origin = (descriptor & 0x20U) != 0;
    const bool right_origin = (descriptor & 0x10U) != 0;
    for (std::size_t y = 0; y < height; ++y) {
        const std::size_t source_y = top_origin ? y : height - 1U - y;
        for (std::size_t x = 0; x < width; ++x) {
            const std::size_t source_x = right_origin ? width - 1U - x : x;
            const auto& pixel = pixels[source_y * width + source_x];
            const std::size_t destination = (y * width + x) * 4;
            for (std::size_t channel = 0; channel < 4; ++channel) {
                image.rgba[destination + channel] = std::byte{pixel[channel]};
            }
        }
    }
    return image;
}

COLORREF text_color(const Widget& widget) {
    if (auto override_color = widget.text_color_override()) {
        return *override_color;
    }
    return scp_color_property(widget.node(), "TEXTCOLOR").value_or(RGB(255, 255, 255));
}

std::wstring tooltip_wide_text(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
        static_cast<int>(text.size()), wide.data(), length);
    return wide;
}

int measure_tooltip_width(std::string_view text) {
    const std::wstring wide = tooltip_wide_text(text);
    if (wide.empty()) {
        return 0;
    }
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = create_default_ui_font();
    if (dc == nullptr || font == nullptr) {
        if (font != nullptr) {
            DeleteObject(font);
        }
        if (dc != nullptr) {
            DeleteDC(dc);
        }
        return static_cast<int>(wide.size()) * 12;
    }
    const HGDIOBJ old_font = SelectObject(dc, font);
    SIZE size{};
    GetTextExtentPoint32W(dc, wide.data(), static_cast<int>(wide.size()), &size);
    if (old_font != nullptr) {
        SelectObject(dc, old_font);
    }
    DeleteObject(font);
    DeleteDC(dc);
    return size.cx;
}

// RealTipMgr mode 1 (Game.exe 0x8c8d60): #EFEFEF glyphs with a dark shadow,
// 324px wrap width, box = text + 6 x text + 4 capped at 330px wide.
constexpr COLORREF kTipDefaultColor = RGB(0xEF, 0xEF, 0xEF);
constexpr COLORREF kTipShadowColor = RGB(0, 0, 0);
constexpr int kTipMaxTextWidth = 324;
constexpr int kTipMaxBoxWidth = 330;
constexpr int kTipPaddingX = 3;
constexpr int kTipPaddingY = 2;
constexpr int kTipLineHeight = 15;

struct TipSpan {
    std::string text;
    COLORREF color = kTipDefaultColor;
    int width = 0;
};

struct TipLine {
    std::vector<TipSpan> spans;
    int width = 0;
};

struct TipChar {
    std::string utf8;
    COLORREF color = kTipDefaultColor;
    int width = 0;
    bool break_after = false;
};

std::optional<COLORREF> tooltip_color_tag(std::string_view text) {
    constexpr std::pair<std::string_view, COLORREF> tags[] = {
        {"#red", RGB(248, 0, 32)},
        {"#blue", RGB(96, 176, 255)},
        {"#yellow", RGB(255, 232, 96)},
        {"#orange", RGB(255, 176, 64)},
        {"#green", RGB(96, 224, 96)},
        {"#white", kTipDefaultColor},
    };
    for (const auto& [tag, color] : tags) {
        if (text.size() >= tag.size() && lower(text.substr(0, tag.size())) == tag) {
            return color;
        }
    }
    return std::nullopt;
}

void append_tip_chars(std::string_view text, COLORREF color, std::vector<TipChar>& out) {
    for (std::size_t offset = 0; offset < text.size();) {
        const std::size_t next = utf8_advance(text, offset, 1);
        TipChar ch{std::string(text.substr(offset, next - offset)), color,
            measure_tooltip_width(text.substr(offset, next - offset)), false};
        const auto first = static_cast<unsigned char>(ch.utf8[0]);
        ch.break_after = ch.utf8 == " " || first >= 0x80U;
        out.push_back(std::move(ch));
        offset = next;
    }
}

TipLine make_tip_line(const std::vector<TipChar>& chars, std::size_t begin, std::size_t end) {
    TipLine line;
    for (std::size_t index = begin; index < end; ++index) {
        if (!line.spans.empty() && line.spans.back().color == chars[index].color) {
            line.spans.back().text += chars[index].utf8;
            line.spans.back().width += chars[index].width;
        } else {
            line.spans.push_back(TipSpan{chars[index].utf8, chars[index].color,
                chars[index].width});
        }
        line.width += chars[index].width;
    }
    return line;
}

std::vector<TipLine> wrap_tip_logical_line(const std::vector<TipChar>& chars) {
    std::vector<TipLine> lines;
    std::size_t start = 0;
    while (start < chars.size()) {
        int width = 0;
        std::size_t cursor = start;
        std::size_t last_break = start;
        bool has_break = false;
        while (cursor < chars.size()) {
            if (cursor > start && width + chars[cursor].width > kTipMaxTextWidth) {
                break;
            }
            width += chars[cursor].width;
            if (chars[cursor].break_after && cursor + 1 < chars.size()) {
                last_break = cursor + 1;
                has_break = true;
            }
            ++cursor;
            if (cursor < chars.size() && width + chars[cursor].width > kTipMaxTextWidth
                && has_break && last_break > start
                && static_cast<unsigned char>(chars[cursor].utf8[0]) < 0x80U) {
                cursor = last_break;
                break;
            }
        }
        if (cursor == start) {
            ++cursor;
        }
        std::size_t next_start = cursor;
        while (next_start < chars.size() && chars[next_start].utf8 == " ") {
            ++next_start;
        }
        lines.push_back(make_tip_line(chars, start, cursor));
        start = next_start;
    }
    return lines;
}

std::vector<TipLine> parse_tooltip_lines(std::string_view body) {
    std::vector<TipLine> lines;
    std::size_t line_start = 0;
    while (line_start <= body.size()) {
        const std::size_t line_end = body.find('\n', line_start);
        std::string_view raw_line(body.data() + line_start,
            (line_end == std::string_view::npos ? body.size() : line_end) - line_start);
        if (!raw_line.empty() && raw_line.back() == '\r') {
            raw_line.remove_suffix(1);
        }
        std::vector<TipChar> chars;
        COLORREF color = kTipDefaultColor;
        std::size_t pos = 0;
        while (pos < raw_line.size()) {
            if (raw_line[pos] == '#') {
                if (const auto tag_color = tooltip_color_tag(raw_line.substr(pos))) {
                    color = *tag_color;
                    pos += 4;
                    continue;
                }
            }
            const std::size_t next_tag = raw_line.find('#', pos);
            const std::size_t stop = next_tag == std::string_view::npos
                ? raw_line.size() : next_tag;
            if (stop > pos) {
                append_tip_chars(raw_line.substr(pos, stop - pos), color, chars);
            }
            pos = stop;
        }
        if (!chars.empty()) {
            std::vector<TipLine> wrapped = wrap_tip_logical_line(chars);
            for (auto& line : wrapped) {
                lines.push_back(std::move(line));
            }
        }
        if (line_end == std::string_view::npos) {
            break;
        }
        line_start = line_end + 1;
    }
    return lines;
}

Image scale_image_nearest(const Image& source, std::uint32_t width, std::uint32_t height) {
    if (width == 0 || height == 0 || source.width == 0 || source.height == 0) {
        return {};
    }
    Image result;
    result.width = width;
    result.height = height;
    result.rgba.resize(static_cast<std::size_t>(width) * height * 4);
    for (std::uint32_t y = 0; y < height; ++y) {
        const std::uint32_t source_y = static_cast<std::uint32_t>(
            static_cast<std::uint64_t>(y) * source.height / height);
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint32_t source_x = static_cast<std::uint32_t>(
                static_cast<std::uint64_t>(x) * source.width / width);
            const std::size_t src = (static_cast<std::size_t>(source_y) * source.width + source_x) * 4;
            const std::size_t dst = (static_cast<std::size_t>(y) * width + x) * 4;
            for (std::size_t channel = 0; channel < 4; ++channel) {
                result.rgba[dst + channel] = source.rgba[src + channel];
            }
        }
    }
    return result;
}

Image rasterize_text(const Widget& widget, const LogicalRect& clip) {
    return rasterize_text_image(widget.text(), widget.bounds(), clip,
        text_color(widget), widget.text_centered());
}

enum class MessageAction {
    code,
    show_hide,
    show,
    hide,
};

struct MessageDeclaration {
    std::string type;
    int value = 0;
    std::string code;
    MessageAction action = MessageAction::code;
    bool parent_search = false;
};

struct MessageToken {
    std::string text;
    std::size_t begin = 0;
    std::size_t end = 0;
};

std::vector<MessageToken> message_tokens(std::string_view value) {
    std::vector<MessageToken> tokens;
    std::size_t pos = 0;
    while (pos < value.size()) {
        while (pos < value.size()
            && std::isspace(static_cast<unsigned char>(value[pos]))) {
            ++pos;
        }
        if (pos >= value.size()) {
            break;
        }
        const std::size_t begin = pos;
        if (value[pos] == '"') {
            ++pos;
            bool escaped = false;
            while (pos < value.size()) {
                const char c = value[pos++];
                if (escaped) {
                    escaped = false;
                } else if (c == '\\') {
                    escaped = true;
                } else if (c == '"') {
                    break;
                }
            }
        } else {
            while (pos < value.size()
                && !std::isspace(static_cast<unsigned char>(value[pos]))) {
                ++pos;
            }
        }
        tokens.push_back({std::string(value.substr(begin, pos - begin)),
            begin, pos});
    }
    return tokens;
}

bool parse_message_int(const std::string& text,
    const std::unordered_map<std::string, std::string>* defines, int& out) {
    const std::string token = trim(scp_unquote(text));
    const std::string* numeric_text = &token;
    if (defines != nullptr) {
        const auto it = defines->find(token);
        if (it != defines->end()) numeric_text = &it->second;
    }
    try {
        std::size_t consumed = 0;
        const bool hex = numeric_text->find("0x") != std::string::npos
            || numeric_text->find("0X") != std::string::npos;
        const long long value = std::stoll(*numeric_text, &consumed, hex ? 16 : 10);
        if (consumed != numeric_text->size()
            || value < std::numeric_limits<int>::min()
            || value > std::numeric_limits<int>::max()) {
            return false;
        }
        out = static_cast<int>(value);
        return true;
    } catch (const std::exception&) {
        return false;
    }
}

std::optional<MessageDeclaration> parse_message(const std::string& value,
    const std::unordered_map<std::string, std::string>* defines = nullptr) {
    const std::vector<MessageToken> tokens = message_tokens(value);
    if (tokens.size() < 3 || tokens[0].text.empty()) {
        return std::nullopt;
    }
    MessageDeclaration result;
    result.type = tokens[0].text;
    if (!parse_message_int(tokens[1].text, defines, result.value)) {
        return std::nullopt;
    }
    const std::string& action = tokens[2].text;
    const std::string rest = trim(std::string_view(value).substr(tokens[2].end));
    if (action == "CODE" || action == "SHOWHIDE") {
        result.action = action == "SHOWHIDE" ? MessageAction::show_hide
            : MessageAction::code;
        result.code = scp_unquote(rest);
        return result.code.empty() ? std::nullopt : std::optional(result);
    }
    // Native MESSAGE / PARSEARCHMESSAGE sub-message actions carry
    // "<target>" FSM_SHOW <0|1> <arg> or "<target>" FSM_SWITCHSHOW <a> <b>.
    // For FSM_SHOW the first string after the action keyword is the window
    // whose visibility changes (verified against friend/normal2/palace tab
    // rows); the trailing token is the secondary context argument.
    if (action == "MESSAGE" || action == "PARSEARCHMESSAGE") {
        if (tokens.size() < 6 || tokens.size() > 7) {
            return std::nullopt;
        }
        const std::string target = scp_unquote(tokens[3].text);
        int sub_value = 0;
        if (target.empty() || !parse_message_int(tokens[5].text, defines, sub_value)) {
            return std::nullopt;
        }
        const std::string& sub_type = tokens[4].text;
        if (sub_type == "FSM_SHOW") {
            result.action = sub_value == 0 ? MessageAction::hide
                : MessageAction::show;
        } else if (sub_type == "FSM_SWITCHSHOW") {
            result.action = MessageAction::show_hide;
        } else {
            return std::nullopt;
        }
        result.code = target;
        result.parent_search = action == "PARSEARCHMESSAGE";
        return result;
    }
    return std::nullopt;
}

struct LegacyMessageKey {
    const char* key;
    const char* type;
    int value;
};

constexpr LegacyMessageKey kLegacyMessageKeys[] = {
    {"MSG_MOUSE_UP", "FSM_MOUSE_UP", 1},
    {"MSG_RMOUSE_UP", "FSM_MOUSE_UP", 2},
    {"MSG_DBCLK", "FSM_MOUSE_DBCLK", 1},
};

const LegacyMessageKey* legacy_message_key(std::string_view key) {
    for (const LegacyMessageKey& entry : kLegacyMessageKeys) {
        if (key == entry.key) {
            return &entry;
        }
    }
    return nullptr;
}

std::optional<MessageDeclaration> parse_property_message(
    std::string_view key, const std::string& value,
    const std::unordered_map<std::string, std::string>* defines = nullptr) {
    if (key == "MESSAGE") {
        return parse_message(value, defines);
    }
    const LegacyMessageKey* legacy = legacy_message_key(key);
    if (legacy == nullptr) {
        return std::nullopt;
    }
    return parse_message(std::string(legacy->type) + ' '
        + std::to_string(legacy->value) + ' ' + value, defines);
}

UiMessage to_ui_message(const Widget& widget,
    const MessageDeclaration& declaration) {
    UiMessage message;
    message.control = widget.name();
    message.type = declaration.type;
    message.value = declaration.value;
    message.code = declaration.code;
    message.source_file = widget.source_file();
    message.source_widget = &widget;
    message.show_hide = declaration.action == MessageAction::show_hide;
    message.parent_search = declaration.parent_search;
    switch (declaration.action) {
    case MessageAction::code:
        message.local_action = UiLocalAction::none;
        break;
    case MessageAction::show_hide:
        message.local_action = UiLocalAction::toggle;
        break;
    case MessageAction::show:
        message.local_action = UiLocalAction::show;
        break;
    case MessageAction::hide:
        message.local_action = UiLocalAction::hide;
        break;
    }
    return message;
}

bool is_message_property(std::string_view key) {
    return key == "MESSAGE" || legacy_message_key(key) != nullptr;
}

LogicalPoint parse_lefttop_value(const std::string& value) {
    const std::size_t comma = value.find(',');
    if (comma == std::string::npos
        || value.find(',', comma + 1) != std::string::npos) {
        throw std::invalid_argument("SCP LEFTTOP requires two components");
    }
    const std::string x_text = trim(std::string_view(value).substr(0, comma));
    const std::string y_text = trim(std::string_view(value).substr(comma + 1));
    std::size_t used_x = 0;
    std::size_t used_y = 0;
    const long long x = std::stoll(x_text, &used_x);
    const long long y = std::stoll(y_text, &used_y);
    if (used_x != x_text.size() || used_y != y_text.size()
        || x < std::numeric_limits<std::int32_t>::min()
        || x > std::numeric_limits<std::int32_t>::max()
        || y < std::numeric_limits<std::int32_t>::min()
        || y > std::numeric_limits<std::int32_t>::max()) {
        throw std::invalid_argument("invalid SCP LEFTTOP component");
    }
    return {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y)};
}

} // namespace

Image decode_image(std::string_view path, std::span<const std::byte> data) {
    const std::string normalized = lower(path);
    if (normalized.ends_with(".a16")) {
        return A16Decoder::decode(data);
    }
    if (normalized.ends_with(".apg")) {
        ApgAnimation animation = ApgDecoder::decode(data);
        if (animation.frames.empty()) {
            throw std::invalid_argument("APG button has no frames");
        }
        return std::move(animation.frames.front().image);
    }
    if (normalized.ends_with(".tga")) {
        return decode_tga(data);
    }
    return WicImage::decode(data);
}

ScpWindow::ScpWindow(ScpDocument document, ResourceProvider& resources,
    MessageBus& messages, ImageDecoder decoder, ScpWindowOptions options,
    ScpWindowProfile* profile)
    : document_(std::move(document)), resources_(resources), messages_(messages),
      decoder_(decoder ? std::move(decoder) : ImageDecoder(decode_image)),
      options_(options), profile_(profile) {
    if (profile_ != nullptr) {
        *profile_ = {};
    }
    auto stage_start = ProfileClock::now();
    for (const ScpNode& node : document_.windows) {
        find_unresolved_layout(node, 1);
    }
    if (profile_ != nullptr) {
        profile_->layout_ms = profile_ms(stage_start);
    }
    for (const ScpNode& node : document_.windows) {
        build_node(node, {}, true, 1, true);
    }
    for (const ScpNode& node : document_.windows) {
        index_parent_nodes(node);
    }
    build_behaviors();
    build_paint_order();
    if (!document_.scripts.empty()) {
        stage_start = ProfileClock::now();
        lua_host_ = std::make_unique<FsLuaHost>(*this, messages_);
        if (profile_ != nullptr) {
            profile_->lua_ms = profile_ms(stage_start);
        }
    }
    // The caller's profile is construction output, usually a stack local in
    // the loader. Runtime image loads (hidden panels shown later) must never
    // retain and write through that expired pointer.
    profile_ = nullptr;
}

ScpWindow::~ScpWindow() = default;

void ScpWindow::find_unresolved_layout(const ScpNode& node, std::size_t depth,
    bool parent_visible) {
    if (depth > options_.max_depth) {
        throw FormatError("SCP window depth budget exceeded: file=" + node.source_file);
    }
    const bool subtree_visible = parent_visible && !is_hidden(node);
    std::unordered_map<std::string, std::vector<const ScpNode*>> groups;
    std::unordered_set<const ScpNode*> duplicates;
    if (subtree_visible) {
        for (const ScpNode& child : node.children) {
            if (lower(child.type) != "button" || child.property("NAME") == nullptr
                || is_hidden(child) || child.property("RECT") == nullptr) {
                continue;
            }
            try {
                const LogicalRect rect = parse_rect(child);
                const std::string key = std::to_string(rect.x) + ','
                    + std::to_string(rect.y) + ',' + std::to_string(rect.width)
                    + ',' + std::to_string(rect.height);
                groups[key].push_back(&child);
            } catch (const std::exception&) {
                continue;
            }
        }
    }
    // Native FSWnd does not reject same-RECT buttons at parse time: child
    // list Z-order (SETZORDER 0x8b08c0 / append order) plus ShowWindow flag
    // bit (+8 bit0, HIDE handler 0x8f2080) decide paint and topmost hit.
    // Genuine duplicate shortcut icons with different skins stay flagged,
    // while same-skin alternative tab/mode buttons are allowed.
    auto skin_of = [](const ScpNode& n) -> std::pair<std::string, std::string> {
        for (const char* key : {"BMPPATHAPG", "BMPPATH", "BMP"}) {
            if (const std::string* v = n.property(key)) {
                const std::string p = lower(scp_unquote(*v));
                if (!p.empty()) return {key, p};
            }
        }
        return {};
    };
    auto action_code = [&](const ScpNode& n) -> std::string {
        for (const auto& [key, value] : n.properties) {
            if (key != "MESSAGE") continue;
            if (const auto m = parse_message(value, &document_.defines)) {
                if (m->type == "FSM_BTN_MSG" && !m->code.empty()) return m->code;
            }
        }
        return {};
    };
    auto index_of = [](const ScpNode& n) -> std::optional<std::pair<std::string, long long>> {
        const std::string* raw = n.property("NAME");
        if (raw == nullptr) return std::nullopt;
        const std::string name = scp_unquote(*raw);
        std::size_t p = name.size();
        while (p > 0 && name[p - 1] >= '0' && name[p - 1] <= '9') --p;
        if (p == name.size() || p == 0) return std::nullopt;
        try {
            const long long num = std::stoll(name.substr(p));
            return std::make_pair(name.substr(0, p), num);
        } catch (const std::exception&) {
            return std::nullopt;
        }
    };
    for (const auto& [key, group] : groups) {
        (void)key;
        if (group.size() < 2) continue;
        bool legal = false;
        const auto skin0 = skin_of(*group[0]);
        if (!skin0.first.empty() && !skin0.second.empty()) {
            bool same_skin = true;
            for (const ScpNode* n : group) if (skin_of(*n) != skin0) same_skin = false;
            if (same_skin) {
                const std::string act0 = action_code(*group[0]);
                bool same_action = !act0.empty();
                for (const ScpNode* n : group) if (action_code(*n) != act0) same_action = false;
                bool indexed = false;
                const auto idx0 = index_of(*group[0]);
                if (idx0.has_value()) {
                    indexed = true;
                    std::unordered_set<long long> nums;
                    nums.insert(idx0->second);
                    for (std::size_t k = 1; k < group.size(); ++k) {
                        const auto ik = index_of(*group[k]);
                        if (!ik.has_value() || ik->first != idx0->first
                            || !nums.insert(ik->second).second) {
                            indexed = false;
                            break;
                        }
                    }
                }
                if (same_action || indexed) legal = true;
            }
        }
        if (!legal) {
            for (const ScpNode* n : group) duplicates.insert(n);
        }
    }
    unresolved_layout_.insert(duplicates.begin(), duplicates.end());
    for (const ScpNode& child : node.children) {
        find_unresolved_layout(child, depth + 1, subtree_visible);
    }
}

bool ScpWindow::size_rectless_widget_from_image(Widget& widget) {
    if (widget.node().property("RECT") != nullptr
        || widget.node().property("LEFTTOP") == nullptr) {
        return true;
    }
    const Image* image = widget.image();
    if (image == nullptr || image->width == 0 || image->height == 0
        || image->width > static_cast<std::uint32_t>(
            std::numeric_limits<std::int32_t>::max())
        || image->height > static_cast<std::uint32_t>(
            std::numeric_limits<std::int32_t>::max())) {
        return false;
    }
    widget.set_size(static_cast<std::int32_t>(image->width),
        static_cast<std::int32_t>(image->height));
    return true;
}

void ScpWindow::build_node(const ScpNode& node, LogicalPoint parent,
    bool parent_visible, std::size_t depth, bool layout_valid) {
    const std::string& source = node.source_file.empty()
        ? document_.source_file : node.source_file;
    if (depth > options_.max_depth) {
        throw FormatError("SCP window depth budget exceeded: file=" + source);
    }
    if (widgets_.size() >= options_.max_widgets) {
        throw FormatError("SCP window node budget exceeded: file=" + source);
    }
    LogicalRect bounds;
    bool size_from_image = false;
    try {
        bounds = parse_rect(node);
        if (node.property("RECT") == nullptr
            && node.property("LEFTTOP") != nullptr) {
            const LogicalPoint top_left = parse_lefttop_value(
                *node.property("LEFTTOP"));
            bounds.x = top_left.x;
            bounds.y = top_left.y;
            size_from_image = true;
        }
    } catch (const std::exception& error) {
        layout_valid = false;
        size_from_image = false;
        diagnostics_.push_back("Unsupported invalid RECT: file=" + source
            + " control=" + node.type + " line=" + std::to_string(node.line)
            + ": " + error.what());
    }
    const std::int64_t x = static_cast<std::int64_t>(parent.x) + bounds.x;
    const std::int64_t y = static_cast<std::int64_t>(parent.y) + bounds.y;
    bounds.x = x > std::numeric_limits<std::int32_t>::max()
        ? std::numeric_limits<std::int32_t>::max()
        : x < std::numeric_limits<std::int32_t>::min()
            ? std::numeric_limits<std::int32_t>::min() : static_cast<std::int32_t>(x);
    bounds.y = y > std::numeric_limits<std::int32_t>::max()
        ? std::numeric_limits<std::int32_t>::max()
        : y < std::numeric_limits<std::int32_t>::min()
            ? std::numeric_limits<std::int32_t>::min() : static_cast<std::int32_t>(y);
    const auto widget_start = ProfileClock::now();
    widgets_.emplace_back(&node, source, bounds, parent_visible);
    if (profile_ != nullptr) {
        profile_->widget_setup_ms += profile_ms(widget_start);
    }
    Widget& widget = widgets_.back();
    if (widget.type() == WidgetType::txt_list && node.kind == "FIXEDPART") {
        // ComboBox owns FIXEDPART TXTLIST dropdowns on its existing path;
        // standalone WINDOW TXTLIST uses generic TxtList.
        widget.mark_unsupported();
    }
    for (const auto& [key, value] : node.properties) {
        if (is_message_property(key)
            && !parse_property_message(key, value, &document_.defines).has_value()) {
            diagnostics_.push_back("Unsupported MESSAGE: file=" + source
                + " control=" + widget.name() + " line="
                + std::to_string(node.line) + " value=" + value);
        }
    }
    if (!layout_valid) {
        widget.mark_unsupported();
        diagnostics_.push_back("Unsupported invalid layout: file=" + source
            + " control=" + widget.name() + " type=" + node.type);
    } else if (unresolved_layout_.contains(&node)) {
        widget.mark_unsupported();
        diagnostics_.push_back("Unsupported unresolved layout: file=" + source
            + " control=" + widget.name() + " type=" + node.type);
    } else if (!widget.supported()) {
        diagnostics_.push_back("Unsupported control: file=" + source
            + " control=" + widget.name() + " type=" + node.type);
    } else if (widget.visible() || size_from_image) {
        load_image(widget);
        if (size_from_image && !size_rectless_widget_from_image(widget)) {
            widget.mark_unsupported();
            diagnostics_.push_back("Unsupported missing RECT size: file="
                + source + " control=" + widget.name() + " type=" + node.type);
        }
    }
    const bool child_parent_visible = widget.visible();
    for (const ScpNode& child : node.children) {
        build_node(child, {bounds.x, bounds.y}, child_parent_visible, depth + 1,
            layout_valid);
    }
}

void ScpWindow::load_image(Widget& widget) {
    if (widget.type() == WidgetType::check_box
        || widget.type() == WidgetType::two_state_button) {
        if (const std::string* value = widget.node().property("BMPPATH")) {
            const std::string base = scp_unquote(*value);
            constexpr std::pair<WidgetImageState, const char*> states[] = {
                {WidgetImageState::normal, "default.tga"},
                {WidgetImageState::selected, "selected.tga"},
                {WidgetImageState::disabled, "disable.tga"},
                {WidgetImageState::selected_disabled, "disableselected.tga"},
            };
            for (const auto& [state, file] : states) {
                const std::string path = base + '/' + file;
                if (state == WidgetImageState::normal || resources_.exists(path)
                    || resources_.exists(path.starts_with("ui/")
                        ? path.substr(3) : path)) {
                    load_image_path(widget, path, state);
                }
            }
            return;
        }
    }
    if (const std::string* value = widget.node().property("BMPPATH")) {
        const std::string base = scp_unquote(*value);
        constexpr std::pair<WidgetImageState, const char*> states[] = {
            {WidgetImageState::normal, "default.tga"},
            {WidgetImageState::notify, "mouseon2.tga"},
            {WidgetImageState::hover, "mouseon.tga"},
            {WidgetImageState::pressed, "pressed.tga"},
            {WidgetImageState::disabled, "disable.tga"},
        };
        for (const auto& [state, file] : states) {
            const std::string path = base + '/' + file;
            if (state == WidgetImageState::normal || resources_.exists(path)
                    || resources_.exists(path.starts_with("ui/") ? path.substr(3) : path)) {
                load_image_path(widget, path, state);
            }
        }
    } else if (const std::string* value = widget.node().property("BMPPATHAPG")) {
        // Native BUTTON APGs use frame 0/1/2/3 for normal/hover/pressed/disabled.
        // load_image_path decodes the resource once and only installs all four
        // states when the animation actually contains four frames.
        load_image_path(widget, scp_unquote(*value), WidgetImageState::normal);
    } else if (const std::string* value = widget.node().property("BMP")) {
        load_image_path(widget, scp_unquote(*value), WidgetImageState::normal);
    }
}

void ScpWindow::build_paint_order() {
    paint_order_.clear();
    paint_order_.reserve(widgets_.size());
    std::function<void(const ScpNode*)> walk = [&](const ScpNode* node) {
        const auto found = node_widgets_.find(node);
        if (found != node_widgets_.end() && found->second != nullptr) {
            paint_order_.push_back(static_cast<std::size_t>(
                found->second - widgets_.data()));
        }
        std::vector<const ScpNode*> children;
        children.reserve(node->children.size());
        for (const ScpNode& child : node->children) {
            children.push_back(&child);
        }
        // Native SetZOrder (handler 0x8f2870 -> setter 0x8b0bc0 writes +0x3c)
        // sorts lower zorder underneath higher zorder; default is 1000
        // (1.50.45 +0x3c, default 1000). Stable on equal zorder so default siblings
        // keep their established relative paint order.
        std::stable_sort(children.begin(), children.end(),
            [](const ScpNode* a, const ScpNode* b) {
                const int za = ctl_detail::parse_int_prop(*a, "SETZORDER", 1000);
                const int zb = ctl_detail::parse_int_prop(*b, "SETZORDER", 1000);
                return za < zb;
            });
        for (const ScpNode* child : children) {
            walk(child);
        }
    };
    for (const ScpNode& root : document_.windows) {
        walk(&root);
    }
    if (paint_order_.size() != widgets_.size()) {
        paint_order_.resize(widgets_.size());
        for (std::size_t i = 0; i < widgets_.size(); ++i) {
            paint_order_[i] = i;
        }
    }
}

void ScpWindow::translate_subtree_node(const ScpNode& node, LogicalPoint delta) {
    if (delta.x == 0 && delta.y == 0) {
        return;
    }
    if (Widget* widget = mutable_widget_for_node(&node); widget != nullptr) {
        widget->translate(delta);
    }
    for (const ScpNode& child : node.children) {
        translate_subtree_node(child, delta);
    }
}

LocalRadioGroup* ScpWindow::add_local_radio_group(std::vector<Widget*> members,
    int default_index, LocalRadioGroup::Style style, bool allow_uncheck,
    bool select_on_press) {
    auto group = std::make_unique<LocalRadioGroup>(std::move(members), default_index,
        style, allow_uncheck, select_on_press);
    LocalRadioGroup* result = group.get();
    local_radio_groups_.push_back(std::move(group));
    return result;
}

LocalRadioGroup* ScpWindow::add_local_radio_group_by_code(
    std::string_view parent_name, std::string_view code, int default_index,
    LocalRadioGroup::Style style) {
    const ScpNode* parent_node = nullptr;
    if (parent_name.empty()) {
        if (!document_.windows.empty()) {
            parent_node = &document_.windows.front();
        }
    } else {
        std::function<const ScpNode*(const ScpNode*)> find_named =
            [&](const ScpNode* node) -> const ScpNode* {
                if (const std::string* name = node->property("NAME");
                    name != nullptr && scp_unquote(*name) == parent_name) {
                    return node;
                }
                for (const ScpNode& child : node->children) {
                    if (const ScpNode* hit = find_named(&child); hit != nullptr) {
                        return hit;
                    }
                }
                return nullptr;
            };
        for (const ScpNode& root : document_.windows) {
            if ((parent_node = find_named(&root)) != nullptr) {
                break;
            }
        }
    }
    if (parent_node == nullptr) {
        return nullptr;
    }
    std::vector<Widget*> members;
    for (const ScpNode& child : parent_node->children) {
        Widget* widget = mutable_widget_for_node(&child);
        if (widget == nullptr || widget->type() != WidgetType::button
            || widget->node().kind != "WINDOW") {
            continue;
        }
        for (const UiMessage& m : collect_messages(*widget, "FSM_BTN_MSG")) {
            if (m.code == code) {
                members.push_back(widget);
                break;
            }
        }
    }
    if (members.size() < 2) {
        return nullptr;
    }
    return add_local_radio_group(std::move(members), default_index, style);
}

bool ScpWindow::set_widget_skin(Widget* target, std::string_view path) {
    if (target == nullptr || path.empty() || widgets_.empty()) {
        return false;
    }
    if (target < widgets_.data() || target >= widgets_.data() + widgets_.size()) {
        return false;
    }
    std::string normalized(path);
    std::replace(normalized.begin(), normalized.end(), '\\', '/');
    try {
        load_image_path(*target, normalized, WidgetImageState::normal);
    } catch (const std::exception&) {
        return false;
    }
    return target->image(WidgetImageState::normal) != nullptr;
}

void ScpWindow::set_widget_draw_hook(Widget* widget, WidgetDrawHook hook) {
    if (widget == nullptr || widgets_.empty()
        || widget < widgets_.data()
        || widget >= widgets_.data() + widgets_.size()) {
        return;
    }
    if (hook) {
        widget_draw_hooks_[widget] = std::move(hook);
    } else {
        widget_draw_hooks_.erase(widget);
    }
}

void ScpWindow::set_widget_mouse_passthrough(Widget* widget, bool passthrough) {
    if (widget == nullptr || widgets_.empty()
        || widget < widgets_.data()
        || widget >= widgets_.data() + widgets_.size()) {
        return;
    }
    if (passthrough) {
        mouse_passthrough_widgets_.insert(widget);
    } else {
        mouse_passthrough_widgets_.erase(widget);
    }
}

void ScpWindow::set_widget_drag_bubble(Widget* widget, bool bubble) {
    if (widget == nullptr || widgets_.empty()
        || widget < widgets_.data()
        || widget >= widgets_.data() + widgets_.size()) {
        return;
    }
    if (!bubble) {
        drag_no_bubble_widgets_.insert(widget);
    } else {
        drag_no_bubble_widgets_.erase(widget);
    }
}

void ScpWindow::load_image_path(
    Widget& widget, std::string path, WidgetImageState state) {
    if (path.empty()) {
        return;
    }
    if (profile_ != nullptr) {
        ++profile_->images;
    }
    try {
        std::vector<std::byte> data;
        auto stage_start = ProfileClock::now();
        try {
            data = resources_.bytes(path);
        } catch (const std::exception&) {
            if (path.starts_with("ui/") || path.starts_with("ui\\")) {
                data = resources_.bytes(path.substr(3));
            } else {
                throw;
            }
        }
        if (profile_ != nullptr) {
            profile_->resource_read_ms += profile_ms(stage_start);
        }
        if (data.size() >= 2 && data[0] == std::byte{'N'}
            && data[1] == std::byte{'Z'}) {
            stage_start = ProfileClock::now();
            data = NzDecoder::decode(data);
            if (profile_ != nullptr) {
                profile_->nz_decode_ms += profile_ms(stage_start);
            }
        }
        const std::string normalized = lower(path);
        const bool wic = !normalized.ends_with(".a16") && !normalized.ends_with(".apg")
            && !normalized.ends_with(".tga");
        stage_start = ProfileClock::now();
        if (state == WidgetImageState::normal && normalized.ends_with(".apg")) {
            ApgAnimation animation = ApgDecoder::decode(data);
            if (profile_ != nullptr) {
                profile_->proprietary_decode_ms += profile_ms(stage_start);
            }
            if (animation.frames.empty()) {
                throw std::invalid_argument("APG button has no frames");
            }
            if (animation.frames.size() == 4) {
                constexpr WidgetImageState apg_states[] = {
                    WidgetImageState::normal, WidgetImageState::hover,
                    WidgetImageState::pressed, WidgetImageState::disabled,
                };
                for (std::size_t index = 0; index < animation.frames.size(); ++index) {
                    widget.set_image(apg_states[index],
                        std::move(animation.frames[index].image));
                }
            } else {
                // Animated/non-button APGs retain the established first-frame
                // normal image and Widget's normal-image state fallback.
                widget.set_image(WidgetImageState::normal,
                    std::move(animation.frames.front().image));
            }
            return;
        }
        Image image = decoder_(path, data);
        if (profile_ != nullptr) {
            (wic ? profile_->wic_decode_ms : profile_->proprietary_decode_ms)
                += profile_ms(stage_start);
        }
        widget.set_image(state, std::move(image));
    } catch (const std::exception& error) {
        diagnostics_.push_back("Resource error: file=" + widget.source_file()
            + " control=" + widget.name() + " path=" + path + ": " + error.what());
    }
}

const Widget* ScpWindow::find_widget(std::string_view name) const {
    const auto found = std::find_if(widgets_.begin(), widgets_.end(),
        [&](const Widget& widget) { return widget.name() == name; });
    return found == widgets_.end() ? nullptr : &*found;
}

Widget* ScpWindow::find_widget(std::string_view name) {
    const auto found = std::find_if(widgets_.begin(), widgets_.end(),
        [&](const Widget& widget) { return widget.name() == name; });
    return found == widgets_.end() ? nullptr : &*found;
}

WidgetBehavior* ScpWindow::behavior_for_node(const ScpNode* node) {
    const auto found = behaviors_.find(node);
    return found == behaviors_.end() ? nullptr : found->second.get();
}

void ScpWindow::index_parent_nodes(const ScpNode& node) {
    for (const ScpNode& child : node.children) {
        parent_nodes_.emplace(&child, &node);
        index_parent_nodes(child);
    }
}

WidgetBehavior* ScpWindow::routing_behavior_for(const Widget* widget) {
    if (widget == nullptr) {
        return nullptr;
    }
    const ScpNode* node = &widget->node();
    while (node != nullptr) {
        if (WidgetBehavior* behavior = behavior_for_node(node)) {
            return behavior;
        }
        const auto parent = parent_nodes_.find(node);
        node = parent == parent_nodes_.end() ? nullptr : parent->second;
    }
    return nullptr;
}

WidgetBehavior* ScpWindow::behavior_for(std::string_view name) {
    Widget* widget = find_widget(name);
    return widget == nullptr ? nullptr : behavior_for_node(&widget->node());
}

RichEdit* ScpWindow::focused_richedit() {
    if (focused_edit_ == nullptr || !focused_edit_->enabled()) {
        return nullptr;
    }
    WidgetBehavior* behavior = behavior_for_node(&focused_edit_->node());
    if (behavior == nullptr || dynamic_cast<RichEdit*>(behavior) == nullptr) {
        return nullptr;
    }
    return static_cast<RichEdit*>(behavior);
}

void ScpWindow::set_focus(const Widget* widget) {
    if (focused_edit_ == widget) {
        return;
    }
    if (RichEdit* current = focused_richedit(); current != nullptr) {
        current->ime_cancel();
        current->set_focus(false);
    }
    focused_edit_ = widget;
    if (RichEdit* next = focused_richedit(); next != nullptr) {
        next->set_focus(true);
    }
}

void ScpWindow::set_chat_model(const ChatModel* model) {
    for (auto& [node, behavior] : behaviors_) {
        if (ListViewEx* view = dynamic_cast<ListViewEx*>(behavior.get());
            view != nullptr) {
            view->bind_model(model);
        }
    }
}

Widget* ScpWindow::mutable_widget_for_node(const ScpNode* node) {
    const auto found = node_widgets_.find(node);
    if (found == node_widgets_.end() || found->second == nullptr) {
        return nullptr;
    }
    const Widget* target = found->second;
    const std::size_t index = static_cast<std::size_t>(target - widgets_.data());
    return index < widgets_.size() ? &widgets_[index] : nullptr;
}

bool ScpWindow::set_widget_bounds(std::string_view name, LogicalRect bounds) {
    Widget* root = find_widget(name);
    if (root == nullptr) {
        return false;
    }
    const LogicalPoint delta{bounds.x - root->bounds().x,
        bounds.y - root->bounds().y};
    std::function<void(const ScpNode&)> walk = [&](const ScpNode& node) {
        if (Widget* widget = mutable_widget_for_node(&node);
            widget != nullptr) {
            widget->translate(delta);
        }
        for (const ScpNode& child : node.children) {
            walk(child);
        }
    };
    walk(root->node());
    root->set_size(bounds.width, bounds.height);
    return true;
}

bool ScpWindow::set_widget_subtree_visible(std::string_view name, bool visible) {
    return set_subtree_visible_node(find_widget(name), visible);
}

bool ScpWindow::bring_widget_to_front(const Widget* widget) {
    if (widget == nullptr || widget < widgets_.data()
        || widget >= widgets_.data() + widgets_.size()) {
        return false;
    }
    const std::size_t target = static_cast<std::size_t>(widget - widgets_.data());
    const auto it = std::find(paint_order_.begin(), paint_order_.end(), target);
    if (it == paint_order_.end()) {
        return false;
    }
    paint_order_.erase(it);
    paint_order_.push_back(target);
    return true;
}

bool ScpWindow::set_root_visible(bool visible) {
    if (widgets_.empty()) {
        return false;
    }
    return set_subtree_visible_node(&widgets_.front(), visible);
}

bool ScpWindow::root_visible() const noexcept {
    return !widgets_.empty() && widgets_.front().visible();
}

bool ScpWindow::set_subtree_visible_node(Widget* root, bool visible) {
    if (root == nullptr) {
        return false;
    }
    std::function<void(const ScpNode&, bool, bool)> walk =
        [&](const ScpNode& node, bool is_root, bool parent_visible) {
            Widget* widget = mutable_widget_for_node(&node);
            if (widget == nullptr) {
                return;
            }
            if (is_root) {
                widget->set_visible(visible);
            } else {
                widget->set_parent_visible(parent_visible);
            }
            // Hidden-at-build subtrees (chatmain_barwnd ships with HIDE=1)
            // never had their images loaded; load them on first effective
            // show, while leaving each child's own runtime state untouched.
            if (widget->visible() && widget->image() == nullptr) {
                load_image(*widget);
            }
            size_rectless_widget_from_image(*widget);
            for (const ScpNode& child : node.children) {
                walk(child, false, widget->visible());
            }
        };
    walk(root->node(), true, true);
    return true;
}

bool ScpWindow::set_widget_client_rect(std::string_view name, LogicalRect rect) {
    Widget* widget = find_widget(name);
    if (widget == nullptr) {
        return false;
    }
    widget->set_client_rect(rect);
    return true;
}

Widget* ScpWindow::local_target_widget(const Widget& source,
    std::string_view name, bool parent_search) {
    if (parent_search) {
        auto it = parent_nodes_.find(&source.node());
        while (it != parent_nodes_.end()) {
            Widget* candidate = mutable_widget_for_node(it->second);
            if (candidate != nullptr && candidate->name() == name) {
                return candidate;
            }
            it = parent_nodes_.find(it->second);
        }
    }
    return find_widget(name);
}

void ScpWindow::execute_local_message(const Widget& source,
    const UiMessage& message) {
    Widget* target = local_target_widget(source, message.code,
        message.parent_search);
    if (target == nullptr) {
        return;
    }
    if (message.local_action == UiLocalAction::toggle) {
        set_subtree_visible_node(target, !target->visible());
    } else if (message.local_action == UiLocalAction::show) {
        set_subtree_visible_node(target, true);
    } else if (message.local_action == UiLocalAction::hide) {
        set_subtree_visible_node(target, false);
    }
}

void ScpWindow::deliver_messages(const Widget& source,
    const std::vector<UiMessage>& outgoing, int trigger_value) {
    if (outgoing.empty()) {
        return;
    }
    // A handler may destroy this window mid-dispatch; copy the bus reference
    // into a local so the remaining messages still dispatch safely.
    MessageBus& bus = messages_;
    for (const UiMessage& message : outgoing) {
        // Declaration value -1 (or other negative filter) is a wildcard;
        // non-negative declaration values must match the trigger value
        // (1 left button, 2 right button).
        if (trigger_value >= 0 && message.value >= 0
            && message.value != trigger_value) {
            continue;
        }
        if (message.local_action != UiLocalAction::none) {
            execute_local_message(source, message);
        } else {
            bus.dispatch(message);
        }
    }
}

bool ScpWindow::deliver_item_messages(const Widget& source,
    const std::vector<UiMessage>& outgoing, int item_index) {
    if (outgoing.empty()) {
        // Native FSImgList message gate 0x8d4ec0 defaults to true (+0x354=1)
        // when FSM_IMAGELIST is not declared.
        return true;
    }
    MessageBus& bus = messages_;
    bool all_ok = true;
    for (const UiMessage& message : outgoing) {
        if (message.value >= 0 && message.value != item_index) {
            continue;
        }
        if (message.local_action != UiLocalAction::none) {
            execute_local_message(source, message);
            continue;
        }
        UiMessage copy = message;
        copy.item_index = item_index;
        if (!bus.dispatch(copy)) {
            all_ok = false;
        }
    }
    return all_ok;
}

void ScpWindow::handle_imglist_press(Widget& widget, LogicalPoint point) {
    auto* list = dynamic_cast<ImageList*>(behavior_for_node(&widget.node()));
    if (list == nullptr || !widget.enabled()) {
        return;
    }
    const int hit_index = list->item_index_at(point);
    // Native 0x8d8a10 gate: hit item, empty list, or ALWAYSSEL=0 allows press.
    if (hit_index >= 0 || list->item_count() == 0 || !list->always_select()) {
        if (deliver_item_messages(widget,
                collect_messages(widget, "FSM_IMAGELIST"), hit_index)) {
            const int before = list->selected_index();
            list->select(hit_index);
            if (list->selected_index() != before) {
                // Native SetSel (0x8d5520) emits FSM_LIST_SELECTED (0x10) with
                // the new index (or -1 when deselecting on blank space).
                deliver_item_messages(widget,
                    collect_messages(widget, "FSM_LIST_SELECTED"),
                    list->selected_index());
            }
        }
    }
}

bool ScpWindow::deliver_native_message(const Widget& source,
    const std::vector<UiMessage>& outgoing, int native_value, int item_index) {
    if (outgoing.empty()) {
        return true;
    }
    MessageBus& bus = messages_;
    bool all_ok = true;
    for (const UiMessage& message : outgoing) {
        if (message.value >= 0 && message.value != native_value) {
            continue;
        }
        if (message.local_action != UiLocalAction::none) {
            execute_local_message(source, message);
            continue;
        }
        UiMessage copy = message;
        copy.item_index = item_index;
        copy.event_value = native_value;
        if (!bus.dispatch(copy)) {
            all_ok = false;
        }
    }
    return all_ok;
}

void ScpWindow::flush_behavior_notices(WidgetBehavior* behavior) {
    if (behavior == nullptr) {
        return;
    }
    if (auto* bar = dynamic_cast<ScrollControl*>(behavior)) {
        sync_bar_to_lists(*bar);
    } else if (behavior->supports_linked_scroll()) {
        sync_linked_scrollbars();
    }
    const std::vector<ControlNotice> notices = behavior->take_notices();
    if (notices.empty()) {
        return;
    }
    const Widget* owner = behavior->owner_widget();
    if (owner == nullptr) {
        return;
    }
    struct PendingDelivery {
        const Widget* source;
        std::vector<UiMessage> messages;
        int native_value;
        int item_index;
    };
    std::vector<PendingDelivery> batches;
    batches.reserve(notices.size());
    for (const ControlNotice& notice : notices) {
        batches.push_back({owner, collect_messages(*owner, notice.type),
            notice.native_value, notice.item_index});
    }
    for (const PendingDelivery& batch : batches) {
        if (batch.source != nullptr) {
            deliver_native_message(*batch.source, batch.messages,
                batch.native_value, batch.item_index);
        }
    }
}

RadioGroup* ScpWindow::radio_group_for_child(const Widget* widget) {
    if (widget == nullptr) {
        return nullptr;
    }
    const auto parent = parent_nodes_.find(&widget->node());
    const ScpNode* node = parent == parent_nodes_.end() ? nullptr : parent->second;
    while (node != nullptr) {
        if (WidgetBehavior* b = behavior_for_node(node)) {
            if (auto* group = dynamic_cast<RadioGroup*>(b)) return group;
        }
        const auto it = parent_nodes_.find(node);
        node = it == parent_nodes_.end() ? nullptr : it->second;
    }
    return nullptr;
}

void ScpWindow::handle_checkbox_click(CheckBox& box) {
    Widget* target = mutable_widget_for_node(&box.widget().node());
    if (target == nullptr || !target->enabled()) {
        return;
    }
    // Native FSCheckBox (0x8e15a0): when FSM_CHECKBOX_CHECK (0x20) is
    // registered on the control, emit the desired next check state and let
    // the owner set it; otherwise flip local bit 0 and emit FSM_CHECKBOX.
    std::vector<UiMessage> check_out = collect_messages(
        *target, "FSM_CHECKBOX_CHECK");
    if (!check_out.empty()) {
        const int desired = target->checked() ? 0 : 1;
        deliver_messages(*target, check_out, desired);
        return;
    }
    target->set_checked(!target->checked());
    const std::vector<UiMessage> notify = collect_messages(*target, "FSM_CHECKBOX");
    if (!notify.empty()) {
        deliver_messages(*target, notify, 0);
    }
}

void ScpWindow::dispatch_messages(
    const Widget& widget, std::string_view type, int value) {
    deliver_messages(widget, collect_messages(widget, type), value);
}

void ScpWindow::build_behaviors() {
    for (const Widget& widget : widgets_) {
        node_widgets_.emplace(&widget.node(), &widget);
    }
    for (Widget& widget : widgets_) {
        switch (widget.type()) {
        case WidgetType::check_box:
            behaviors_.emplace(&widget.node(), std::make_unique<CheckBox>(widget));
            break;
        case WidgetType::rate_bar:
            behaviors_.emplace(&widget.node(), std::make_unique<RateBar>(widget));
            break;
        case WidgetType::spin: {
            Widget* dec = nullptr;
            Widget* inc = nullptr;
            Widget* edit_part = nullptr;
            bool seen_dec = false;
            for (const ScpNode& child : widget.node().children) {
                const std::string ct = lower(child.type);
                if (ct == "button") {
                    Widget* cw = mutable_widget_for_node(&child);
                    if (!seen_dec) { dec = cw; seen_dec = true; }
                    else if (inc == nullptr) inc = cw;
                } else if (ct == "edit" && edit_part == nullptr) {
                    edit_part = mutable_widget_for_node(&child);
                }
            }
            behaviors_.emplace(&widget.node(),
                std::make_unique<Spin>(widget, dec, inc, edit_part));
            break;
        }
        case WidgetType::scroll: {
            // SCROLL children owned by LISTVIEWEX or COMBOBOX stay owned by those
            // existing behaviors (keeps chat thumb routing and dropdown intact).
            bool owned_by_existing = false;
            auto pit = parent_nodes_.find(&widget.node());
            const ScpNode* anc = pit == parent_nodes_.end() ? nullptr : pit->second;
            while (anc != nullptr) {
                const std::string at = lower(anc->type);
                if (at == "listviewex" || at == "combobox") { owned_by_existing = true; break; }
                if (behavior_for_node(anc) != nullptr) break;
                const auto next = parent_nodes_.find(anc);
                anc = next == parent_nodes_.end() ? nullptr : next->second;
            }
            if (owned_by_existing) break;
            Widget* dec = nullptr;
            Widget* inc = nullptr;
            Widget* thumb = nullptr;
            bool seen_dec = false;
            for (const ScpNode& child : widget.node().children) {
                const std::string ct = lower(child.type);
                if (ct == "button") {
                    Widget* cw = mutable_widget_for_node(&child);
                    if (!seen_dec) { dec = cw; seen_dec = true; }
                    else if (inc == nullptr) inc = cw;
                } else if (ct == "twostbtn" && thumb == nullptr) {
                    thumb = mutable_widget_for_node(&child);
                }
            }
            behaviors_.emplace(&widget.node(),
                std::make_unique<ScrollControl>(widget, dec, inc, thumb));
            break;
        }
        case WidgetType::list_view:
            behaviors_.emplace(&widget.node(), std::make_unique<ListView>(widget));
            break;
        case WidgetType::txt_list:
            behaviors_.emplace(&widget.node(), std::make_unique<TxtList>(widget));
            break;
        case WidgetType::rich_text:
            behaviors_.emplace(&widget.node(), std::make_unique<RichText>(widget));
            break;
        case WidgetType::tree_view:
            behaviors_.emplace(&widget.node(), std::make_unique<TreeView>(widget));
            break;
        case WidgetType::radio_group: {
            std::vector<Widget*> kids;
            for (const ScpNode& child : widget.node().children) {
                if (lower(child.type) == "checkbox") {
                    if (Widget* cw = mutable_widget_for_node(&child)) kids.push_back(cw);
                }
            }
            behaviors_.emplace(&widget.node(),
                std::make_unique<RadioGroup>(widget, std::move(kids)));
            break;
        }
        case WidgetType::image_list: {
            ResourceProvider* resources = &resources_;
            ImageDecoder decoder = decoder_;
            ImageList::Loader loader = [resources, decoder](const std::string& path)
                -> std::optional<Image> {
                try {
                    std::vector<std::byte> data;
                    try {
                        data = resources->bytes(path);
                    } catch (const std::exception&) {
                        if (path.starts_with("ui/") || path.starts_with("ui\\")) {
                            data = resources->bytes(path.substr(3));
                        } else {
                            throw;
                        }
                    }
                    if (data.size() >= 2 && data[0] == std::byte{'N'}
                        && data[1] == std::byte{'Z'}) {
                        data = NzDecoder::decode(data);
                    }
                    Image image = decoder(path, data);
                    if (image.width == 0 || image.height == 0) {
                        return std::nullopt;
                    }
                    return image;
                } catch (const std::exception&) {
                    return std::nullopt;
                }
            };
            behaviors_.emplace(&widget.node(),
                std::make_unique<ImageList>(widget, std::move(loader)));
            break;
        }
        case WidgetType::list_view_ex: {
            auto view = std::make_unique<ListViewEx>(widget);
            for (const ScpNode& child : widget.node().children) {
                if (lower(child.type) != "scroll") {
                    continue;
                }
                const Widget* scroll = node_widgets_.at(&child);
                const Widget* thumb = nullptr;
                for (const ScpNode& part : child.children) {
                    if (lower(part.type) == "twostbtn") {
                        thumb = node_widgets_.at(&part);
                        break;
                    }
                }
                view->attach_scroll(scroll, thumb);
                break;
            }
            behaviors_.emplace(&widget.node(), std::move(view));
            break;
        }
        case WidgetType::rich_edit:
            behaviors_.emplace(&widget.node(), std::make_unique<RichEdit>(widget));
            break;
        case WidgetType::combo_box: {
            const Widget* drop_list = nullptr;
            const Widget* edit_part = nullptr;
            for (const ScpNode& child : widget.node().children) {
                const std::string child_type = lower(child.type);
                if (child_type == "txtlist") {
                    drop_list = node_widgets_.at(&child);
                } else if (child_type == "edit") {
                    edit_part = node_widgets_.at(&child);
                }
            }
            if (drop_list != nullptr && drop_list->visible()
                && drop_list->image() == nullptr) {
                // Generic TXTLIST is unsupported, but a ComboBox owns and
                // renders this fixedpart's declared popup skin.
                load_image(*mutable_widget_for_node(&drop_list->node()));
            }
            behaviors_.emplace(&widget.node(),
                std::make_unique<ComboBox>(widget, drop_list, edit_part));
            break;
        }
        default:
            break;
        }
    }
    init_scroll_links();
    sync_linked_scrollbars();
}

void ScpWindow::init_scroll_links() {
    scroll_links_.clear();
    for (Widget& widget : widgets_) {
        WidgetBehavior* b = behavior_for_node(&widget.node());
        auto* bar = dynamic_cast<ScrollControl*>(b);
        if (bar == nullptr) continue;
        const auto pit = parent_nodes_.find(&widget.node());
        const ScpNode* anc = pit == parent_nodes_.end() ? nullptr : pit->second;
        while (anc != nullptr) {
            if (WidgetBehavior* ab = behavior_for_node(anc)) {
                if (ab->supports_linked_scroll()) {
                    scroll_links_.emplace_back(bar, ab);
                }
                break;
            }
            const auto next = parent_nodes_.find(anc);
            anc = next == parent_nodes_.end() ? nullptr : next->second;
        }
    }
}

void ScpWindow::sync_linked_scrollbars() {
    for (const auto& [bar, list] : scroll_links_) {
        if (bar == nullptr || list == nullptr) continue;
        const int max_off = std::max(0, list->linked_max_scroll_offset());
        bar->set_range(0, max_off);
        bar->set_value_clamped(list->linked_scroll_offset());
        Widget* bar_w = mutable_widget_for_node(&bar->widget().node());
        if (bar_w != nullptr) {
            if (auto* lv = dynamic_cast<ListView*>(list)) {
                // Native ListView SHOWVERSC relayout 0x8d2470:
                // 0 = always hide scrollbar, 1 = always show, 2 = show iff overflow.
                const int policy = lv->show_versc();
                const bool show = policy == 0 ? false : (policy == 1 ? true : max_off > 0);
                if (bar_w->visible() != show) set_subtree_visible_node(bar_w, show);
            }
        }
        bar->place_parts();
    }
}

void ScpWindow::sync_bar_to_lists(ScrollControl& bar) {
    bool linked = false;
    for (const auto& [b, list] : scroll_links_) {
        if (b != &bar || list == nullptr) continue;
        linked = true;
        list->set_linked_scroll_offset(bar.value());
    }
    if (linked) {
        for (const auto& [b, list] : scroll_links_) {
            if (b != &bar || list == nullptr) continue;
            bar.set_range(0, std::max(0, list->linked_max_scroll_offset()));
            bar.set_value_clamped(list->linked_scroll_offset());
        }
        bar.place_parts();
    }
}

std::vector<LogicalRect> ScpWindow::input_regions() const {
    std::vector<LogicalRect> result;
    for (const Widget& widget : widgets_) {
        if (widget.intercepts_input()) {
            const LogicalRect bounds = widget.hit_bounds();
            if (bounds.width > 0 && bounds.height > 0) {
                result.push_back(bounds);
            }
        }
    }
    return result;
}

std::optional<std::size_t> ScpWindow::hit_test(LogicalPoint point) const {
    // Native TRANSMSG=1 (flag 0x2000 via handler 0x8f2370 -> 0x8b5d60 in
    // 1.50.45): WIN containers (and decorative static backgrounds) pass
    // LButtonDown through when no child consumes (LButtonDown 0x8b7280).
    // TOPMOST (0x8b5d20 flag 0x1000) and SETZORDER (0x8b0bc0 field +0x3c,
    // default 1000 set at 0x8b083c) on non-container controls
    // elevate them above default controls. Equal priorities keep this
    // client's established reverse declaration order (later sibling on top).
    std::optional<std::size_t> best;
    bool best_topmost = false;
    int best_zorder = 1000;
    bool best_window_container = true;
    for (std::size_t index = widgets_.size(); index > 0; --index) {
        const Widget& widget = widgets_[index - 1];
        const bool is_win = widget.type() == WidgetType::window;
        // Native FSWindow slot 7 (0x8b3fa0 -> 0x8b7e10 rect hit) hits inside a
        // CANDRAG window's RECT even without BMP; a click on such background
        // starts/lands on the popup rather than falling through to toolbar.
        const bool candrag_win = is_win && widget.visible() && widget.supported()
            && ctl_detail::parse_bool_prop(widget.node(), "CANDRAG", false);
        if (mouse_passthrough_widgets_.find(&widget)
                != mouse_passthrough_widgets_.end()) {
            continue;
        }
        if ((!widget.intercepts_input() && !candrag_win)
            || !widget.hit_bounds().contains(point)) {
            continue;
        }
        const bool is_container = is_win || widget.type() == WidgetType::static_text;
        if (ctl_detail::parse_bool_prop(widget.node(), "NONEWIN", false)) {
            // NONEWIN (handler 0x8f27f0 -> slot 17 0x402c70 sets +0x38) skips
            // point-hit (slot 7 0x8b3fa0 checks +0x38) and HandleMessage (0x8b6ad0).
            continue;
        }
        if (is_container
            && ctl_detail::parse_bool_prop(widget.node(), "TRANSMSG", false)) {
            continue;
        }
        const bool topmost = !is_container
            && ctl_detail::parse_bool_prop(widget.node(), "TOPMOST", false);
        const int zorder = is_container ? 1000
            : ctl_detail::parse_int_prop(widget.node(), "SETZORDER", 1000);
        const bool win_container = is_win;
        bool higher = false;
        if (!best.has_value()) {
            higher = true;
        } else if (topmost != best_topmost) {
            higher = topmost;
        } else if (zorder != best_zorder) {
            higher = zorder > best_zorder;
        } else if (win_container != best_window_container) {
            // Interactive controls above plain WIN background containers at
            // equal Z priority (close/action buttons over group background).
            higher = !win_container;
        }
        if (higher) {
            best = index - 1;
            best_topmost = topmost;
            best_zorder = zorder;
            best_window_container = win_container;
        }
    }
    return best;
}

std::vector<UiMessage> ScpWindow::collect_messages(
    const Widget& widget, std::string_view type) const {
    std::vector<UiMessage> result;
    for (const auto& [key, value] : widget.node().properties) {
        if (!is_message_property(key)) {
            continue;
        }
        const auto declaration = parse_property_message(key, value, &document_.defines);
        if (!declaration.has_value() || declaration->type != type) {
            continue;
        }
        result.push_back(to_ui_message(widget, *declaration));
    }
    return result;
}

std::vector<UiMessage> ScpWindow::message_declarations() const {
    std::vector<UiMessage> result;
    for (const Widget& widget : widgets_) {
        for (const auto& [key, value] : widget.node().properties) {
            if (!is_message_property(key)) {
                continue;
            }
            const auto declaration = parse_property_message(key, value, &document_.defines);
            if (!declaration.has_value()) {
                continue;
            }
            result.push_back(to_ui_message(widget, *declaration));
        }
    }
    return result;
}

std::optional<std::string> ScpWindow::hovered_tooltip() const {
    if (!hovered_.has_value() || *hovered_ >= widgets_.size()) {
        return std::nullopt;
    }
    const Widget& widget = widgets_[*hovered_];
    if (!widget.visible() || !widget.enabled() || !widget.tooltip_enabled()) {
        return std::nullopt;
    }
    const auto behavior_it = behaviors_.find(&widget.node());
    if (behavior_it != behaviors_.end() && behavior_it->second != nullptr) {
        if (const auto item_tip = behavior_it->second->item_tooltip();
            item_tip.has_value()) {
            return item_tip;
        }
    }
    const ScpNode* node = &widget.node();
    while (node != nullptr) {
        if (const std::string* value = node->property("TIPS")) {
            std::string text = scp_unquote(*value);
            for (std::size_t escape = 0;
                 (escape = text.find("\\n", escape)) != std::string::npos;
                 ++escape) {
                text.replace(escape, 2, "\n");
            }
            if (!text.empty()) {
                return text;
            }
        }
        const auto parent = parent_nodes_.find(node);
        node = parent == parent_nodes_.end() ? nullptr : parent->second;
    }
    return std::nullopt;
}

bool ScpWindow::handle_event(const WindowEvent& event) {
    using Type = WindowEvent::Type;
    if (event.type == Type::input_cancelled) {
        pressed_.reset();
        window_dragging_ = false;
        window_drag_root_ = nullptr;
        radio_press_group_ = nullptr;
        if (active_behavior_ != nullptr) {
            active_behavior_->on_cancelled();
            active_behavior_ = nullptr;
        }
        return false;
    }
    // Key and text events carry no position; only the focused editor may
    // consume them so map navigation and other widgets never see them.
    if (event.type == Type::key_down || event.type == Type::key_up
        || event.type == Type::text_input || event.type == Type::ime_begin
        || event.type == Type::ime_composition || event.type == Type::ime_commit
        || event.type == Type::ime_cancel) {
        RichEdit* edit = focused_richedit();
        if (edit == nullptr) {
            return false;
        }
        switch (event.type) {
        case Type::key_down:
            edit->apply_key(event.key);
            dispatch_messages(*focused_edit_, "FSM_KEY_DOWN", -1);
            break;
        case Type::text_input:
            edit->insert_text(event.text);
            break;
        case Type::ime_begin:
            edit->ime_begin();
            break;
        case Type::ime_composition:
            edit->ime_update(event.text);
            break;
        case Type::ime_commit:
            edit->ime_commit(event.text);
            break;
        case Type::ime_cancel:
            edit->ime_cancel();
            break;
        default:
            break;
        }
        return true;
    }
    if (!event.logical_position.has_value()) {
        return false;
    }
    const LogicalPoint point = *event.logical_position;
    last_mouse_position_ = point;

    // An open combo box dropdown owns the click before regular hit testing:
    // a row click selects, a click anywhere else just closes the popup. The
    // matching button release is swallowed as part of the same popup click.
    if (event.type == Type::left_button_down) {
        for (auto& [node, behavior] : behaviors_) {
            ComboBox* combo = dynamic_cast<ComboBox*>(behavior.get());
            if (combo == nullptr || !combo->dropdown_visible()) {
                continue;
            }
            if (!combo->widget().enabled()) {
                // A combo disabled at runtime closes its open popup; nothing
                // may be selected from it while disabled.
                combo->close_dropdown();
                continue;
            }
            popup_click_ = true;
            if (const auto index = combo->item_at(point); index.has_value()) {
                const bool selected = combo->select(*index);
                combo->close_dropdown();
                if (selected) {
                    dispatch_messages(combo->widget(), "FSM_COMBOBOX_SELECTED", -1);
                }
                return true;
            }
            combo->close_dropdown();
            return true;
        }
    }
    if (event.type == Type::left_button_up && popup_click_) {
        popup_click_ = false;
        return true;
    }

    const auto hit = hit_test(point);
    WidgetBehavior* behavior =
        hit.has_value() ? routing_behavior_for(&widgets_[*hit]) : nullptr;
    if (event.type == Type::left_button_down) {
        pressed_.reset();
        if (active_behavior_ != nullptr) {
            active_behavior_->on_cancelled();
            active_behavior_ = nullptr;
        }
        // A combo is a transient selector for the current edit, not a new
        // text-focus target. Keep an existing RICHEDIT focus while its button
        // or another fixedpart opens the picker; ordinary controls (including
        // LISTVIEWEX) still cancel editing focus as before.
        if (dynamic_cast<ComboBox*>(behavior) == nullptr) {
            set_focus(hit.has_value()
                    && widgets_[*hit].type() == WidgetType::rich_edit
                    && widgets_[*hit].enabled()
                ? &widgets_[*hit] : nullptr);
        }
        // Keep visual press state on the actual fixedpart hit even when its
        // ancestor behavior owns the logical action (COMBOBOX button parts).
        if (hit.has_value() && widgets_[*hit].enabled()) {
            pressed_ = hit;
            hovered_ = hit;
        }
        if (behavior != nullptr && behavior->on_left_down(point)) {
            active_behavior_ = behavior;
        }
        if (behavior != nullptr) {
            flush_behavior_notices(behavior);
        }
        radio_press_group_ = nullptr;
        // Native CANDRAG (flag 0x10 via parser key 0x6f handler 0x8f2330 ->
        // 0x8b6070): when no child consumed LButtonDown (0x8b7280 checks
        // [esp+0x20] child-consumed flag and CANDRAG flag 0x10 at 0x8b754a), the
        // CANDRAG window itself latches drag flag 0x20 and anchor (+0x140/+0x144).
        // Unconsumed press bubbles through inner WIN/static backgrounds to the
        // nearest CANDRAG window ancestor (buttons/edits/combos do not bubble).
        if (active_behavior_ == nullptr && hit.has_value()
            && widgets_[*hit].enabled()
            && drag_no_bubble_widgets_.find(&widgets_[*hit])
                == drag_no_bubble_widgets_.end()
            && (widgets_[*hit].type() == WidgetType::window
                || widgets_[*hit].type() == WidgetType::static_text)) {
            const ScpNode* node = &widgets_[*hit].node();
            while (node != nullptr) {
                Widget* candidate = mutable_widget_for_node(node);
                if (candidate != nullptr && candidate->enabled()
                    && candidate->visible()
                    && candidate->type() == WidgetType::window
                    && ctl_detail::parse_bool_prop(candidate->node(), "CANDRAG", false)) {
                    window_dragging_ = true;
                    window_drag_root_ = candidate;
                    window_drag_last_ = point;
                    pressed_.reset();
                    hovered_.reset();
                    return true;
                }
                const auto parent = parent_nodes_.find(node);
                node = parent == parent_nodes_.end() ? nullptr : parent->second;
            }
        }
        if (hit.has_value() && widgets_[*hit].enabled()) {
            Widget* hit_widget = &widgets_[*hit];
            for (const auto& group : local_radio_groups_) {
                const int member_index = group->index_of(hit_widget);
                if (member_index >= 0) {
                    if (group->select_on_press()) {
                        group->select(member_index, true);
                    } else {
                        radio_press_group_ = group.get();
                    }
                    break;
                }
            }
        }
        if (hit.has_value() && widgets_[*hit].enabled()) {
            if (widgets_[*hit].type() == WidgetType::image_list) {
                handle_imglist_press(widgets_[*hit], point);
            }
            dispatch_messages(widgets_[*hit], "FSM_MOUSE_DOWN", 1);
            return true;
        }
        return hit.has_value();
    }
    if (event.type == Type::left_button_up) {
        // Native LButtonUp (0x8b7590) on drag flag 0x20 clears flag and consumes
        // release without dispatching the button release message.
        if (window_dragging_) {
            window_dragging_ = false;
            window_drag_root_ = nullptr;
            pressed_.reset();
            active_behavior_ = nullptr;
            return true;
        }
        const bool consumed = hit.has_value() || pressed_.has_value()
            || active_behavior_ != nullptr;
        WidgetBehavior* active = active_behavior_;
        active_behavior_ = nullptr;
        CheckBox* checkbox = dynamic_cast<CheckBox*>(active);
        RadioGroup* active_group = dynamic_cast<RadioGroup*>(active);
        bool checkbox_clicked = false;
        if (checkbox != nullptr) {
            checkbox_clicked = checkbox->release(point);
        } else if (active != nullptr) {
            active->on_left_up(point);
            flush_behavior_notices(active);
        }
        // Snapshot and clear the press state before dispatching: a handler
        // may destroy this window while a message is being delivered.
        const std::optional<std::size_t> pressed = pressed_;
        pressed_.reset();
        if (active_group != nullptr) {
            return true;
        }
        if (checkbox != nullptr) {
            if (RadioGroup* group = radio_group_for_child(&checkbox->widget())) {
                if (checkbox_clicked) group->click_at(point);
                flush_behavior_notices(group);
                return true;
            }
        }
        if (checkbox != nullptr && checkbox_clicked) {
            handle_checkbox_click(*checkbox);
            return true;
        }
        if (hit.has_value() && pressed == hit && widgets_[*hit].enabled()) {
            const Widget& widget = widgets_[*hit];
            if (radio_press_group_ != nullptr) {
                const int member_index = radio_press_group_->index_of(&widget);
                if (member_index >= 0) {
                    radio_press_group_->select(member_index, true);
                }
            }
            radio_press_group_ = nullptr;
            std::vector<UiMessage> outgoing;
            if (widget.type() == WidgetType::button) {
                std::vector<UiMessage> clicks =
                    collect_messages(widget, "FSM_BTN_MSG");
                outgoing.insert(outgoing.end(), clicks.begin(), clicks.end());
            }
            std::vector<UiMessage> mouse = collect_messages(widget, "FSM_MOUSE_UP");
            outgoing.insert(outgoing.end(), mouse.begin(), mouse.end());
            deliver_messages(widget, outgoing, 1);
        }
        return consumed;
    }
    if (event.type == Type::left_button_double_click) {
        if (hit.has_value() && widgets_[*hit].enabled()) {
            if (WidgetBehavior* b = behavior_for_node(&widgets_[*hit].node())) {
                if (auto* tv = dynamic_cast<TreeView*>(b)) {
                    tv->notify_double_click(point);
                    flush_behavior_notices(b);
                }
            }
            dispatch_messages(widgets_[*hit], "FSM_MOUSE_DBCLK", 1);
            return true;
        }
        return false;
    }
    if (event.type == Type::right_button_down) {
        if (hit.has_value() && widgets_[*hit].enabled()) {
            dispatch_messages(widgets_[*hit], "FSM_MOUSE_DOWN", 2);
        }
        return hit.has_value();
    }
    if (event.type == Type::right_button_up) {
        if (hit.has_value() && widgets_[*hit].enabled()) {
            dispatch_messages(widgets_[*hit], "FSM_MOUSE_UP", 2);
        }
        return hit.has_value();
    }
    if (event.type == Type::mouse_wheel) {
        bool consumed = false;
        if (behavior != nullptr) {
            consumed = behavior->on_wheel(event.wheel_delta);
            flush_behavior_notices(behavior);
        }
        if (hit.has_value() && widgets_[*hit].enabled()) {
            deliver_native_message(widgets_[*hit],
                collect_messages(widgets_[*hit], "FSM_MOUSEWHEEL"),
                event.wheel_delta, event.wheel_delta);
        }
        return consumed || hit.has_value();
    }
    if (event.type == Type::mouse_move) {
        if (window_dragging_ && window_drag_root_ != nullptr) {
            // Native move slot 35 (0x8b6f70, flag 0x20 branch 0x8b6fa7) moves by
            // mouse delta via slot 0 MoveBy (0x8b20a0 -> 0x8b4230 -> 0x8b0660
            // recursing slot 0 into all children), then updates anchor.
            const int dx = point.x - window_drag_last_.x;
            const int dy = point.y - window_drag_last_.y;
            if (dx != 0 || dy != 0) {
                translate_subtree_node(window_drag_root_->node(), {dx, dy});
                window_drag_last_ = point;
            }
            hovered_.reset();
            return true;
        }
        hovered_ = hit.has_value() && widgets_[*hit].enabled()
                && (widgets_[*hit].type() == WidgetType::button
                    || widgets_[*hit].type() == WidgetType::image_list
                    || (behavior != nullptr && behavior->wants_hover_events())
                    || widgets_[*hit].node().property("TIPS") != nullptr)
            ? hit : std::nullopt;
        std::vector<std::pair<Widget*, int>> pending_tips;
        std::vector<WidgetBehavior*> hover_behaviors;
        for (auto& [node, entry] : behaviors_) {
            if (entry.get() == active_behavior_) continue;
            auto* list = dynamic_cast<ImageList*>(entry.get());
            if (list != nullptr) {
                const int prev = list->hovered_item_index();
                list->on_mouse_move(point);
                const int now = list->hovered_item_index();
                if (now >= 0 && now != prev) {
                    if (Widget* w = mutable_widget_for_node(&list->widget().node())) {
                        pending_tips.emplace_back(w, now);
                    }
                }
            } else if (entry->wants_hover_events()) {
                entry->on_mouse_move(point);
                hover_behaviors.push_back(entry.get());
            }
        }
        bool consumed = active_behavior_ != nullptr
            && active_behavior_->on_mouse_move(point);
        if (active_behavior_ != nullptr) {
            flush_behavior_notices(active_behavior_);
        }
        for (WidgetBehavior* hb : hover_behaviors) {
            flush_behavior_notices(hb);
        }
        for (const auto& [target, index] : pending_tips) {
            if (target != nullptr && deliver_item_messages(*target,
                    collect_messages(*target, "FSM_IMGLISTITEMTIP"), index)) {
                consumed = true;
            }
        }
        return consumed || hit.has_value();
    }
    return false;
}

bool ScpWindow::render(SoftwareRenderer& renderer) {
    bool changed = false;
    for (const std::size_t widget_index : paint_order_) {
        const Widget& widget = widgets_[widget_index];
        if (!widget.visible() || !widget.supported()) {
            continue;
        }
        const std::size_t index = widget_index;
        WidgetImageState state = !widget.enabled()
            ? WidgetImageState::disabled
            : pressed_ == index ? WidgetImageState::pressed
            : hovered_ == index ? WidgetImageState::hover
            : (widget.notification_enabled() && widget.notification_phase())
                ? WidgetImageState::notify
                : WidgetImageState::normal;
        if (widget.type() == WidgetType::check_box) {
            state = !widget.enabled()
                ? (widget.checked() ? WidgetImageState::selected_disabled
                    : WidgetImageState::disabled)
                : (widget.checked() ? WidgetImageState::selected
                    : WidgetImageState::normal);
        } else if (widget.type() == WidgetType::two_state_button) {
            state = !widget.enabled()
                ? (widget.checked() ? WidgetImageState::selected_disabled
                    : WidgetImageState::disabled)
                : ((widget.checked() || pressed_ == index)
                    ? WidgetImageState::selected : WidgetImageState::normal);
        } else if (widget.type() == WidgetType::button && widget.enabled()
            && widget.selected_visual() && pressed_ != index) {
            state = WidgetImageState::hover;
        }
        const auto draw_hook = widget_draw_hooks_.find(&widget);
        if (draw_hook != widget_draw_hooks_.end()) {
            changed = draw_hook->second(renderer, widget) || changed;
        } else if (const Image* image = widget.image(state);
                image != nullptr && widget.type() != WidgetType::rate_bar) {
            if (widget.render_scale() != 256) {
                const auto width = static_cast<std::uint32_t>(
                    (static_cast<std::uint64_t>(image->width) * widget.render_scale()) >> 8);
                const auto height = static_cast<std::uint32_t>(
                    (static_cast<std::uint64_t>(image->height) * widget.render_scale()) >> 8);
                const Image scaled = scale_image_nearest(*image, width, height);
                const LogicalRect hit = widget.hit_bounds();
                changed = renderer.draw(scaled, hit.x, hit.y) || changed;
            } else {
                changed = renderer.draw(*image, widget.bounds().x, widget.bounds().y)
                    || changed;
            }
        }
        if (WidgetBehavior* behavior = behavior_for_node(&widget.node());
            behavior != nullptr && dynamic_cast<ComboBox*>(behavior) == nullptr) {
            changed = behavior->render(renderer) || changed;
        }
        if (!widget.text().empty() && widget.type() != WidgetType::rich_text
            && widget.type() != WidgetType::rate_bar) {
            const LogicalRect& bounds = widget.bounds();
            const std::int64_t left = std::max<std::int64_t>(0, bounds.x);
            const std::int64_t top = std::max<std::int64_t>(0, bounds.y);
            const std::int64_t right = std::min<std::int64_t>(renderer.width(),
                static_cast<std::int64_t>(bounds.x) + bounds.width);
            const std::int64_t bottom = std::min<std::int64_t>(renderer.height(),
                static_cast<std::int64_t>(bounds.y) + bounds.height);
            if (right <= left || bottom <= top) {
                continue;
            }
            const LogicalRect clip{static_cast<std::int32_t>(left),
                static_cast<std::int32_t>(top), static_cast<std::int32_t>(right - left),
                static_cast<std::int32_t>(bottom - top)};
            const std::size_t pixels = static_cast<std::size_t>(clip.width)
                * static_cast<std::size_t>(clip.height);
            if (pixels > options_.max_text_pixels) {
                diagnostics_.push_back("Text budget exceeded: file=" + widget.source_file()
                    + " control=" + widget.name() + " pixels=" + std::to_string(pixels));
                continue;
            }
            const Image text = rasterize_text(widget, clip);
            if (text.width != 0 && text.height != 0) {
                changed = renderer.draw(text, clip.x, clip.y) || changed;
            }
        }
    }
    // Combo labels and popups are painted after their fixedpart images. In
    // particular bar_btnchanel overlaps bar_editchanel and otherwise hides
    // the selected channel under its blue button skin.
    for (const Widget& widget : widgets_) {
        if (widget.type() == WidgetType::combo_box) {
            if (WidgetBehavior* behavior = behavior_for_node(&widget.node())) {
                changed = behavior->render(renderer) || changed;
            }
        }
    }
    return changed;
}

bool ScpWindow::render_popups(SoftwareRenderer& renderer) {
    bool changed = false;
    for (auto& [node, behavior] : behaviors_) {
        auto* combo = dynamic_cast<ComboBox*>(behavior.get());
        if (combo != nullptr) {
            changed = combo->render_dropdown(renderer) || changed;
        }
    }
    changed = render_tooltip(renderer) || changed;
    return changed;
}

bool ScpWindow::render_tooltip(SoftwareRenderer& renderer) {
    const std::optional<std::string> raw = hovered_tooltip();
    if (!raw.has_value() || !hovered_.has_value() || *hovered_ >= widgets_.size()) {
        return false;
    }
    const std::vector<TipLine> lines = parse_tooltip_lines(*raw);
    if (lines.empty()) {
        return false;
    }
    // RealTipMgr mode 1: borderless 50% black overlay, x+3/y+2 padding,
    // 15px line pitch, anchored at (mouse_x, mouse_y - box_h).
    constexpr std::uint8_t kTranslucency = 131;
    int text_width = 0;
    for (const TipLine& line : lines) {
        text_width = std::max(text_width, line.width);
    }
    const int box_width = std::min(kTipMaxBoxWidth, text_width + 2 * kTipPaddingX);
    const int box_height = static_cast<int>(lines.size()) * kTipLineHeight
        + 2 * kTipPaddingY;
    const LogicalRect& anchor = widgets_[*hovered_].hit_bounds();
    const LogicalPoint mouse = last_mouse_position_.value_or(LogicalPoint{
        anchor.x + anchor.width / 2, anchor.y});
    const int max_x = std::max(0, static_cast<int>(renderer.width()) - box_width);
    const int max_y = std::max(0, static_cast<int>(renderer.height()) - box_height);
    int box_x = mouse.x;
    if (box_x + box_width > static_cast<int>(renderer.width())) {
        box_x = mouse.x - box_width;
    }
    box_x = std::clamp(box_x, 0, max_x);
    const int box_y = std::clamp(mouse.y - box_height, 0, max_y);

    Image panel;
    panel.width = static_cast<std::uint32_t>(box_width);
    panel.height = static_cast<std::uint32_t>(box_height);
    panel.rgba.resize(static_cast<std::size_t>(box_width) * box_height * 4);
    for (std::size_t offset = 0; offset < panel.rgba.size(); offset += 4) {
        panel.rgba[offset] = std::byte{0};
        panel.rgba[offset + 1] = std::byte{0};
        panel.rgba[offset + 2] = std::byte{0};
        panel.rgba[offset + 3] = std::byte{kTranslucency};
    }
    bool changed = renderer.draw(panel, box_x, box_y);
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const TipLine& line = lines[index];
        int span_x = box_x + kTipPaddingX;
        const int span_y = box_y + kTipPaddingY
            + static_cast<int>(index) * kTipLineHeight;
        for (const TipSpan& span : line.spans) {
            const int span_width = std::max(1, span.width);
            const LogicalRect shadow_bounds{1, 1, span_width, kTipLineHeight};
            const LogicalRect shadow_clip{0, 0, span_width + 2, kTipLineHeight + 2};
            const Image shadow = rasterize_text_image(
                span.text, shadow_bounds, shadow_clip, kTipShadowColor);
            if (shadow.width != 0 && shadow.height != 0) {
                changed = renderer.draw(shadow, span_x, span_y) || changed;
            }
            const LogicalRect glyph_bounds{0, 0, span_width + 1, kTipLineHeight};
            const LogicalRect glyph_clip{0, 0, span_width + 1, kTipLineHeight + 1};
            const Image glyph = rasterize_text_image(
                span.text, glyph_bounds, glyph_clip, span.color);
            if (glyph.width != 0 && glyph.height != 0) {
                changed = renderer.draw(glyph, span_x, span_y) || changed;
            }
            span_x += span.width;
        }
    }
    return changed;
}

bool ScpWindow::owns_popup_event(const WindowEvent& event) const {
    using Type = WindowEvent::Type;
    if (event.type == Type::left_button_up) {
        return popup_click_;
    }
    if (event.type != Type::left_button_down) {
        return false;
    }
    for (const auto& [node, behavior] : behaviors_) {
        const auto* combo = dynamic_cast<const ComboBox*>(behavior.get());
        if (combo != nullptr && combo->dropdown_visible()) {
            return true;
        }
    }
    return false;
}

bool handle_scp_event(ScpWindows& windows, const WindowEvent& event) {
    // Hover is global across separately loaded SCP documents: every window
    // sees movement so entering one clears a stale hover in all the others.
    if (event.type == WindowEvent::Type::mouse_move) {
        bool consumed = false;
        for (auto& window : windows) {
            if (window != nullptr) {
                consumed = window->handle_event(event) || consumed;
            }
        }
        return consumed;
    }
    // LButtonUp during CANDRAG is captured by the dragging window (native flag
    // 0x20 branch in LButtonUp 0x8b7590 consumes release without click dispatch).
    if (event.type == WindowEvent::Type::left_button_up
        || event.type == WindowEvent::Type::input_cancelled) {
        bool captured = false;
        for (auto& window : windows) {
            if (window != nullptr && window->window_dragging()) {
                window->handle_event(event);
                captured = true;
            }
        }
        if (captured) {
            return true;
        }
    }
    // A combo's popup can extend into a later SCP window (the main bar's
    // channel list overlaps chat.scp). Route both the selection press and its
    // paired release to the owner before ordinary reverse-window hit testing.
    for (auto it = windows.rbegin(); it != windows.rend(); ++it) {
        if (*it != nullptr && (*it)->owns_popup_event(event)) {
            return (*it)->handle_event(event);
        }
    }
    for (auto it = windows.rbegin(); it != windows.rend(); ++it) {
        if (*it != nullptr && (*it)->handle_event(event)) {
            return true;
        }
    }
    return false;
}

std::vector<LogicalRect> scp_input_regions(const ScpWindows& windows) {
    std::vector<LogicalRect> result;
    for (const auto& window : windows) {
        if (window == nullptr) {
            continue;
        }
        std::vector<LogicalRect> regions = window->input_regions();
        result.insert(result.end(), regions.begin(), regions.end());
    }
    return result;
}

} // namespace dhsh
