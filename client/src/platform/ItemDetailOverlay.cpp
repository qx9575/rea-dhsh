#include "platform/ItemDetailOverlay.h"

#include "resource/NzDecoder.h"
#include "resource/ResourceProvider.h"
#include "ui/ScpWindow.h"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace dhsh {
namespace {

constexpr int kMaxPanelWidth = 324;
constexpr int kBlockTop = 26;
constexpr int kLineHeight = 12;
constexpr int kCharPitch = 13;
constexpr int kPanelTranslucency = 131; // 255 - 131 = 124 (~48.6% scene)
constexpr int kCloseInset = 24;         // close3 at panel width - 0x18
constexpr int kIconOffsetX = 2;
constexpr int kIconOffsetY = 2;         // blockTop + 2

constexpr Rgb kWhite{248, 252, 248};
constexpr Rgb kYellow{248, 252, 0};
constexpr Rgb kGreen{160, 252, 24};
constexpr Rgb kRed{248, 0, 32};
constexpr Rgb kBlue{66, 219, 239};
constexpr Rgb kPink{255, 178, 222};

// Text glyphs and resource strings as UTF-8 escapes (source is not /utf-8).
constexpr const char* kLabelPrice = "\xE4\xBB\xB7\x20\x20\xE6\xA0\xBC\xEF\xBC\x9A";      //   
constexpr const char* kLabelType = "\xE7\xB1\xBB\x20\x20\xE5\x9E\x8B\xEF\xBC\x9A";       //   
constexpr const char* kLabelLevel = "\xE4\xBD\xBF\xE7\x94\xA8\xE7\xAD\x89\xE7\xBA\xA7\xEF\xBC\x9A"; // 
constexpr const char* kLabelJob = "\xE8\x81\x8C\xE3\x80\x80\xE4\xB8\x9A\xEF\xBC\x9A";   // 
constexpr const char* kLabelDurability = "\xE8\x80\x90\xE4\xB9\x85\xE5\xBA\xA6\xEF\xBC\x9A"; // 
constexpr const char* kLabelStack = "\xE6\x9C\x80\xE5\xA4\xA7\xE5\xA0\x86\xE5\x8F\xA0\xEF\xBC\x9A"; // 
constexpr const char* kNotStackable = "\xE4\xB8\x8D\xE5\x8F\xAF\xE5\xA0\x86\xE5\x8F\xA0"; // 
constexpr const char* kMarket = "\xE5\x85\x83\xE5\xAE\x9D\xE6\x91\x86\xE6\x91\x8A";      // 
constexpr const char* kUnbound = "\xE6\x97\xA0\xE7\xBB\x91\xE5\xAE\x9A";                 // 
constexpr const char* kBindEquip = "\xE8\xA3\x85\xE5\xA4\x87\xE5\x90\x8E\xE7\xBB\x91\xE5\xAE\x9A"; // 
constexpr const char* kBound = "\xE5\xB7\xB2\xE7\xBB\x91\xE5\xAE\x9A";                   // 
constexpr const char* kBindBuy = "\xE8\xB4\xAD\xE4\xB9\xB0\xE5\x90\x8E\xE7\xBB\x91\xE5\xAE\x9A"; // 
constexpr const char* kUnbind = "\xE4\xB8\x8D\xE7\xBB\x91\xE5\xAE\x9A";                  // 
constexpr const char* kBindEquipWord = "\xE8\xA3\x85\xE5\xA4\x87";                       // 
constexpr const char* kBindTimesWord = "\xE6\xAC\xA1\xE5\x90\x8E\xE7\xBB\x91\xE5\xAE\x9A"; // 
constexpr const char* kAllJobs = "\xE6\x89\x80\xE6\x9C\x89\xE8\x81\x8C\xE4\xB8\x9A";     // 
constexpr const char* kAllNonNoviceJobs =
    "\xE6\x89\x80\xE6\x9C\x89\xE9\x9D\x9E\xE5\x88\x9D\xE5\xBF\x83\xE8\x80\x85\xE8\x81\x8C\xE4\xB8\x9A"; // 
constexpr const char* kNovice = "\xE5\x88\x9D\xE5\xBF\x83\xE8\x80\x85";                  // 
constexpr const char* kNone = "\xE6\x97\xA0";                                            // 
constexpr const char* kEnumSep = "\xE3\x80\x81";                                         // 
constexpr const char* kWeirdPrefix = "\xE8\x8E\xAB\xE5\x90\x8D\xE5\x85\xB6\xE5\xA6\x99\xE7\x9A\x84"; // 

constexpr const char* kQualityPrefixes[8] = {
    "\xE6\x99\xAE\xE9\x80\x9A\xE7\x9A\x84", // 
    "\xE4\xBC\x98\xE8\x89\xAF\xE7\x9A\x84", // 
    "\xE7\xB2\xBE\xE8\x87\xB4\xE7\x9A\x84", // 
    "\xE4\xBC\xA0\xE8\xAF\xB4\xE7\x9A\x84", // 
    "\xE7\xA5\x9E\xE5\xB7\xA5\xE7\x9A\x84", // 
    "\xE9\x80\x86\xE5\xA4\xA9\xE7\x9A\x84", // 
    "\xE7\xA0\xB4\xE5\xAE\x87\xE7\x9A\x84", // 
    "\xE7\x81\xAD\xE9\xAD\x82\xE7\x9A\x84", // 
};

constexpr const char* kJobNames[17] = {
    "\xE5\x88\x9D\xE5\xBF\x83\xE8\x80\x85", // 
    "\xE5\x89\x91\xE5\xAE\xA2",             // 
    "\xE6\xAD\xA6\xE5\xB8\x88",             // 
    "\xE5\x8C\xBB\xE5\xB8\x88",             // 
    "\xE6\x9C\xAF\xE5\xA3\xAB",             // 
    "\xE9\x81\x93\xE5\xA3\xAB",             // 
    "\xE5\x88\xBA\xE5\xAE\xA2",             // 
    "\xE7\x8C\x8E\xE4\xBA\xBA",             // 
    "\xE7\xA6\x81\xE5\x8D\xAB",             // 
    "\xE5\xA2\xA8\xE8\x80\x85",             // 
    "\xE5\xB7\xAB\xE7\x85\x9E",             // 
    "\xE9\xAD\x82\xE6\xAD\xA6",             // 
    "\xE5\xAF\x92\xE6\x98\x9F",             // 
    "\xE8\x8A\xB1\xE9\x97\xB4\xE8\x88\x9E", // 
    "\xE5\x89\x91\xE4\xB9\x9D",             // 
    "\xE9\xAD\x94\xE5\x88\x80",             // 
    "\xE7\x99\xBE\xE5\x8F\x98",             // 
};

// 0x9b6078 in Game.exe: quality index -> 0xRRGGBB.
constexpr std::uint32_t kQualityColors[8] = {
    0xFFFFFF, 0x00FF00, 0x0000FF, 0xD000D0, 0xB0B000, 0xDA144A, 0xFF80FF, 0x800049,
};

// config/ui/main/tiplamp.csv (pWindow ctor 0x8c9b50, parsed at +0x27c):
// the tooltip "lamps" used as stars by FSChatItemInfo (0x8c95b0).
constexpr const char* kTipLampPaths[8] = {
    "system/tip/closelamp.a16",
    "system/tip/closelamp.a16",
    "system/tip/lightlamp.a16",
    "system/tip/lightlamp2.a16",
    "system/tip/lightlamp3.a16",
    "system/tip/lightlamp4.a16",
    "system/tip/lightlamp5.a16",
    "system/tip/lightlamp5.a16",
};

struct FontSpec {
    int px = 12;
    int weight = FW_NORMAL;
    int extra = 1;
};

struct TextMask {
    int width = 0;
    int height = 0;
    int margin = 3;
    int min_x = 0;
    int min_y = 0;
    int max_x = -1;
    int max_y = -1;
    std::vector<std::uint8_t> alpha;
};

struct FontRef {
    int dx = 0;
    int dy = 0;
};

Rgb expand_rgb565(std::uint32_t v) noexcept {
    return Rgb{
        static_cast<std::uint8_t>((v >> 8) & 0xF8),
        static_cast<std::uint8_t>((v >> 3) & 0xFC),
        static_cast<std::uint8_t>((v << 3) & 0xF8)};
}

Rgb quality_color(std::uint8_t quality) noexcept {
    if (quality >= 8) {
        return kWhite;
    }
    const std::uint32_t c = kQualityColors[quality];
    const std::uint32_t r = (c >> 16) & 0xFF;
    const std::uint32_t g = (c >> 8) & 0xFF;
    const std::uint32_t b = c & 0xFF;
    const std::uint32_t v =
        ((r >> 3) << 11) | ((g >> 2) << 5) | (b >> 3);
    return expand_rgb565(v);
}

std::string read_decoded(ResourceProvider& resources, std::string_view path) {
    std::vector<std::byte> bytes = resources.bytes(path);
    if (bytes.size() >= 2 && bytes[0] == std::byte{'N'} && bytes[1] == std::byte{'Z'}) {
        bytes = NzDecoder::decode(bytes);
    }
    return std::string(reinterpret_cast<const char*>(bytes.data()), bytes.size());
}

std::vector<std::string> split_lines(std::string_view text) {
    std::vector<std::string> lines;
    std::size_t begin = 0;
    while (begin <= text.size()) {
        const std::size_t end = text.find('\n', begin);
        std::string line(text.substr(begin,
            end == std::string_view::npos ? text.size() - begin : end - begin));
        if (!line.empty() && line.back() == '\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
        if (end == std::string_view::npos) {
            break;
        }
        begin = end + 1;
    }
    return lines;
}

std::size_t next_utf8(std::string_view text, std::size_t offset) {
    if (offset >= text.size()) {
        return text.size();
    }
    const unsigned char lead = static_cast<unsigned char>(text[offset]);
    std::size_t length = 1;
    if ((lead & 0xE0U) == 0xC0U) {
        length = 2;
    } else if ((lead & 0xF0U) == 0xE0U) {
        length = 3;
    } else if ((lead & 0xF8U) == 0xF0U) {
        length = 4;
    }
    return std::min(text.size(), offset + length);
}

std::wstring utf8_to_wide(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(),
        static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
        result.data(), length);
    return result;
}

HFONT make_text_font(const FontSpec& spec) {
    return CreateFontW(-spec.px, 0, 0, 0, spec.weight, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        NONANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"SimSun");
}

int measure_text_width(std::string_view text, const FontSpec& spec) {
    if (text.empty()) {
        return 0;
    }
    const std::wstring wide = utf8_to_wide(text);
    if (wide.empty()) {
        return 0;
    }
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = make_text_font(spec);
    if (dc == nullptr || font == nullptr) {
        if (font != nullptr) {
            DeleteObject(font);
        }
        if (dc != nullptr) {
            DeleteDC(dc);
        }
        return static_cast<int>(text.size()) * spec.px;
    }
    const HGDIOBJ old_font = SelectObject(dc, font);
    SetTextCharacterExtra(dc, spec.extra);
    SIZE size{};
    GetTextExtentPoint32W(dc, wide.data(), static_cast<int>(wide.size()), &size);
    if (old_font != nullptr) {
        SelectObject(dc, old_font);
    }
    DeleteObject(font);
    DeleteDC(dc);
    return size.cx;
}

TextMask render_text_mask(std::string_view text, const FontSpec& spec) {
    TextMask result;
    if (text.empty()) {
        return result;
    }
    const std::wstring wide = utf8_to_wide(text);
    if (wide.empty()) {
        return result;
    }
    const int margin = 3;
    const int estimated = std::max(spec.px, measure_text_width(text, spec));
    const int width = std::min(2048, estimated + margin * 2 + 8);
    const int height = std::min(256, spec.px * 2 + margin * 2 + 16);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* pixels = nullptr;
    HBITMAP bitmap = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    if (bitmap == nullptr || pixels == nullptr) {
        return result;
    }
    HDC dc = CreateCompatibleDC(nullptr);
    if (dc == nullptr) {
        DeleteObject(bitmap);
        return result;
    }
    const HGDIOBJ old_bitmap = SelectObject(dc, bitmap);
    HFONT font = make_text_font(spec);
    const HGDIOBJ old_font = font != nullptr ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, RGB(255, 255, 255));
    SetTextCharacterExtra(dc, spec.extra);
    TextOutW(dc, margin, margin, wide.data(), static_cast<int>(wide.size()));
    GdiFlush();
    const auto* source = static_cast<const std::uint8_t*>(pixels);
    result.margin = margin;
    result.width = width;
    result.height = height;
    result.alpha.assign(static_cast<std::size_t>(width) * height, 0);
    int min_x = width;
    int min_y = height;
    int max_x = -1;
    int max_y = -1;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * width + x) * 4;
            const unsigned value = std::max({source[offset], source[offset + 1], source[offset + 2]});
            if (value >= 128U) {
                result.alpha[static_cast<std::size_t>(y) * width + x] = 255;
                min_x = std::min(min_x, x);
                max_x = std::max(max_x, x);
                min_y = std::min(min_y, y);
                max_y = std::max(max_y, y);
            }
        }
    }
    if (max_x >= 0) {
        result.min_x = min_x;
        result.min_y = min_y;
        result.max_x = max_x;
        result.max_y = max_y;
    } else {
        result.min_x = 0;
        result.min_y = 0;
        result.max_x = -1;
        result.max_y = -1;
    }
    if (old_font != nullptr) {
        SelectObject(dc, old_font);
    }
    if (font != nullptr) {
        DeleteObject(font);
    }
    SelectObject(dc, old_bitmap);
    DeleteDC(dc);
    DeleteObject(bitmap);
    return result;
}

