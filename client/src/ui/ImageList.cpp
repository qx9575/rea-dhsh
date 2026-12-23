#include "ui/ImageList.h"

#include "render/SoftwareRenderer.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <limits>
#include <string_view>
#include <unordered_map>
#include <utility>

namespace dhsh {
namespace {

std::string trim_copy(std::string_view value) {
    const auto ws = [](char c) {
        return c == ' ' || c == '\t' || c == '\r' || c == '\n';
    };
    std::size_t begin = 0;
    while (begin < value.size() && ws(value[begin])) ++begin;
    std::size_t end = value.size();
    while (end > begin && ws(value[end - 1])) --end;
    return std::string(value.substr(begin, end - begin));
}

std::string upper_copy(std::string_view value) {
    std::string out(value);
    std::transform(out.begin(), out.end(), out.begin(), [](char c) {
        return static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    });
    return out;
}

bool parse_int_value(std::string_view text, int& out) {
    const std::string part = trim_copy(scp_unquote(text));
    if (part.empty()) return false;
    try {
        std::size_t used = 0;
        out = std::stoi(part, &used);
        return used == part.size();
    } catch (const std::exception&) {
        return false;
    }
}

bool parse_fixed_ints(const std::string* property, std::size_t count,
    std::vector<int>& out) {
    if (property == nullptr) return false;
    std::vector<int> values;
    std::size_t pos = 0;
    std::string_view view(*property);
    while (pos <= view.size()) {
        const std::size_t comma = view.find(',', pos);
        const std::string_view part = view.substr(pos,
            comma == std::string_view::npos ? std::string_view::npos : comma - pos);
        int value = 0;
        if (!parse_int_value(part, value)) return false;
        values.push_back(value);
        if (comma == std::string_view::npos) break;
        pos = comma + 1;
    }
    if (values.size() != count) return false;
    out = std::move(values);
    return true;
}

bool parse_bool_prop(const ScpNode& node, const char* key, bool fallback) {
    const std::string* raw = node.property(key);
    if (raw == nullptr) return fallback;
    const std::string v = upper_copy(scp_unquote(*raw));
    if (v == "1" || v == "TRUE" || v == "YES") return true;
    if (v == "0" || v == "FALSE" || v == "NO") return false;
    return fallback;
}

int parse_named_int(const std::string* property,
    const std::unordered_map<std::string, int>& names, int min_v, int max_v,
    int fallback) {
    if (property == nullptr) return fallback;
    int value = 0;
    if (parse_int_value(*property, value)) {
        return value >= min_v && value <= max_v ? value : fallback;
    }
    const std::string key = upper_copy(scp_unquote(*property));
    auto it = names.find(key);
    if (it == names.end() && !key.starts_with("FSIMGLIST_")) {
        it = names.find("FSIMGLIST_" + key);
    }
    return it != names.end() ? it->second : fallback;
}

bool rects_overlap(const LogicalRect& a, const LogicalRect& b) {
    return a.x < b.x + b.width && a.x + a.width > b.x
        && a.y < b.y + b.height && a.y + a.height > b.y;
}

LogicalRect intersect_rect(const LogicalRect& a, const LogicalRect& b) {
    const int x0 = std::max(a.x, b.x);
    const int y0 = std::max(a.y, b.y);
    const int x1 = std::min<int>(a.x + a.width, b.x + b.width);
    const int y1 = std::min<int>(a.y + a.height, b.y + b.height);
    return {x0, y0, std::max(0, x1 - x0), std::max(0, y1 - y0)};
}

bool draw_clipped(SoftwareRenderer& renderer, const Image& src,
    LogicalPoint pos, const LogicalRect& clip) {
    const LogicalRect bounds{pos.x, pos.y, static_cast<int>(src.width),
        static_cast<int>(src.height)};
    const LogicalRect cut = intersect_rect(bounds, clip);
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

Image border_image(int width, int height, unsigned char r, unsigned char g,
    unsigned char b) {
    Image img;
    img.width = static_cast<std::uint32_t>(std::max(1, width));
    img.height = static_cast<std::uint32_t>(std::max(1, height));
    img.rgba.resize(static_cast<std::size_t>(img.width) * img.height * 4, std::byte{0});
    for (int y = 0; y < static_cast<int>(img.height); ++y) {
        for (int x = 0; x < static_cast<int>(img.width); ++x) {
            if (x != 0 && y != 0 && x != static_cast<int>(img.width) - 1
                && y != static_cast<int>(img.height) - 1) {
                continue;
            }
            const std::size_t i = (static_cast<std::size_t>(y) * img.width + x) * 4;
            img.rgba[i] = static_cast<std::byte>(r);
            img.rgba[i + 1] = static_cast<std::byte>(g);
            img.rgba[i + 2] = static_cast<std::byte>(b);
            img.rgba[i + 3] = std::byte{255};
        }
    }
    return img;
}

bool draw_item_text(SoftwareRenderer& renderer, std::string_view text,
    LogicalRect text_bounds, const LogicalRect& client_clip, COLORREF color) {
    if (text.empty()) return false;
    LogicalRect clip = intersect_rect(text_bounds, client_clip);
    clip = intersect_rect(clip, {0, 0, static_cast<int>(renderer.width()),
        static_cast<int>(renderer.height())});
    if (clip.width <= 0 || clip.height <= 0) return false;
    const int max_pixels = 16384;
    if (static_cast<std::size_t>(clip.width) * clip.height
        > static_cast<std::size_t>(max_pixels)) {
        clip.height = std::max(1, max_pixels / std::max(1, clip.width));
    }
    const Image text_image = rasterize_text_image(text, text_bounds, clip, color);
    if (text_image.width == 0 || text_image.height == 0) return false;
    return renderer.draw(text_image, clip.x, clip.y);
}

} // namespace

ImageList::ImageList(Widget& widget, Loader loader)
    : widget_(widget), loader_(std::move(loader)) {
    const ScpNode& node = widget.node();
    std::vector<int> values;
    if (parse_fixed_ints(node.property("PICRECT"), 4, values)
        && values[2] >= 1 && values[3] >= 1) {
        // Native PICRECT setter 0x8d5480 consumes width/height (fields 2,3);
        // field0/field1 are not written to the cell width/height fields.
        cell_w_ = values[2];
        cell_h_ = values[3];
    }
    if (parse_fixed_ints(node.property("SELRECT"), 4, values)) {
        sel_rect_ = {values[0], values[1], values[2], values[3]};
    }
    if (parse_fixed_ints(node.property("SELBMPOFFSET"), 2, values)) {
        sel_bmp_offset_ = {values[0], values[1]};
    }
    if (parse_fixed_ints(node.property("IMGOFFSET"), 2, values)) {
        img_offset_x_ = values[0];
        img_offset_y_ = values[1];
    }
    if (const std::string* tx = node.property("TEXTOFFSETX")) {
        int v = 0;
        if (parse_int_value(*tx, v)) text_offset_x_ = v;
    }
    if (const std::string* ty = node.property("TEXTOFFSETY")) {
        int v = 0;
        if (parse_int_value(*ty, v)) text_offset_y_ = v;
    }
    show_sel_ = parse_bool_prop(node, "SHOWSEL", true);
    always_select_ = parse_bool_prop(node, "ALWAYSSEL", false);
    always_first_ = parse_bool_prop(node, "ALWAYSFIRST", true);

    static const std::unordered_map<std::string, int> kShowTypes = {
        {"FSIMGLIST_IMGONLY", 0}, {"FSIMGLIST_TXTONLY", 1},
        {"FSIMGLIST_UPDOWN", 2}, {"FSIMGLIST_LEFTRIGHT", 3},
        {"FSIMGLIST_UPON", 4}, {"FSIMGLIST_UDCENTER", 5},
        {"FSIMGLIST_LRCENTER", 6}, {"FSIMGLIST_UPONCENTER", 7},
        {"FSIMGLIST_TXTONLYEX", 8}, {"FSIMGLIST_UPDOWNEX", 9},
        {"FSIMGLIST_LEFTRIGHTEX", 10}, {"FSIMGLIST_DRAWEX", 11},
    };
    // Native SHOWTYPE parser 0x91e120 accepts 0..11 (cmp 0xc).
    show_type_ = parse_named_int(node.property("SHOWTYPE"), kShowTypes, 0, 11, 0);

    static const std::unordered_map<std::string, int> kAutoScroll = {
        {"FSSCCTL_SHOWTYPE_NONE", 0}, {"FSSCCTL_SHOWTYPE_VER", 1},
        {"FSSCCTL_SHOWTYPE_HOR", 2},
    };
    // Native IMGLIST AUTOSCROLL parser 0x91e020 accepts 0..2 (cmp 3) and
    // setter 0x8e1220 stores it in +0x260; 1 is the row-major vertical-scroll
    // flow (targets with AUTOSCROLL=1 all declare a narrow vertical SCROLL),
    // 2 selects column-major horizontal flow in layout 0x8d55d0.
    auto_scroll_ = parse_named_int(node.property("AUTOSCROLL"), kAutoScroll, 0, 2, 0);

    if (const std::string* sel_bmp = node.property("SELBMP")) {
        const std::string path = scp_unquote(*sel_bmp);
        if (!path.empty() && loader_) {
            sel_bmp_ = loader_(path);
        }
    }
}

int ImageList::add_item(const ImageListItem& item) {
    Entry entry;
    entry.spec = item;
    if (!item.icon.empty() && loader_) {
        entry.icon = loader_(item.icon);
    }
    items_.push_back(std::move(entry));
    set_scroll_offset(scroll_offset_);
    return static_cast<int>(items_.size()) - 1;
}

bool ImageList::remove_item(std::size_t index) {
    if (index >= items_.size()) return false;
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(index));
    if (selected_ >= static_cast<int>(items_.size())) {
        selected_ = items_.empty() ? -1 : static_cast<int>(items_.size()) - 1;
    }
    if (hovered_ >= static_cast<int>(items_.size())) hovered_ = -1;
    set_scroll_offset(scroll_offset_);
    return true;
}

void ImageList::clear_items() {
    items_.clear();
    if (always_first_) scroll_offset_ = 0;
    selected_ = -1;
    hovered_ = -1;
}

bool ImageList::select(int index) {
    const int before = selected_;
    if (index >= 0 && index < static_cast<int>(items_.size())) {
        selected_ = index;
    } else {
        selected_ = -1;
    }
    return selected_ != before;
}

std::optional<std::string> ImageList::hovered_item_tip() const {
    if (hovered_ < 0 || hovered_ >= static_cast<int>(items_.size())) {
        return std::nullopt;
    }
    const std::string& tip = items_[static_cast<std::size_t>(hovered_)].spec.tip;
    return tip.empty() ? std::nullopt : std::optional<std::string>(tip);
}

void ImageList::set_spacing(int spacing_x, int spacing_y) noexcept {
    spacing_x_ = std::max(0, spacing_x);
    spacing_y_ = std::max(0, spacing_y);
    set_scroll_offset(scroll_offset_);
}

int ImageList::columns_per_row() const noexcept {
    if (cell_w_ <= 0 || spacing_x_ < 0) return 0;
    const LogicalRect client = client_area();
    const int denom = cell_w_ + spacing_x_;
    return denom > 0 ? (client.width + spacing_x_) / denom : 0;
}

int ImageList::rows_per_column() const noexcept {
    if (cell_h_ <= 0 || spacing_y_ < 0) return 0;
    const LogicalRect client = client_area();
    const int denom = cell_h_ + spacing_y_;
    return denom > 0 ? (client.height + spacing_y_) / denom : 0;
}

int ImageList::max_scroll_offset() const noexcept {
    if (items_.empty() || cell_w_ <= 0 || cell_h_ <= 0) return 0;
    if (auto_scroll_ == 2) {
        const int rows = rows_per_column();
        const int visible_cols = std::max(1, columns_per_row());
        if (rows < 1) return 0;
        const int total_cols = static_cast<int>(
            (items_.size() + rows - 1) / rows);
        return std::max(0, total_cols - visible_cols);
    }
    const int cols = columns_per_row();
    const int rows_per_page = std::max(1, rows_per_column());
    if (cols < 1) return 0;
    const int total_rows = static_cast<int>((items_.size() + cols - 1) / cols);
    return std::max(0, total_rows - rows_per_page);
}

void ImageList::set_scroll_offset(int offset) noexcept {
    scroll_offset_ = std::clamp(offset, 0, max_scroll_offset());
}

bool ImageList::scroll_by(int delta_lines) noexcept {
    if (max_scroll_offset() <= 0 || delta_lines == 0) return false;
    const int before = scroll_offset_;
    set_scroll_offset(scroll_offset_ + delta_lines);
    return scroll_offset_ != before;
}

LogicalRect ImageList::client_area() const {
    const auto& c = widget_.client_rect();
    if (c.has_value()) {
        return {c->x, c->y,
            c->width > 0 ? c->width : widget_.bounds().width,
            c->height > 0 ? c->height : widget_.bounds().height};
    }
    return {0, 0, widget_.bounds().width, widget_.bounds().height};
}

LogicalRect ImageList::client_area_abs() const {
    const LogicalRect c = client_area();
    return {widget_.bounds().x + c.x, widget_.bounds().y + c.y, c.width, c.height};
}

std::optional<LogicalRect> ImageList::item_rect(int index) const {
    if (index < 0 || index >= static_cast<int>(items_.size())
        || cell_w_ <= 0 || cell_h_ <= 0) {
        return std::nullopt;
    }
    const LogicalRect c = client_area();
    int col = 0;
    int row = 0;
    if (auto_scroll_ == 2) {
        const int per = rows_per_column();
        if (per < 1) return std::nullopt;
        const int local = index - scroll_offset_ * per;
        if (local < 0) return std::nullopt;
        col = local / per;
        row = local % per;
    } else {
        const int per = columns_per_row();
        if (per < 1) return std::nullopt;
        const int local = index - scroll_offset_ * per;
        if (local < 0) return std::nullopt;
        row = local / per;
        col = local % per;
    }
    return LogicalRect{
        widget_.bounds().x + c.x + col * (cell_w_ + spacing_x_),
        widget_.bounds().y + c.y + row * (cell_h_ + spacing_y_),
        cell_w_, cell_h_};
}

int ImageList::item_index_at(LogicalPoint point) const {
    if (cell_w_ <= 0 || cell_h_ <= 0 || items_.empty()) return -1;
    const LogicalRect c = client_area_abs();
    const int rel_x = point.x - c.x;
    const int rel_y = point.y - c.y;
    if (rel_x < 0 || rel_x >= c.width || rel_y < 0 || rel_y >= c.height) {
        return -1;
    }
    const int dx = cell_w_ + spacing_x_;
    const int dy = cell_h_ + spacing_y_;
    if (dx <= 0 || dy <= 0) return -1;
    const int col = (rel_x + spacing_x_) / dx;
    const int row = (rel_y + spacing_y_) / dy;
    int index = -1;
    if (auto_scroll_ == 2) {
        const int per = rows_per_column();
        if (per < 1) return -1;
        index = (scroll_offset_ + col) * per + row;
    } else {
        const int per = columns_per_row();
        if (per < 1) return -1;
        index = (scroll_offset_ + row) * per + col;
    }
    return index >= 0 && index < static_cast<int>(items_.size()) ? index : -1;
}

bool ImageList::on_left_down(LogicalPoint point) {
    if (!widget_.visible() || !widget_.enabled()
        || !client_area_abs().contains(point)) {
        pressed_inside_ = false;
        return false;
    }
    pressed_inside_ = true;
    return true;
}

bool ImageList::on_left_up(LogicalPoint point) {
    (void)point;
    const bool had = pressed_inside_;
    pressed_inside_ = false;
    return had;
}

bool ImageList::on_mouse_move(LogicalPoint point) {
    const int next = widget_.visible() && widget_.enabled()
        ? item_index_at(point) : -1;
    const bool changed = next != hovered_;
    hovered_ = next;
    return changed;
}

bool ImageList::on_wheel(int delta) {
    if (max_scroll_offset() <= 0 || delta == 0) return false;
    const int lines = delta / 120 != 0 ? delta / 120 : (delta > 0 ? 1 : -1);
    const bool moved = scroll_by(-lines);
    if (moved) {
        // Native FSImgList relayout (0x8d8360, call site 0x8d85bd) emits
        // FSM_LISTSCROLL (0x2d) with value=0 and param/position when scrolled.
        notices_.push_back({"FSM_LISTSCROLL", 0, scroll_offset_});
    }
    return moved;
}

std::vector<ControlNotice> ImageList::take_notices() {
    std::vector<ControlNotice> out;
    out.swap(notices_);
    return out;
}

bool ImageList::render(SoftwareRenderer& renderer) {
    if (!widget_.visible() || !widget_.supported() || items_.empty()) {
        return false;
    }
    const LogicalRect client_clip = intersect_rect(client_area_abs(),
        {0, 0, static_cast<int>(renderer.width()), static_cast<int>(renderer.height())});
    if (client_clip.width <= 0 || client_clip.height <= 0) return false;

    const bool vertical_mode = auto_scroll_ != 2;
    const int per_line = vertical_mode ? columns_per_row() : rows_per_column();
    const int cross_visible = vertical_mode
        ? std::max(1, rows_per_column()) : std::max(1, columns_per_row());
    if (per_line < 1) return false;

    bool changed = false;
    const int max_slots = per_line * cross_visible;
    const int start_index = scroll_offset_ * per_line;
    const COLORREF text_color = scp_color_property(widget_.node(), "TEXTCOLOR")
        .value_or(RGB(255, 255, 255));

    for (int slot = 0; slot < max_slots; ++slot) {
        const int index = start_index + slot;
        if (index < 0 || index >= static_cast<int>(items_.size())) break;
        const auto rect_opt = item_rect(index);
        if (!rect_opt.has_value()) continue;
        const LogicalRect cell = *rect_opt;
        if (!rects_overlap(cell, client_clip)) continue;

        const Entry& entry = items_[static_cast<std::size_t>(index)];
        // Layout families follow verified ENUM_FSIMGLIST_TYPE comments in
        // defines.scp (0 IMGONLY, 1 TXTONLY, 2 UPDOWN, 3 LEFTRIGHT, 4 UPON;
        // Lua constants extend 5..11 with center/EX variants).
        const int mode = show_type_;
        const bool text_only = mode == 1 || mode == 8;
        const bool updown = mode == 2 || mode == 5 || mode == 9;
        const bool leftright = mode == 3 || mode == 6 || mode == 10;
        const bool centered = mode == 5 || mode == 6 || mode == 7;

        int icon_w = 0;
        int icon_h = 0;
        LogicalPoint icon_pos{cell.x + img_offset_x_, cell.y + img_offset_y_};
        if (!text_only && entry.icon.has_value()) {
            icon_w = static_cast<int>(entry.icon->width);
            icon_h = static_cast<int>(entry.icon->height);
            if (updown || (mode == 7) || (mode == 4 && centered)) {
                icon_pos.x = cell.x + (cell.width - icon_w) / 2 + img_offset_x_;
            }
            if (mode == 7 || (mode == 5 && !updown)) {
                icon_pos.y = cell.y + (cell.height - icon_h) / 2 + img_offset_y_;
            }
            changed = draw_clipped(renderer, *entry.icon, icon_pos, client_clip) || changed;
        }

        if (!entry.spec.text.empty()) {
            LogicalRect tb{cell.x + text_offset_x_, cell.y + text_offset_y_,
                cell.width, 16};
            if (updown) {
                tb.x = cell.x + text_offset_x_;
                tb.y = icon_pos.y + icon_h + 2 + text_offset_y_;
                tb.height = std::max(1, cell.y + cell.height - tb.y);
            } else if (leftright) {
                tb.x = cell.x + (text_only ? 0 : icon_w + 4) + text_offset_x_;
                tb.y = cell.y + text_offset_y_;
                tb.width = std::max(1, cell.x + cell.width - tb.x);
            }
            changed = draw_item_text(renderer, entry.spec.text, tb, client_clip, text_color) || changed;
        }

        if (show_sel_ && index == selected_) {
            int sel_w = sel_rect_.width;
            int sel_h = sel_rect_.height;
            LogicalRect sel_r = sel_rect_;
            if (sel_w == 0 || sel_h == 0) {
                sel_w = icon_w > 0 ? icon_w : cell.width;
                sel_h = icon_h > 0 ? icon_h : cell.height;
                sel_r = {0, 0, sel_w, sel_h};
            }
            if (sel_bmp_.has_value()) {
                const LogicalPoint sp{
                    cell.x + sel_r.x + sel_bmp_offset_.x,
                    cell.y + sel_r.y + sel_bmp_offset_.y};
                changed = draw_clipped(renderer, *sel_bmp_, sp, client_clip) || changed;
            } else {
                const Image border = border_image(sel_r.width > 0 ? sel_r.width : sel_w,
                    sel_r.height > 0 ? sel_r.height : sel_h, 255, 220, 80);
                const LogicalPoint sp{cell.x + sel_r.x + sel_bmp_offset_.x,
                    cell.y + sel_r.y + sel_bmp_offset_.y};
                changed = draw_clipped(renderer, border, sp, client_clip) || changed;
            }
        }
    }
    return changed;
}

} // namespace dhsh
