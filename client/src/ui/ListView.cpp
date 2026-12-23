#include "ui/ListView.h"

#include "render/SoftwareRenderer.h"
#include "ui/ControlCommon.h"

namespace dhsh {
using namespace ctl_detail;

ListView::ListView(Widget& widget) : widget_(widget) {
    const ScpNode& node = widget.node();
    columns_ = std::max(1, parse_int_prop(node, "COLUMNNUM", 1));
    for (const int w : parse_csv_ints(node.property("COLUMNWIDTH"))) {
        if (w > 0) col_widths_.push_back(w);
    }
    line_height_ = std::max(1, parse_int_prop(node, "LINEHEIGHT", 12));
    line_space_ = std::max(0, parse_int_prop(node, "LINESPACE", 0));
    draw_txt_type_ = parse_int_prop(node, "DRAWTXTTYPE", 2);
    sel_hl_type_ = parse_int_prop(node, "SELHLTYPE", 0);
    multi_select_ = parse_bool_prop(node, "MULTISELECT", false)
        || parse_int_prop(node, "MULTISELECT", 0) != 0;
    select_type_ = parse_int_prop(node, "SELECTTYPE", 15);
    move_highlight_ = parse_bool_prop(node, "MOVEHL", false)
        || parse_int_prop(node, "MOVEHL", 0) != 0;
    show_versc_ = parse_int_prop(node, "SHOWVERSC", 2);
    const ArgbColor sel = parse_color_prop(node, "SELHLCOLOR", {RGB(0, 0, 255), 110U});
    sel_hl_color_ = sel.color;
    sel_hl_alpha_ = sel.alpha == 0 ? 100U : sel.alpha;
    text_color_ = scp_color_property(node, "TEXTCOLOR").value_or(RGB(255, 255, 255));

    for (const auto& [key, value] : node.properties) {
        if (key == "ADDTEXT") {
            add_text(scp_unquote(value));
        }
    }
}

int ListView::add_item(const Item& item) {
    items_.push_back(item);
    selected_flags_.push_back(false);
    clamp_scroll();
    return static_cast<int>(items_.size()) - 1;
}

int ListView::add_text(const std::string& text, const std::string& tip) {
    Item item;
    item.text = text;
    item.tip = tip;
    if (text.find('\t') != std::string::npos) {
        std::size_t pos = 0;
        while (pos <= text.size()) {
            const std::size_t tab = text.find('\t', pos);
            item.columns.push_back(text.substr(pos,
                tab == std::string::npos ? std::string::npos : tab - pos));
            if (tab == std::string::npos) break;
            pos = tab + 1;
        }
    }
    return add_item(item);
}

bool ListView::remove_item(std::size_t index) {
    if (index >= items_.size()) return false;
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(index));
    selected_flags_.erase(selected_flags_.begin() + static_cast<std::ptrdiff_t>(index));
    if (index < selected_flags_.size()) {
        // Recompute primary index from remaining selected flags.
        selected_ = -1;
        for (std::size_t i = 0; i < selected_flags_.size(); ++i) {
            if (selected_flags_[i]) { selected_ = static_cast<int>(i); break; }
        }
    }
    if (selected_ >= static_cast<int>(items_.size())) selected_ = -1;
    if (hovered_ >= static_cast<int>(items_.size())) hovered_ = -1;
    clamp_scroll();
    return true;
}

void ListView::clear_items() {
    items_.clear();
    selected_flags_.clear();
    selected_ = -1;
    hovered_ = -1;
    scroll_offset_ = 0;
}

bool ListView::is_item_selected(std::size_t index) const {
    return index < selected_flags_.size() && selected_flags_[index];
}

bool ListView::select(int index) {
    const int before = selected_;
    const std::vector<bool> before_flags = selected_flags_;
    std::fill(selected_flags_.begin(), selected_flags_.end(), false);
    if (index >= 0 && index < static_cast<int>(items_.size()) && items_[index].enabled) {
        selected_ = index;
        selected_flags_[index] = true;
    } else {
        selected_ = -1;
    }
    return selected_ != before || before_flags != selected_flags_;
}