FontRef font_reference(const FontSpec& spec) {
    const TextMask mask = render_text_mask("\xE5\x9B\xBD", spec); // 
    FontRef ref;
    if (mask.max_x >= 0) {
        ref.dx = mask.min_x - mask.margin;
        ref.dy = mask.min_y - mask.margin;
    }
    return ref;
}

void blend_pixel(Image& dst, int x, int y, std::uint8_t r, std::uint8_t g,
    std::uint8_t b, std::uint8_t a) {
    if (x < 0 || y < 0 || static_cast<std::uint32_t>(x) >= dst.width
        || static_cast<std::uint32_t>(y) >= dst.height || a == 0) {
        return;
    }
    const std::size_t offset = (static_cast<std::size_t>(y) * dst.width + x) * 4;
    if (a == 255U) {
        dst.rgba[offset] = static_cast<std::byte>(r);
        dst.rgba[offset + 1] = static_cast<std::byte>(g);
        dst.rgba[offset + 2] = static_cast<std::byte>(b);
        dst.rgba[offset + 3] = static_cast<std::byte>(255);
        return;
    }
    const unsigned alpha = a;
    const unsigned inverse = 255U - alpha;
    auto mix = [&](std::size_t index, unsigned source) {
        const unsigned target = std::to_integer<unsigned>(dst.rgba[index]);
        return static_cast<unsigned char>((source * alpha + target * inverse + 127U) / 255U);
    };
    dst.rgba[offset] = std::byte{mix(offset, r)};
    dst.rgba[offset + 1] = std::byte{mix(offset + 1, g)};
    dst.rgba[offset + 2] = std::byte{mix(offset + 2, b)};
    const unsigned target_alpha = std::to_integer<unsigned>(dst.rgba[offset + 3]);
    dst.rgba[offset + 3] = std::byte{static_cast<unsigned char>(alpha + (target_alpha * inverse + 127U) / 255U)};
}

