#include "ui/Widget.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

namespace dhsh {
namespace {

std::string upper(std::string_view value) {
    std::string result(value);
    std::transform(result.begin(), result.end(), result.begin(), [](char c) {
        return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    });
    return result;
}

std::string trim(std::string_view value) {
    std::size_t begin = 0;
    while (begin < value.size()
        && std::isspace(static_cast<unsigned char>(value[begin]))) {
        ++begin;
    }
    std::size_t end = value.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(value[end - 1]))) {
        --end;
    }
    return std::string(value.substr(begin, end - begin));
}

bool boolean_property(const ScpNode& node, std::string_view name, bool fallback) {
    const std::string* value = node.property(name);
    if (value == nullptr) {
        return fallback;
    }
    const std::string normalized = upper(scp_unquote(*value));
    if (normalized == "1" || normalized == "TRUE" || normalized == "YES") {
        return true;
    }
    if (normalized == "0" || normalized == "FALSE" || normalized == "NO") {
        return false;
    }
    return fallback;
}

WidgetType widget_type(std::string_view type) {
    const std::string normalized = upper(type);
    if (normalized == "WIN") {
        return WidgetType::window;
    }
    if (normalized == "BUTTON") {
        return WidgetType::button;
    }
    if (normalized == "STATIC") {
        return WidgetType::static_text;
    }
    if (normalized == "EDIT") {
        return WidgetType::edit;
    }
    if (normalized == "LISTVIEWEX") {
        return WidgetType::list_view_ex;
    }
    if (normalized == "RICHEDIT") {
        return WidgetType::rich_edit;
    }
    if (normalized == "COMBOBOX") {
        return WidgetType::combo_box;
    }
    if (normalized == "SCROLL") {
        return WidgetType::scroll;
    }
    if (normalized == "CHECKBOX") {
        return WidgetType::check_box;
    }
    if (normalized == "TWOSTBTN") {
        return WidgetType::two_state_button;
    }
    if (normalized == "IMGLIST") {
        return WidgetType::image_list;
    }
    if (normalized == "LISTVIEW") {
        return WidgetType::list_view;
    }
    if (normalized == "TXTLIST") {
        return WidgetType::txt_list;
    }
    if (normalized == "RICHTEXT") {
        return WidgetType::rich_text;
    }
    if (normalized == "TREEVIEW") {
        return WidgetType::tree_view;
    }
    if (normalized == "RADIOGROUP") {
        return WidgetType::radio_group;
    }
    if (normalized == "RATEBAR") {
        return WidgetType::rate_bar;
    }
    if (normalized == "SPIN") {
        return WidgetType::spin;
    }
    return WidgetType::unsupported;
}

// CLIENTRECT is advisory layout metadata; a malformed value disables the
// client area instead of failing widget construction.
std::optional<LogicalRect> client_rect_property(const ScpNode& node) {
    const std::string* value = node.property("CLIENTRECT");
    if (value == nullptr) {
        return std::nullopt;
    }
    LogicalRect rect;
    std::size_t position = 0;
    for (std::size_t index = 0; index < 4; ++index) {
        const std::size_t comma = value->find(',', position);
        const std::string part = trim(std::string_view(*value).substr(position,
            comma == std::string::npos ? std::string_view::npos : comma - position));
        if (part.empty()) {
            return std::nullopt;
        }
        char* end = nullptr;
        const long long component = std::strtoll(part.c_str(), &end, 10);
        if (end == nullptr || *end != '\0'
            || component < std::numeric_limits<std::int32_t>::min()
            || component > std::numeric_limits<std::int32_t>::max()) {
            return std::nullopt;
        }
        const auto narrow = static_cast<std::int32_t>(component);
        switch (index) {
        case 0: rect.x = narrow; break;
        case 1: rect.y = narrow; break;
        case 2: rect.width = narrow; break;
        default: rect.height = narrow; break;
        }
        if (index + 1 < 4) {
            if (comma == std::string::npos) {
                return std::nullopt;
            }
            position = comma + 1;
        }
    }
    if (rect.width < 0 || rect.height < 0) {
        return std::nullopt;
    }
    return rect;
}

const ScpNode& require_node(const ScpNode* node) {
    if (node == nullptr) {
        throw std::invalid_argument("Widget requires an SCP node");
    }
    return *node;
}

} // namespace

Widget::Widget(const ScpNode* node, std::string source_file,
    LogicalRect bounds, bool visible)
    : Widget(require_node(node), std::move(source_file), bounds, visible) {
}

