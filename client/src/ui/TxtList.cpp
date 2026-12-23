#include "ui/TxtList.h"

#include "render/SoftwareRenderer.h"
#include "ui/ControlCommon.h"

namespace dhsh {
using namespace ctl_detail;

TxtList::TxtList(Widget& widget) : widget_(widget) {
    const ScpNode& node = widget.node();
    line_height_ = std::max(1, parse_int_prop(node, "LINEHEIGHT", 12));
    show_type_ = parse_int_prop(node, "SHOWTYPE", 0);
    select_type_ = parse_int_prop(node, "SELECTTYPE", 1);
    auto_scroll_ = parse_int_prop(node, "AUTOSCROLL", 0);
    move_highlight_ = parse_bool_prop(node, "MOVEHIGHLIGHT", false);
    sel_draw_type_ = parse_int_prop(node, "SELDRAWTYPE", 0);
    const ArgbColor sel = parse_color_prop(node, "SELDRAWCLR", {RGB(0, 0, 255), 110U});
    sel_draw_color_ = sel.color;
    sel_draw_alpha_ = sel.alpha == 0 ? 100U : sel.alpha;
    move_hl_color_ = parse_color_prop(node, "MOVEHLCLR", {RGB(0, 0, 255), 60U}).color;
    close_no_reset_ = parse_bool_prop(node, "CLOSENORESET", false);
    text_color_ = scp_color_property(node, "TEXTCOLOR").value_or(RGB(255, 255, 255));

    for (const auto& [key, value] : node.properties) {
        if (key == "ADDTEXT") {
            add_item({scp_unquote(value), ""});
        }
    }
}

int TxtList::add_item(const Item& item) {
    items_.push_back(item);
    clamp_scroll();
    return static_cast<int>(items_.size()) - 1;
}

bool TxtList::remove_item(std::size_t index) {
    if (index >= items_.size()) return false;
    items_.erase(items_.begin() + static_cast<std::ptrdiff_t>(index));
    if (selected_ >= static_cast<int>(items_.size())) {
        selected_ = items_.empty() ? -1 : static_cast<int>(items_.size()) - 1;
    }
    if (hovered_ >= static_cast<int>(items_.size())) hovered_ = -1;
    clamp_scroll();
    return true;
}

void TxtList::clear_items() {
    items_.clear();
    selected_ = -1;
    hovered_ = -1;
    scroll_offset_ = 0;
}

bool TxtList::select(int index) {
    if (index >= 0 && index < static_cast<int>(items_.size())) {
        if (selected_ == index) return false;
        selected_ = index;
        return true;
    }
    if (selected_ != -1) {
        selected_ = -1;
        return true;
    }
    return false;
}

std::optional<std::string> TxtList::item_tooltip() const {
    if (hovered_ < 0 || hovered_ >= static_cast<int>(items_.size())) {
        return std::nullopt;
    }
    const std::string& tip = items_[static_cast<std::size_t>(hovered_)].tip;
    return tip.empty() ? std::nullopt : std::optional<std::string>(tip);
}

void TxtList::set_line_height(int height) noexcept {
    line_height_ = std::max(1, height);
    clamp_scroll();
}

LogicalRect TxtList::client_area() const {
    return client_area_rel(widget_);
}

LogicalRect TxtList::client_area_abs() const {
    return ctl_detail::client_area_abs(widget_);
}

int TxtList::max_scroll_offset() const noexcept {
    const int row_h = std::max(1, line_height_);
    const int visible_rows = std::max(1, client_area().height / row_h);
    return std::max(0, static_cast<int>(items_.size()) - visible_rows);
}

void TxtList::clamp_scroll() noexcept {
    set_scroll_offset(scroll_offset_);
}

void TxtList::set_scroll_offset(int offset) noexcept {
    scroll_offset_ = std::clamp(offset, 0, max_scroll_offset());
}

bool TxtList::scroll_by(int rows) noexcept {
    if (rows == 0 || max_scroll_offset() <= 0) return false;
    const int before = scroll_offset_;
    set_scroll_offset(scroll_offset_ + rows);
    return scroll_offset_ != before;
}

std::optional<LogicalRect> TxtList::item_rect(int index) const {
    if (index < 0 || index >= static_cast<int>(items_.size()) || line_height_ <= 0) {
        return std::nullopt;
    }
    const LogicalRect client = client_area_abs();
    const int local_row = index - scroll_offset_;
    return LogicalRect{client.x, client.y + local_row * line_height_,
        client.width, line_height_};
}

int TxtList::item_index_at(LogicalPoint point) const {
    const LogicalRect client = client_area_abs();
    if (!client.contains(point) || items_.empty() || line_height_ <= 0) return -1;
    const int row = (point.y - client.y) / line_height_;
    const int index = scroll_offset_ + row;
    return index >= 0 && index < static_cast<int>(items_.size()) ? index : -1;
}

void TxtList::apply_click(LogicalPoint point, int button_id) {
    // Native 0x8cdf80 SELECTTYPE: 1=left only, 2=right only, 3=any, 0=disabled.
    const bool button_ok = select_type_ == 3
        || (select_type_ == 1 && button_id == 1)
        || (select_type_ == 2 && button_id == 2);
    if (!button_ok || !client_area_abs().contains(point)) return;
    const int hit = item_index_at(point);
    // Native FSTxtList::SetSel (0x8cd720) emits FSM_LIST_SELECTED only on change.
    if (select(hit)) {
        notices_.push_back({"FSM_LIST_SELECTED", selected_, selected_});
    }
}

bool TxtList::on_left_down(LogicalPoint point) {
    if (!widget_.visible() || !widget_.enabled()) return false;
    pressed_inside_ = client_area_abs().contains(point);
    if (select_on_down_ && pressed_inside_) apply_click(point, 1);
    return widget_.hit_bounds().contains(point);
}

bool TxtList::on_left_up(LogicalPoint point) {
    const bool was_pressed = pressed_inside_;
    pressed_inside_ = false;
    if (!widget_.enabled() || !was_pressed) return false;
    if (!select_on_down_) apply_click(point, 1);
    return true;
}

bool TxtList::on_mouse_move(LogicalPoint point) {
    const int next = widget_.enabled() ? item_index_at(point) : -1;
    const bool changed = next != hovered_;
    hovered_ = next;
    return changed;
}

bool TxtList::on_wheel(int delta) {
    if (delta == 0 || max_scroll_offset() <= 0) return false;
    int lines = delta / 120;
    if (lines == 0) lines = delta > 0 ? 1 : -1;
    return scroll_by(-lines);
}

bool TxtList::render(SoftwareRenderer& renderer) {
    if (!widget_.visible() || !widget_.supported() || items_.empty()) return false;
    const LogicalRect client = client_area_abs();
    const LogicalRect clip = intersect_rect(client, renderer_clip(renderer));
    if (clip.width <= 0 || clip.height <= 0) return false;

    bool changed = false;
    const int row_h = std::max(1, line_height_);
    for (int i = std::max(0, scroll_offset_); i < static_cast<int>(items_.size()); ++i) {
        const int y = client.y + (i - scroll_offset_) * row_h;
        if (y >= clip.y + clip.height) break;
        const LogicalRect row{client.x, y, client.width, row_h};
        const LogicalRect row_cut = intersect_rect(row, clip);
        if (row_cut.height <= 0) continue;
        if (move_highlight_ && i == hovered_) {
            changed = fill_rect_clipped(renderer, row, clip, move_hl_color_, 70) || changed;
        }
        if (i == selected_) {
            changed = fill_rect_clipped(renderer, row, clip, sel_draw_color_, sel_draw_alpha_) || changed;
        }
        changed = draw_text_line(renderer, items_[static_cast<std::size_t>(i)].text,
            client.x + 2, row_cut.y, std::max(1, client.width - 4), row_cut,
            text_color_, 0) || changed;
    }
    return changed;
}

std::vector<ControlNotice> TxtList::take_notices() {
    std::vector<ControlNotice> out;
    out.swap(notices_);
    return out;
}

} // namespace dhsh