void draw_mask(Image& canvas, const TextMask& mask, int origin_x, int origin_y, Rgb color) {
    if (mask.max_x < 0) {
        return;
    }
    for (int y = mask.min_y; y <= mask.max_y; ++y) {
        for (int x = mask.min_x; x <= mask.max_x; ++x) {
            const std::uint8_t a = mask.alpha[static_cast<std::size_t>(y) * mask.width + x];
            if (a == 0) {
                continue;
            }
            const int cx = origin_x + x - mask.margin;
            const int cy = origin_y + y - mask.margin;
            blend_pixel(canvas, cx, cy, color.r, color.g, color.b, a);
        }
    }
}

void draw_runs(Image& canvas, int x, int y, const std::vector<Run>& runs,
    const FontSpec& font, const FontRef& ref) {
    int cx = x;
    for (const Run& run : runs) {
        if (run.text.empty()) {
            continue;
        }
        const TextMask mask = render_text_mask(run.text, font);
        draw_mask(canvas, mask, cx - ref.dx, y - ref.dy, run.color);
        cx += measure_text_width(run.text, font);
    }
}

std::vector<std::string> wrap_text(std::string_view text, int max_width,
    const FontSpec& font) {
    std::vector<std::string> lines;
    if (max_width <= 0) {
        max_width = kCharPitch;
    }
    std::size_t begin = 0;
    while (begin <= text.size()) {
        const std::size_t newline = text.find('\n', begin);
        const std::string_view paragraph = text.substr(begin,
            newline == std::string_view::npos ? text.size() - begin : newline - begin);
        if (paragraph.empty()) {
            lines.emplace_back();
        } else {
            std::string line;
            std::size_t offset = 0;
            while (offset < paragraph.size()) {
                const std::size_t next = next_utf8(paragraph, offset);
                const std::string piece(paragraph.substr(offset, next - offset));
                if (!line.empty() && measure_text_width(line + piece, font) > max_width) {
                    lines.push_back(std::move(line));
                    line = piece;
                } else {
                    line += piece;
                }
                offset = next;
            }
            lines.push_back(std::move(line));
        }
        if (newline == std::string_view::npos) {
            break;
        }
        begin = newline + 1;
    }
    return lines;
}