Widget::Widget(const ScpNode& node, std::string source_file,
    LogicalRect bounds, bool visible)
    : node_(&node), source_file_(std::move(source_file)),
      bounds_(bounds), client_rect_(client_rect_property(node)),
      type_(widget_type(node_->type)),
      parent_visible_(visible),
      local_visible_(!boolean_property(*node_, "HIDE", false)),
      visible_(parent_visible_ && local_visible_),
      enabled_(boolean_property(*node_, "ENABLE", true)),
      checked_(boolean_property(*node_, "ISCHECKED", false)) {
    if (const std::string* name = node_->property("NAME")) {
        name_ = scp_unquote(*name);
    } else {
        name_ = "<unnamed:" + std::to_string(node_->line) + ">";
    }
    if (const std::string* text = node_->property("TEXT")) {
        text_ = scp_unquote(*text);
    }
}

// Native FSButton SetState (1.50.45 0x8d4340 -> 0x8d4390/0x8d43b2) and skin
// load (0x8d4980..0x8d49fb) size +0xa8/+0xac from the image while +0x26c is 0.
// Keep layout bounds_ from SCP RECT (hosts/tests place and click by it), and
// for APG WINDOW buttons whose skin overflows the RECT use the drawn image
// area (render draws natural size at bounds.x/y); palace tab_0 RECT is
// 116x33 while btn_graph.apg is 32x88. Skins contained in RECT keep bounds_.
LogicalRect Widget::hit_bounds() const noexcept {
    if (render_scale_ == 256) {
        if (type_ == WidgetType::button && node_ != nullptr
            && node_->kind == "WINDOW"
            && node_->property("BMPPATHAPG") != nullptr) {
            const Image* current = image();
            if (current != nullptr && current->width >= 8 && current->height >= 8
                && current->width <= static_cast<std::uint32_t>(
                    std::numeric_limits<std::int32_t>::max())
                && current->height <= static_cast<std::uint32_t>(
                    std::numeric_limits<std::int32_t>::max())) {
                const auto iw = static_cast<std::int32_t>(current->width);
                const auto ih = static_cast<std::int32_t>(current->height);
                if (iw > bounds_.width || ih > bounds_.height) {
                    return {bounds_.x, bounds_.y, iw, ih};
                }
            }
        }
        return bounds_;
    }
    if (!images_[0].has_value()) {
        return bounds_;
    }
    const Image& source = *images_[0];
    const auto width = static_cast<std::int32_t>(
        (static_cast<std::uint64_t>(source.width) * render_scale_) >> 8);
    const auto height = static_cast<std::int32_t>(
        (static_cast<std::uint64_t>(source.height) * render_scale_) >> 8);
    return {bounds_.x + (bounds_.width - width) / 2,
        bounds_.y + bounds_.height - height, width, height};
}

const Image* Widget::image() const noexcept {
    return image(WidgetImageState::normal);
}

const Image* Widget::image(WidgetImageState state) const noexcept {
    if (state == WidgetImageState::selected_disabled
        && !images_[static_cast<std::size_t>(state)].has_value()) {
        // Native FS2StButton::SetState falls back to index (state & 1),
        // which for state 3 is the Selected image rather than Disable.
        state = WidgetImageState::selected;
    }
    const auto& selected = images_[static_cast<std::size_t>(state)];
    if (selected.has_value()) {
        return &*selected;
    }
    const auto& normal = images_[static_cast<std::size_t>(WidgetImageState::normal)];
    return normal.has_value() ? &*normal : nullptr;
}

bool Widget::intercepts_input() const noexcept {
    return visible_ && supported()
        && (images_[0].has_value() || !text_.empty() || type_ == WidgetType::button
            || type_ == WidgetType::edit || type_ == WidgetType::list_view_ex
            || type_ == WidgetType::rich_edit || type_ == WidgetType::combo_box
            || type_ == WidgetType::check_box
            || type_ == WidgetType::two_state_button
            || type_ == WidgetType::image_list
            || type_ == WidgetType::list_view
            || type_ == WidgetType::txt_list
            || type_ == WidgetType::rich_text
            || type_ == WidgetType::tree_view
            || type_ == WidgetType::radio_group
            || type_ == WidgetType::scroll
            || type_ == WidgetType::rate_bar
            || node_->property("MESSAGE") != nullptr);
}

void Widget::set_image(Image image) {
    set_image(WidgetImageState::normal, std::move(image));
}

void Widget::set_image(WidgetImageState state, Image image) {
    images_[static_cast<std::size_t>(state)] = std::move(image);
}

std::optional<COLORREF> scp_color_property(
    const ScpNode& node, std::string_view name) {
    const std::string* value = node.property(name);
    if (value == nullptr) {
        return std::nullopt;
    }
    unsigned red = 255;
    unsigned green = 255;
    unsigned blue = 255;
    if (std::sscanf(value->c_str(), "%u,%u,%u", &red, &green, &blue) != 3) {
        return std::nullopt;
    }
    return RGB(std::min(red, 255U), std::min(green, 255U), std::min(blue, 255U));
}