std::optional<std::string> ListView::item_tooltip() const {
    if (hovered_ < 0 || hovered_ >= static_cast<int>(items_.size())) {
        return std::nullopt;
    }
    const std::string& tip = items_[static_cast<std::size_t>(hovered_)].tip;
    return tip.empty() ? std::nullopt : std::optional<std::string>(tip);
}

int ListView::column_width(int col) const {
    if (col < 0 || col >= columns_) return 0;
    if (col < static_cast<int>(col_widths_.size()) && col_widths_[col] > 0) {
        return col_widths_[col];
    }
    return std::max(1, client_area().width / std::max(1, columns_));
}

std::vector<int> ListView::column_widths() const {
    std::vector<int> result;
    result.reserve(static_cast<std::size_t>(columns_));
    for (int c = 0; c < columns_; ++c) result.push_back(column_width(c));
    return result;
}

LogicalRect ListView::client_area() const {
    return client_area_rel(widget_);
}

LogicalRect ListView::client_area_abs() const {
    return ctl_detail::client_area_abs(widget_);
}

int ListView::max_scroll_offset() const noexcept {
    const int lh = std::max(1, row_pitch());
    const int visible_rows = std::max(1, client_area().height / lh);
    return std::max(0, static_cast<int>(items_.size()) - visible_rows);
}

void ListView::clamp_scroll() noexcept {
    set_scroll_offset(scroll_offset_);
}

void ListView::set_scroll_offset(int offset) noexcept {
    scroll_offset_ = std::clamp(offset, 0, max_scroll_offset());
}

bool ListView::scroll_by(int rows) noexcept {
    if (rows == 0 || max_scroll_offset() <= 0) return false;
    const int before = scroll_offset_;
    set_scroll_offset(scroll_offset_ + rows);
    return scroll_offset_ != before;
}

std::optional<LogicalRect> ListView::item_rect(int index) const {
    if (index < 0 || index >= static_cast<int>(items_.size()) || line_height_ <= 0) {
        return std::nullopt;
    }
    const LogicalRect client = client_area_abs();
    const int local_row = index - scroll_offset_;
    return LogicalRect{client.x, client.y + local_row * row_pitch(),
        client.width, line_height_};
}

int ListView::item_index_at(LogicalPoint point) const {
    const LogicalRect client = client_area_abs();
    if (!client.contains(point) || items_.empty() || line_height_ <= 0) return -1;
    int y = 0;
    const int pitch = row_pitch();
    const int rel_y = point.y - client.y;
    for (int i = scroll_offset_; i < static_cast<int>(items_.size()); ++i) {
        if (y > client.height) break;
        if (rel_y >= y && rel_y < y + line_height_) return i;
        y += pitch;
    }
    return -1;
}

int ListView::column_index_at(LogicalPoint point) const {
    const LogicalRect client = client_area_abs();
    if (!client.contains(point)) return -1;
    int x = client.x;
    for (int c = 0; c < columns_; ++c) {
        const int w = column_width(c);
        if (point.x >= x && point.x < x + w) return c;
        x += w;
    }
    return -1;
}

void ListView::apply_selection(int hit) {
    if (hit >= 0) {
        if (!items_[static_cast<std::size_t>(hit)].enabled) return;
        if (!multi_select_) {
            std::fill(selected_flags_.begin(), selected_flags_.end(), false);
            selected_flags_[static_cast<std::size_t>(hit)] = true;
            selected_ = hit;
        } else {
            selected_flags_[static_cast<std::size_t>(hit)] =
                !selected_flags_[static_cast<std::size_t>(hit)];
            if (selected_flags_[static_cast<std::size_t>(hit)]) selected_ = hit;
            else if (selected_ == hit) selected_ = -1;
        }
        notices_.push_back({"FSM_LIST_SELECTED", selected_, selected_});
        return;
    }
    if (!multi_select_) {
        std::fill(selected_flags_.begin(), selected_flags_.end(), false);
        selected_ = -1;
        notices_.push_back({"FSM_LIST_SELECTED", -1, -1});
    }
}