bool parse_color_token(std::string_view token, Rgb* color) {
    if (token == "#white") {
        *color = kWhite;
        return true;
    }
    if (token == "#yellow") {
        *color = kYellow;
        return true;
    }
    if (token == "#green") {
        *color = kGreen;
        return true;
    }
    if (token == "#red" || token == "#C21" || token == "#C22") {
        *color = kRed;
        return true;
    }
    if (token == "#blue" || token == "#C23" || token == "#C24") {
        *color = kBlue;
        return true;
    }
    if (token == "#pink") {
        *color = kPink;
        return true;
    }
    return false;
}

std::vector<Run> parse_marked_runs(std::string_view line, Rgb* color_state) {
    std::vector<Run> runs;
    std::string current;
    auto flush = [&]() {
        if (!current.empty()) {
            runs.push_back(Run{current, *color_state});
            current.clear();
        }
    };
    for (std::size_t index = 0; index < line.size();) {
        if (line[index] == '#') {
            std::size_t end = index + 1;
            while (end < line.size()) {
                const char c = line[end];
                if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9')) {
                    ++end;
                } else {
                    break;
                }
            }
            const std::string_view token = line.substr(index, end - index);
            Rgb parsed{};
            if (parse_color_token(token, &parsed)) {
                flush();
                *color_state = parsed;
                index = end;
                continue;
            }
            if (token == "#I05" || token == "#I07") {
                // Inline icon markers are not supported in this overlay.
                flush();
                index = end;
                continue;
            }
        }
        current.push_back(line[index]);
        ++index;
    }
    flush();
    return runs;
}

std::vector<std::vector<Run>> wrap_runs(const std::vector<Run>& runs,
    int max_width, const FontSpec& font) {
    std::vector<std::vector<Run>> lines;
    std::vector<Run> current;
    int current_width = 0;
    if (max_width <= 0) {
        max_width = kCharPitch;
    }
    auto push_line = [&]() {
        lines.push_back(std::move(current));
        current.clear();
        current_width = 0;
    };
    for (const Run& run : runs) {
        std::size_t offset = 0;
        while (offset < run.text.size()) {
            const std::size_t next = next_utf8(run.text, offset);
            const std::string piece = run.text.substr(offset, next - offset);
            const int char_width = measure_text_width(piece, font);
            if (!current.empty() && current_width + char_width > max_width) {
                push_line();
            }
            if (!current.empty() && current.back().color.r == run.color.r
                && current.back().color.g == run.color.g
                && current.back().color.b == run.color.b) {
                current.back().text += piece;
            } else {
                current.push_back(Run{piece, run.color});
            }
            current_width += char_width;
            offset = next;
        }
    }
    lines.push_back(std::move(current));
    return lines;
}

std::uint32_t mapped_item_type(std::uint32_t item_id) noexcept {
    // Game.exe 0x50dec0: item_id / 1000, with the evidenced remap for
    // high type ids 52..75 (used by the tooltip type/name/condition logic).
    const std::uint32_t type = item_id / 1000U;
    switch (type) {
    case 52: return 15;
    case 59: case 61: case 62: case 63: case 74: return 29;
    case 64: return 15;
    case 65: return 24;
    case 66: return 25;
    case 67: return 27;
    case 68: return 1;
    case 69: return 2;
    case 70: return 4;
    case 71: return 8;
    case 72: return 9;
    case 73: return 11;
    case 75: return 15;
    default: return type;
    }
}

bool is_star_capable_type(std::uint32_t type) noexcept {
    // Game.exe 0x412c30: equipment-like types gating the star row.
    return (type >= 1 && type <= 11)
        || (type >= 68 && type <= 73)
        || type == 41 || type == 47 || type == 48 || type == 49 || type == 53;
}

bool is_prefix_eligible_type(std::uint32_t type) noexcept {
    // 0x51381c/0x5138b1 quality-prefix eligible set after 0x50dec0 remap.
    switch (type) {
    case 1: case 2: case 3: case 4: case 5:
    case 8: case 9: case 11:
    case 30: case 31: case 32:
    case 47: case 48: case 49:
        return true;
    default:
        return false;
    }
}

bool is_equipment_type(std::uint32_t type) noexcept {
    switch (type) {
    case 1: case 2: case 3: case 4: case 5: case 6:
    case 8: case 9: case 10: case 11:
    case 41: case 44: case 45: case 46: case 47: case 48: case 49: case 50:
    case 54: case 55: case 56:
    case 68: case 69: case 70: case 71: case 72: case 73:
        return true;
    default:
        return false;
    }
}

std::string job_text(const bool flags[17]) {
    bool all = true;
    bool all_non_novice = true;
    int allowed = 0;
    for (int i = 0; i < 17; ++i) {
        all = all && flags[i];
        if (i > 0) {
            all_non_novice = all_non_novice && flags[i];
        }
        if (flags[i]) {
            ++allowed;
        }
    }
    if (all) {
        return kAllJobs;
    }
    if (!flags[0] && all_non_novice) {
        return kAllNonNoviceJobs;
    }
    if (flags[0] && allowed == 1) {
        return kNovice;
    }
    std::string result;
    for (int i = 0; i < 17; ++i) {
        if (!flags[i]) {
            continue;
        }
        if (!result.empty()) {
            result += kEnumSep;
        }
        result += kJobNames[i];
    }
    return result.empty() ? std::string(kNone) : result;
}

std::string bind_text(const ChatItemRecord* record) {
    if (record == nullptr) {
        return {};
    }
    switch (record->bind_mode) {
    case 0: return kUnbound;
    case 1: return kBindEquip;
    case 2: return kBound;
    case 3:
        if (record->bind_count <= 1) {
            return kBindEquip;
        }
        return std::string(kBindEquipWord) + std::to_string(record->bind_count)
            + kBindTimesWord;
    case 4: return kBindBuy;
    case 5: return kUnbind;
    default: return {};
    }
}

} // namespace