std::size_t utf8_advance(std::string_view text, std::size_t offset,
    long long delta) {
    offset = std::min(offset, text.size());
    while (delta > 0 && offset < text.size()) {
        do {
            ++offset;
        } while (offset < text.size()
            && (static_cast<unsigned char>(text[offset]) & 0xc0U) == 0x80U);
        --delta;
    }
    while (delta < 0 && offset > 0) {
        do {
            --offset;
        } while (offset > 0
            && (static_cast<unsigned char>(text[offset]) & 0xc0U) == 0x80U);
        ++delta;
    }
    return offset;
}

namespace {

std::wstring utf8_to_wide(std::string_view text) {
    if (text.empty()) {
        return {};
    }
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
        text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (length <= 0) {
        return {};
    }
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(),
        static_cast<int>(text.size()), result.data(), length);
    return result;
}

} // namespace

HFONT create_default_ui_font() {
    // Original 1.50.35 uses a compact 12px Chinese UI default: the known
    // input sample "test111" has a 39x8 dark-ink core. The earlier YaHei 14
    // approximation rasterized the same sample at 46x11 and visibly changed
    // every Chinese glyph. No widget-name or label-specific styling is used.
    return CreateFontW(-12, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"SimSun");
}

int default_ui_list_row_height() {
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = create_default_ui_font();
    HGDIOBJ old_font = dc != nullptr && font != nullptr ? SelectObject(dc, font) : nullptr;
    TEXTMETRICW metrics{};
    const bool measured = dc != nullptr && GetTextMetricsW(dc, &metrics) != FALSE;
    if (old_font != nullptr) {
        SelectObject(dc, old_font);
    }
    if (font != nullptr) {
        DeleteObject(font);
    }
    if (dc != nullptr) {
        DeleteDC(dc);
    }
    // Fail closed to one visible line if GDI cannot provide metrics; normal
    // execution always uses the shared font's measured height and leading.
    const int line_height = measured
        ? static_cast<int>(metrics.tmHeight + metrics.tmExternalLeading) : 1;
    return std::max(1, line_height + 4);
}

int measure_ui_text_width(std::string_view text) {
    if (text.empty()) return 0;
    const std::wstring wide = utf8_to_wide(text);
    if (wide.empty()) return 0;
    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = create_default_ui_font();
    const HGDIOBJ old_font = (dc != nullptr && font != nullptr)
        ? SelectObject(dc, font) : nullptr;
    SIZE size{0, 0};
    const bool ok = dc != nullptr
        && GetTextExtentPoint32W(dc, wide.data(), static_cast<int>(wide.size()), &size) != FALSE;
    if (old_font != nullptr) SelectObject(dc, old_font);
    if (font != nullptr) DeleteObject(font);
    if (dc != nullptr) DeleteDC(dc);
    return ok ? std::max(1, static_cast<int>(size.cx)) : static_cast<int>(wide.size()) * 8;
}

Image rasterize_text_image(std::string_view text, const LogicalRect& bounds,
    const LogicalRect& clip, COLORREF color, bool centered) {
    Image result;
    if (clip.width <= 0 || clip.height <= 0 || text.empty()) {
        return result;
    }
    const std::wstring wide = utf8_to_wide(text);
    if (wide.empty()) {
        return result;
    }
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = clip.width;
    info.bmiHeader.biHeight = -clip.height;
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
    HFONT font = create_default_ui_font();
    const HGDIOBJ old_font = font != nullptr ? SelectObject(dc, font) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    // Rasterize white coverage on the transparent black DIB. Using the final
    // text color here makes black text indistinguishable from the background
    // and gives dark colors incorrect alpha; the requested color is applied
    // below after coverage has been measured.
    SetTextColor(dc, RGB(255, 255, 255));
    RECT rect{bounds.x - clip.x, bounds.y - clip.y,
        bounds.x - clip.x + bounds.width, bounds.y - clip.y + bounds.height};
    DrawTextW(dc, wide.data(), static_cast<int>(wide.size()), &rect,
        (centered ? DT_CENTER | DT_VCENTER : DT_LEFT)
        | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    GdiFlush();

    result.width = static_cast<std::uint32_t>(clip.width);
    result.height = static_cast<std::uint32_t>(clip.height);
    result.rgba.resize(static_cast<std::size_t>(clip.width) * clip.height * 4);
    const auto* source = static_cast<const std::uint8_t*>(pixels);
    for (std::size_t offset = 0; offset < result.rgba.size(); offset += 4) {
        const unsigned coverage = std::max({source[offset], source[offset + 1],
            source[offset + 2]});
        result.rgba[offset] = std::byte{GetRValue(color)};
        result.rgba[offset + 1] = std::byte{GetGValue(color)};
        result.rgba[offset + 2] = std::byte{GetBValue(color)};
        result.rgba[offset + 3] = std::byte{static_cast<std::uint8_t>(coverage)};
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

} // namespace dhsh