void ListView::apply_click(LogicalPoint point) {
    if (!client_area_abs().contains(point)) return;
    apply_selection(item_index_at(point));
}

bool ListView::on_left_down(LogicalPoint point) {
    if (!widget_.visible() || !widget_.enabled()) return false;
    pressed_inside_ = client_area_abs().contains(point);
    if (!pressed_inside_) return false;
    if (select_type_ & 1) {
        if (select_type_ & 2) apply_click(point);
    }
    return true;
}

bool ListView::on_left_up(LogicalPoint point) {
    const bool was_pressed = pressed_inside_;
    pressed_inside_ = false;
    if (!widget_.enabled() || !was_pressed) return false;
    if (!(select_type_ & 1)) {
        if (select_type_ & 2) apply_click(point);
    }
    return true;
}

bool ListView::on_mouse_move(LogicalPoint point) {
    const int next = widget_.enabled() ? item_index_at(point) : -1;
    const bool changed = next != hovered_;
    if (changed) {
        hovered_ = next;
        if (next >= 0) {
            notices_.push_back({"FSM_LISTVIEWITEMTIP", next, next});
        }
    }
    return changed;
}

bool ListView::on_wheel(int delta) {
    if (delta == 0 || max_scroll_offset() <= 0) return false;
    int lines = delta / 120;
    if (lines == 0) lines = delta > 0 ? 1 : -1;
    const bool moved = scroll_by(-lines);
    if (moved) hovered_ = -1;
    return moved;
}

bool ListView::render(SoftwareRenderer& renderer) {
    if (!widget_.visible() || !widget_.supported() || items_.empty()) return false;
    const LogicalRect client = client_area_abs();
    const LogicalRect clip = intersect_rect(client, renderer_clip(renderer));
    if (clip.width <= 0 || clip.height <= 0) return false;

    bool changed = false;
    const int align = draw_txt_type_ & 3;
    const int pitch = row_pitch();
    for (int i = std::max(0, scroll_offset_); i < static_cast<int>(items_.size()); ++i) {
        const int row_y = client.y + (i - scroll_offset_) * pitch;
        if (row_y >= clip.y + clip.height) break;
        const LogicalRect row{client.x, row_y, client.width, line_height_};
        const LogicalRect row_cut = intersect_rect(row, clip);
        if (row_cut.height <= 0) continue;
        const Item& item = items_[static_cast<std::size_t>(i)];
        if (move_highlight_ && i == hovered_) {
            changed = fill_rect_clipped(renderer, row, clip, sel_hl_color_, 45) || changed;
        }
        if (is_item_selected(static_cast<std::size_t>(i)) || i == selected_) {
            changed = fill_rect_clipped(renderer, row, clip, sel_hl_color_, sel_hl_alpha_) || changed;
        }

        int cx = client.x;
        for (int col = 0; col < columns_; ++col) {
            const int cw = column_width(col);
            const std::string* text = nullptr;
            if (!item.columns.empty() && col < static_cast<int>(item.columns.size())) {
                text = &item.columns[static_cast<std::size_t>(col)];
            } else if (col == 0) {
                text = &item.text;
            }
            if (text != nullptr && !text->empty()) {
                changed = draw_text_line(renderer, *text, cx + 2, row_cut.y,
                    std::max(1, cw - 4), row_cut, text_color_, align) || changed;
            }
            cx += cw;
        }
    }
    return changed;
}

std::vector<ControlNotice> ListView::take_notices() {
    std::vector<ControlNotice> out;
    out.swap(notices_);
    return out;
}

} // namespace dhsh