ItemDetailOverlay::ItemDetailOverlay(ResourceProvider& resources)
    : resources_(resources) {}

void ItemDetailOverlay::load_tables() {
    if (tables_loaded_) {
        return;
    }
    tables_loaded_ = true;
    try {
        spec_text_ = read_decoded(resources_, "item/itemspecdata.csv");
    } catch (const std::exception&) {
        spec_text_.clear();
    }
    try {
        const std::string types = read_decoded(resources_, "item/itemtypename.csv");
        for (const std::string& line : split_lines(types)) {
            const std::vector<std::string> fields = split_csv_fields(line);
            if (fields.size() < 2) {
                continue;
            }
            const unsigned long id = std::strtoul(fields[0].c_str(), nullptr, 10);
            type_names_[static_cast<std::uint32_t>(id)] = chat_gbk_to_utf8(fields[1]);
        }
    } catch (const std::exception&) {
    }
}

bool ItemDetailOverlay::lookup_spec(std::uint32_t item_id, Spec& spec) const {
    for (const std::string& line : split_lines(spec_text_)) {
        const std::vector<std::string> fields = split_csv_fields(line);
        if (fields.size() < 35) {
            continue;
        }
        if (std::strtoul(fields[0].c_str(), nullptr, 10) != item_id) {
            continue;
        }
        spec = Spec{};
        spec.name_gbk = fields[2];
        spec.icon_id = static_cast<std::uint32_t>(
            std::strtoul(fields[1].c_str(), nullptr, 10));
        for (int i = 0; i < 17; ++i) {
            spec.job_flags[i] = std::atoi(fields[3 + i].c_str()) != 0;
        }
        spec.use_level = fields[21];
        spec.stack = std::atoi(fields[22].c_str());
        spec.description_gbk = fields[28];
        spec.market = std::atoi(fields[34].c_str()) == 1;
        return true;
    }
    spec = Spec{};
    return false;
}

bool ItemDetailOverlay::load_sprite(std::string_view path, Image& out) const {
    out = Image{};
    try {
        if (!resources_.exists(std::string(path))) {
            const std::string alt = "ui/" + std::string(path);
            if (!resources_.exists(alt)) {
                return false;
            }
            const std::string data = read_decoded(resources_, alt);
            std::vector<std::byte> bytes(data.size());
            std::memcpy(bytes.data(), data.data(), data.size());
            Image image = decode_image(path, bytes);
            if (image.width == 0 || image.height == 0) {
                return false;
            }
            out = std::move(image);
            return true;
        }
        const std::string data = read_decoded(resources_, path);
        std::vector<std::byte> bytes(data.size());
        std::memcpy(bytes.data(), data.data(), data.size());
        Image image = decode_image(path, bytes);
        if (image.width == 0 || image.height == 0) {
            return false;
        }
        out = std::move(image);
        return true;
    } catch (const std::exception&) {
        out = Image{};
        return false;
    }
}

bool ItemDetailOverlay::load_icon(std::uint32_t icon_id, Image& out,
    int& offset_x, int& offset_y) const {
    out = Image{};
    offset_x = 0;
    offset_y = 0;
    char path[64];
    std::snprintf(path, sizeof(path), "icon/big/%05u.a16", icon_id);
    std::string data;
    try {
        data = read_decoded(resources_, path);
    } catch (const std::exception&) {
        if (icon_id == 0) {
            return false;
        }
        try {
            data = read_decoded(resources_, "icon/big/99999.a16");
        } catch (const std::exception&) {
            return false;
        }
        std::strcpy(path, "icon/big/99999.a16");
    }
    if (data.size() >= 24
        && (data.compare(0, 2, "AP") == 0 || data.compare(0, 2, "AL") == 0
            || data.compare(0, 2, "AI") == 0)) {
        std::int16_t ox = 0;
        std::int16_t oy = 0;
        std::memcpy(&ox, data.data() + 4, 2);
        std::memcpy(&oy, data.data() + 6, 2);
        offset_x = ox;
        offset_y = oy;
    }
    try {
        std::vector<std::byte> bytes(data.size());
        std::memcpy(bytes.data(), data.data(), data.size());
        Image image = decode_image(path, bytes);
        if (image.width == 0 || image.height == 0) {
            return false;
        }
        out = std::move(image);
        return true;
    } catch (const std::exception&) {
        out = Image{};
        return false;
    }
}

void ItemDetailOverlay::open(std::string_view link_id, std::string_view link_text,
    std::string_view detail) {
    const auto records = parse_chat_item_records(detail);
    const unsigned long wanted = std::strtoul(std::string(link_id).c_str(), nullptr, 10);
    const ChatItemRecord* selected = nullptr;
    for (const ChatItemRecord& record : records) {
        if (record.kind == 0 && record.link_id == wanted) {
            selected = &record;
            break;
        }
    }
    if (selected == nullptr) {
        for (const ChatItemRecord& record : records) {
            if (record.kind == 0) {
                selected = &record;
                break;
            }
        }
    }
    load_tables();
    Spec spec;
    Spec* spec_ptr = nullptr;
    if (selected != nullptr) {
        if (lookup_spec(selected->item_id, spec)) {
            spec_ptr = &spec;
        }
    }
    build_panel(selected, spec_ptr, link_text);
    visible_ = true;
    pressed_close_ = false;
}

void ItemDetailOverlay::close() {
    visible_ = false;
    pressed_close_ = false;
}

void ItemDetailOverlay::build_panel(const ChatItemRecord* record, const Spec* spec,
    std::string_view link_text) {
    const FontSpec body{12, FW_NORMAL, 1};
    const FontSpec title_font{18, FW_BOLD, 0};
    const FontRef body_ref = font_reference(body);

    const std::uint32_t item_id = record != nullptr ? record->item_id : 0;
    const std::uint32_t type_id = mapped_item_type(item_id);
    const auto type_it = type_names_.find(type_id);
    const std::string type_name = type_it == type_names_.end() ? std::string{} : type_it->second;

    std::string description;
    if (spec != nullptr) {
        description = chat_gbk_to_utf8(spec->description_gbk);
    }

    // Load icon and its native origin offsets.
    Image icon;
    int icon_ox = 0;
    int icon_oy = 0;
    if (spec != nullptr) {
        load_icon(spec->icon_id, icon, icon_ox, icon_oy);
    }
    const int icon_draw_x = kIconOffsetX + icon_ox;
    const int icon_draw_y = kBlockTop + kIconOffsetY + icon_oy;
    const int icon_width = icon.width > 0 ? static_cast<int>(icon.width) : 0;
    const int desc_x = icon_width > 0 ? (icon_draw_x + icon_width + 2) : 12;
    const int max_desc_width = std::max(kCharPitch, kMaxPanelWidth - desc_x - 2);
    std::vector<std::vector<Run>> desc_lines;
    if (!description.empty()) {
        if (description.find('#') == std::string::npos) {
            for (std::string& text : wrap_text(description, max_desc_width, body)) {
                std::vector<Run> line;
                if (!text.empty()) {
                    line.push_back(Run{std::move(text), kWhite});
                }
                desc_lines.push_back(std::move(line));
            }
        } else {
            Rgb desc_state = kWhite;
            for (const std::string& raw_line : split_lines(description)) {
                const std::vector<Run> runs = parse_marked_runs(raw_line, &desc_state);
                if (runs.empty()) {
                    desc_lines.emplace_back();
                    continue;
                }
                for (std::vector<Run>& line : wrap_runs(runs, max_desc_width, body)) {
                    desc_lines.push_back(std::move(line));
                }
            }
        }
    }

    std::string name = spec != nullptr ? chat_gbk_to_utf8(spec->name_gbk) : std::string{};
    if (name.empty()) {
        name = std::string(link_text);
    }

    // Title prefix / colour from record.quality (Game.exe 0x5138c9/0x5139f4).
    const std::uint8_t quality = record != nullptr ? record->quality : 0;
    Rgb title_color = quality_color(quality);
    std::string title = name;
    const bool equip_type = is_equipment_type(type_id);
    const bool prefix_eligible = is_prefix_eligible_type(type_id)
        && item_id != 0xbf69 && item_id != 0xbf6a;
    if (prefix_eligible && !name.empty()) {
        if (quality < 8) {
            title = std::string(kQualityPrefixes[quality]) + name;
        } else {
            title = std::string(kWeirdPrefix) + name;
            title_color = kWhite;
        }
    }

    std::vector<Line> lines;
    auto add_line = [&](std::string text, Rgb color) {
        Line line;
        if (!text.empty()) {
            line.runs.push_back(Run{std::move(text), color});
        }
        lines.push_back(std::move(line));
    };

    add_line(std::string{}, kWhite); // leading newline from "\n#white%s\n\n"
    for (const std::vector<Run>& desc_line : desc_lines) {
        Line line;
        line.runs = desc_line;
        lines.push_back(std::move(line));
    }
    add_line(std::string{}, kWhite); // blank line after description

    // Bind label is emitted unless every builder condition is empty
    // (0x513dbe): bind_mode, flags bit 0x800, type 46, equipment-like type
    // sets (1..11, 68..73, 41/47/48/49/53, 34..40, 56), type 29 (treasure)
    // and special item ids 0x724d/0x7261. This is why treasure stones show
    // the bind line + market line while gem Tianxiongxing shows only market.
    bool bind_line = false;
    if (record != nullptr) {
        bind_line = record->bind_mode != 0
            || (record->flags & 0x800U) != 0
            || type_id == 46
            || (type_id >= 1 && type_id <= 11)
            || (type_id >= 68 && type_id <= 73)
            || type_id == 41 || type_id == 47 || type_id == 48
            || type_id == 49 || type_id == 53
            || (type_id >= 34 && type_id <= 40)
            || type_id == 56
            || type_id == 29
            || item_id == 0x724d || item_id == 0x7261;
    }
    if (bind_line) {
        const std::string text = bind_text(record);
        if (!text.empty()) {
            add_line(text, kGreen);
        }
    }
    const bool market_ebx = item_id == 0x724d || item_id == 0x7261 || type_id == 29;
    const bool market_line = spec != nullptr && spec->market && record != nullptr
        && !(market_ebx && (record->bind_mode == 2 || record->bind_mode == 5));
    if (market_line) {
        add_line(kMarket, kGreen);
    }
    add_line(std::string{}, kWhite); // extra '\n' appended before fields

    if (record != nullptr && record->price > 0) {
        add_line(std::string(kLabelPrice) + std::to_string(record->price), kWhite);
    }
    if (!type_name.empty()) {
        add_line(std::string(kLabelType) + type_name, kWhite);
    }
    std::string level_text;
    if (spec != nullptr && !spec->use_level.empty()) {
        level_text = spec->use_level;
    } else if (record != nullptr) {
        level_text = std::to_string(record->req_level);
    }
    if (!level_text.empty()) {
        Rgb level_color = kWhite;
        if (player_level_.has_value()) {
            char* end = nullptr;
            const long use_level = std::strtol(level_text.c_str(), &end, 10);
            if (end != level_text.c_str() && end != nullptr && *end == 0
                && use_level > *player_level_) {
                level_color = kRed;
            }
        }
        Line level_row;
        level_row.runs.push_back(Run{std::string(kLabelLevel), kWhite});
        level_row.runs.push_back(Run{level_text, level_color});
        lines.push_back(std::move(level_row));
    }
    if (equip_type) {
        const std::string job = spec != nullptr ? job_text(spec->job_flags) : std::string(kNone);
        add_line(std::string(kLabelJob) + job, kWhite);
    }
    if (record != nullptr && record->durability_max > 0) {
        add_line(std::string(kLabelDurability) + std::to_string(record->durability)
            + " / " + std::to_string(record->durability_max), kWhite);
    }
    const int stack_value = spec != nullptr && spec->stack > 0 ? spec->stack
        : (record != nullptr ? static_cast<int>(record->count_value) : 0);
    if (stack_value > 1) {
        add_line(std::string(kLabelStack) + std::to_string(stack_value), kWhite);
    } else {
        add_line(std::string(kLabelStack) + kNotStackable, kWhite);
    }

    // Width: measured max of the right text block and title; description wrap
    // width is bounded by 324 px in the original.
    int panel_w = desc_x + 2;
    int max_desc_chars_width = 0;
    for (const std::vector<Run>& line : desc_lines) {
        int line_width = 0;
        for (const Run& run : line) {
            line_width += measure_text_width(run.text, body);
        }
        max_desc_chars_width = std::max(max_desc_chars_width, line_width);
    }
    if (!desc_lines.empty()) {
        panel_w = desc_x + max_desc_chars_width + 2;
    }
    const int title_w = measure_text_width(title, title_font);
    panel_w = std::max(panel_w, title_w + 4);
    for (const Line& line : lines) {
        int width = 0;
        for (const Run& run : line.runs) {
            width += measure_text_width(run.text, body);
        }
        if (!line.runs.empty()) {
            panel_w = std::max(panel_w, desc_x + width + 2);
        }
    }
    panel_w = std::min(kMaxPanelWidth, std::max(80, panel_w));

    // Tail (stats + set info + score), default yellow.
    std::vector<std::vector<Run>> tail_lines;
    if (record != nullptr && !record->tail.empty()) {
        std::vector<std::string> raw_lines = split_lines(record->tail);
        while (!raw_lines.empty() && raw_lines.back().empty()) {
            raw_lines.pop_back();
        }
        Rgb color_state = kYellow;
        const int tail_max_width = std::max(kCharPitch, panel_w - 4);
        for (const std::string& raw : raw_lines) {
            const std::vector<Run> runs = parse_marked_runs(raw, &color_state);
            if (runs.empty()) {
                tail_lines.emplace_back();
                continue;
            }
            std::vector<std::vector<Run>> wrapped = wrap_runs(runs, tail_max_width, body);
            for (auto& line : wrapped) {
                tail_lines.push_back(std::move(line));
            }
        }
    }

    // Stars: Game.exe displays 10 empty tip-lamp slots when quality > 0
    // (or type 6); block[0x10] filled slots use image index block[0x11]+1.
    const bool star_block = record != nullptr
        && ((record->quality > 0 && is_star_capable_type(type_id)
                && type_id != 7 && type_id != 53)
            || type_id == 6);
    const int display_stars = star_block
        ? std::min(32, std::max(10, static_cast<int>(record->star_count))) : 0;

    const int n_right = static_cast<int>(lines.size());
    const int block_bottom = kBlockTop + kLineHeight * n_right;
    // Layout block 2 (icon + text) height includes the icon extent; short
    // descriptions must not make the panel shorter than the big item icon.
    // Original measured heights: power shard 153, mingshi 160, refine 172.
    const int icon_fit_bottom = icon.width > 0
        ? icon_draw_y + static_cast<int>(icon.height) + 2 : 0;
    const int block2_bottom = std::max(block_bottom + 14, icon_fit_bottom);
    const int stars_top = star_block ? block2_bottom : 0;
    const int tail_top = star_block ? stars_top + 30 : block2_bottom + 12;
    int last_tail = -1;
    for (std::size_t i = 0; i < tail_lines.size(); ++i) {
        if (!tail_lines[i].empty()) {
            last_tail = static_cast<int>(i);
        }
    }
    int panel_h = 0;
    if (last_tail >= 0) {
        panel_h = tail_top + kLineHeight * last_tail + kLineHeight
            + (star_block ? 26 : 14);
    } else {
        panel_h = block2_bottom + (star_block ? 30 : 0);
    }
    panel_w = std::max(panel_w, 2 + (star_block ? 17 * std::min(display_stars, 10) + 4 : 0));
    panel_w = std::min(kMaxPanelWidth, panel_w);

    panel_width_ = panel_w;
    panel_height_ = panel_h;
    panel_ = Image{};
    panel_.width = static_cast<std::uint32_t>(panel_w);
    panel_.height = static_cast<std::uint32_t>(panel_h);
    panel_.rgba.assign(static_cast<std::size_t>(panel_w) * panel_h * 4, std::byte{0});
    for (int y = 0; y < panel_h; ++y) {
        for (int x = 0; x < panel_w; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * panel_w + x) * 4;
            panel_.rgba[offset] = std::byte{0};
            panel_.rgba[offset + 1] = std::byte{0};
            panel_.rgba[offset + 2] = std::byte{0};
            panel_.rgba[offset + 3] = std::byte{kPanelTranslucency};
        }
    }

    // Title: bold 18px, ink top at y=6, horizontally centred.
    if (!title.empty()) {
        const TextMask title_mask = render_text_mask(title, title_font);
        if (title_mask.max_x >= 0) {
            // SimSun 18 bold is rendered with a 1 px horizontal embolden
            // (matches the original 17x150 title ink box).
            const int origin_x = (panel_w - 4 + 2 * title_mask.margin
                - title_mask.min_x - title_mask.max_x) / 2;
            const int origin_y = 6 - title_mask.min_y + title_mask.margin;
            draw_mask(panel_, title_mask, origin_x, origin_y, title_color);
            draw_mask(panel_, title_mask, origin_x + 1, origin_y, title_color);
        }
    }

    // Icon at (2 + A16.x, 28 + A16.y), native size, alpha blended.
    if (icon.width > 0 && icon.height > 0) {
        for (std::uint32_t y = 0; y < icon.height; ++y) {
            for (std::uint32_t x = 0; x < icon.width; ++x) {
                const std::size_t offset = (static_cast<std::size_t>(y) * icon.width + x) * 4;
                const unsigned alpha = std::to_integer<unsigned>(icon.rgba[offset + 3]);
                if (alpha == 0) {
                    continue;
                }
                blend_pixel(panel_, icon_draw_x + static_cast<int>(x),
                    icon_draw_y + static_cast<int>(y),
                    std::to_integer<unsigned char>(icon.rgba[offset]),
                    std::to_integer<unsigned char>(icon.rgba[offset + 1]),
                    std::to_integer<unsigned char>(icon.rgba[offset + 2]),
                    static_cast<std::uint8_t>(alpha));
            }
        }
    }

    // Right-hand text block.
    for (int i = 0; i < n_right; ++i) {
        if (lines[static_cast<std::size_t>(i)].runs.empty()) {
            continue;
        }
        const int y = kBlockTop + kLineHeight * i;
        draw_runs(panel_, desc_x, y, lines[static_cast<std::size_t>(i)].runs, body, body_ref);
    }

    // Stars (16x16 tip-lamp cells, 17 px advance, 10 per row, 16 px row
    // pitch). Empty slots use table index 0; record[0x10] filled slots use
    // record[0x11] + 1.
    if (star_block) {
        std::array<Image, 8> lamp_images;
        std::array<bool, 8> lamp_loaded{};
        auto lamp_image = [&](int index) -> const Image* {
            if (index < 0 || index > 7) {
                index = 0;
            }
            if (!lamp_loaded[static_cast<std::size_t>(index)]) {
                lamp_loaded[static_cast<std::size_t>(index)] = true;
                load_sprite(kTipLampPaths[index], lamp_images[static_cast<std::size_t>(index)]);
            }
            const Image& image = lamp_images[static_cast<std::size_t>(index)];
            return image.width > 0 && image.height > 0 ? &image : nullptr;
        };
        for (int i = 0; i < display_stars; ++i) {
            const int sx = 2 + (i % 10) * 17;
            const int sy = stars_top + (i / 10) * 16;
            const int image_index = i < static_cast<int>(record->star_count)
                ? static_cast<int>(record->star_base) + 1 : 0;
            const Image* star = lamp_image(image_index);
            if (star == nullptr) {
                continue;
            }
            for (std::uint32_t y = 0; y < star->height; ++y) {
                for (std::uint32_t x = 0; x < star->width; ++x) {
                    const std::size_t offset = (static_cast<std::size_t>(y) * star->width + x) * 4;
                    const unsigned alpha = std::to_integer<unsigned>(star->rgba[offset + 3]);
                    if (alpha == 0) {
                        continue;
                    }
                    blend_pixel(panel_, sx + static_cast<int>(x), sy + static_cast<int>(y),
                        std::to_integer<unsigned char>(star->rgba[offset]),
                        std::to_integer<unsigned char>(star->rgba[offset + 1]),
                        std::to_integer<unsigned char>(star->rgba[offset + 2]),
                        static_cast<std::uint8_t>(alpha));
                }
            }
        }
    }

    // Tail stats lines at x=2.
    for (std::size_t i = 0; i < tail_lines.size(); ++i) {
        if (tail_lines[i].empty()) {
            continue;
        }
        const int y = tail_top + kLineHeight * static_cast<int>(i);
        draw_runs(panel_, 2, y, tail_lines[i], body, body_ref);
    }

    // Close button skin (32x24 A16/TGA; visible 26x22, overhangs 2 px).
    if (close_normal_.width == 0) {
        load_sprite("ComBtn/close3/default.tga", close_normal_);
    }
    if (close_pressed_.width == 0) {
        load_sprite("ComBtn/close3/pressed.tga", close_pressed_);
    }
    close_rect_ = LogicalRect{panel_w - kCloseInset, 0,
        close_normal_.width > 0 ? static_cast<int>(std::min<std::uint32_t>(close_normal_.width, 26)) : 26,
        close_normal_.height > 0 ? static_cast<int>(std::min<std::uint32_t>(close_normal_.height, 22)) : 22};
}

bool ItemDetailOverlay::handle_event(const WindowEvent& event) {
    using Type = WindowEvent::Type;
    if (!visible_) {
        return false;
    }
    switch (event.type) {
    case Type::resized:
        return false;
    case Type::input_cancelled:
        pressed_close_ = false;
        return false;
    case Type::key_down:
        if (event.key == VK_ESCAPE) {
            close();
        }
        return true;
    case Type::left_button_down: {
        if (!event.logical_position.has_value()) {
            return true;
        }
        const LogicalPoint point = *event.logical_position;
        const LogicalRect panel{panel_x_, panel_y_, panel_width_, panel_height_};
        if (!panel.contains(point)) {
            close();
            return true;
        }
        const LogicalRect close_bounds{
            panel_x_ + close_rect_.x, panel_y_ + close_rect_.y,
            close_rect_.width, close_rect_.height};
        pressed_close_ = close_bounds.contains(point);
        return true;
    }
    case Type::left_button_up: {
        if (pressed_close_ && event.logical_position.has_value()) {
            const LogicalPoint point = *event.logical_position;
            const LogicalRect close_bounds{
                panel_x_ + close_rect_.x, panel_y_ + close_rect_.y,
                close_rect_.width, close_rect_.height};
            if (close_bounds.contains(point)) {
                close();
            }
        }
        pressed_close_ = false;
        return true;
    }
    default:
        return true;
    }
}

void ItemDetailOverlay::render(SoftwareRenderer& renderer) {
    if (!visible_ || panel_.width == 0 || panel_.height == 0) {
        return;
    }
    panel_x_ = std::max(0, (static_cast<int>(renderer.width()) - panel_width_) / 2);
    panel_y_ = std::max(0, (static_cast<int>(renderer.height()) - panel_height_) / 2);
    renderer.draw(panel_, panel_x_, panel_y_);
    const Image& close_img = (pressed_close_ && close_pressed_.width > 0)
        ? close_pressed_ : close_normal_;
    if (close_img.width > 0 && close_img.height > 0) {
        renderer.draw(close_img, panel_x_ + panel_width_ - kCloseInset, panel_y_);
    }
}

} // namespace dhsh
