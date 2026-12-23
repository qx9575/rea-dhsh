#include "ui/ScrollControl.h"

#include "render/SoftwareRenderer.h"
#include "ui/ControlCommon.h"

#include <algorithm>
#include <cstdint>

namespace dhsh {
using namespace ctl_detail;

ScrollControl::ScrollControl(Widget& widget, Widget* dec_button,
    Widget* inc_button, Widget* thumb_button)
    : widget_(widget), dec_widget_(dec_button), inc_widget_(inc_button),
      thumb_widget_(thumb_button) {
    const ScpNode& node = widget.node();
    const auto rgn = parse_csv_ints(node.property("VALUERGN"));
    if (rgn.size() == 2) set_range(rgn[0], rgn[1]);
    page_size_ = 10;
    set_page_size(parse_int_prop(node, "PAGESIZE", 10));
    const int init_val = parse_int_prop(node, "VALUE", 0);
    value_ = std::clamp(init_val, min_, max_);

    if (widget.client_rect().has_value()) {
        const auto& cr = *widget.client_rect();
        if (cr.width == 0) horizontal_ = false;
        else if (cr.height == 0) horizontal_ = true;
        else horizontal_ = widget.bounds().width > widget.bounds().height;
    } else if (const std::string* bgp = node.property("BGPIC")) {
        horizontal_ = lower_copy(*bgp).find("horscroll") != std::string::npos;
        if (!horizontal_) horizontal_ = widget.bounds().width > widget.bounds().height;
    } else {
        horizontal_ = widget.bounds().width > widget.bounds().height;
    }
    thumb_offset_px_ = value_to_offset(value_);
    place_parts();
}

bool ScrollControl::set_range(int a, int b) noexcept {
    min_ = std::min(a, b);
    max_ = std::max(a, b);
    value_ = std::clamp(value_, min_, max_);
    if (!dragging_) thumb_offset_px_ = value_to_offset(value_);
    return true;
}

bool ScrollControl::set_page_size(int page) noexcept {
    if (page <= 0 || page > (max_ - min_)) return false;
    page_size_ = page;
    return true;
}

bool ScrollControl::set_value(int value) noexcept {
    if (value < min_ || value > max_) return false;
    value_ = value;
    if (!dragging_) thumb_offset_px_ = value_to_offset(value_);
    return true;
}

void ScrollControl::set_value_clamped(int value) noexcept {
    value_ = std::clamp(value, min_, max_);
    if (!dragging_) thumb_offset_px_ = value_to_offset(value_);
}

LogicalRect ScrollControl::client_rect_abs() const {
    return ctl_detail::client_area_abs(widget_);
}

int ScrollControl::dec_len() const {
    if (dec_widget_ != nullptr) {
        const int v = horizontal_ ? dec_widget_->bounds().width : dec_widget_->bounds().height;
        if (v > 0) return v;
    }
    return 16;
}

int ScrollControl::inc_len() const {
    if (inc_widget_ != nullptr) {
        const int v = horizontal_ ? inc_widget_->bounds().width : inc_widget_->bounds().height;
        if (v > 0) return v;
    }
    return 16;
}

int ScrollControl::thumb_len() const {
    if (thumb_widget_ != nullptr) {
        int v = horizontal_ ? thumb_widget_->bounds().width : thumb_widget_->bounds().height;
        if (v > 0) return v;
        if (const Image* img = thumb_widget_->image()) {
            v = static_cast<int>(horizontal_ ? img->width : img->height);
            if (v > 0) return v;
        }
    }
    return 16;
}

LogicalRect ScrollControl::dec_button_rect() const {
    const LogicalRect outer = client_rect_abs();
    const int len = dec_len();
    if (!horizontal_) return {outer.x, outer.y, outer.width, len};
    return {outer.x, outer.y, len, outer.height};
}

LogicalRect ScrollControl::inc_button_rect() const {
    const LogicalRect outer = client_rect_abs();
    const int len = inc_len();
    if (!horizontal_) return {outer.x, outer.y + outer.height - len, outer.width, len};
    return {outer.x + outer.width - len, outer.y, len, outer.height};
}

LogicalRect ScrollControl::track_rect() const {
    const LogicalRect outer = client_rect_abs();
    const int dec_vis = (dec_widget_ != nullptr && dec_widget_->visible()) ? dec_len() : 0;
    const int inc_vis = (inc_widget_ != nullptr && inc_widget_->visible()) ? inc_len() : 0;
    const int outer_len = horizontal_ ? outer.width : outer.height;
    const int span = std::max(0, outer_len - dec_vis - inc_vis);
    if (!horizontal_) {
        return {outer.x, outer.y + dec_vis, outer.width, span};
    }
    return {outer.x + dec_vis, outer.y, span, outer.height};
}

int ScrollControl::travel_span() const {
    const LogicalRect track = track_rect();
    return std::max(0, (horizontal_ ? track.width : track.height) - thumb_len());
}

int ScrollControl::value_to_offset(int value) const noexcept {
    const int travel = travel_span();
    if (max_ <= min_ || travel <= 0) return 0;
    return static_cast<int>((static_cast<std::int64_t>(value - min_) * travel) / (max_ - min_));
}

int ScrollControl::value_from_thumb_offset(int offset_px) const noexcept {
    const int travel = travel_span();
    if (max_ <= min_) return min_;
    if (travel <= 0) return max_;
    if (offset_px >= travel) return max_;
    const int clamped = std::max(0, offset_px);
    // Native slot 78 (0x8e0280): min + ((max - min + 1) * off) / span, clamped.
    const std::int64_t scaled = static_cast<std::int64_t>(max_ - min_ + 1) * clamped;
    const int result = min_ + static_cast<int>(scaled / travel);
    return std::clamp(result, min_, max_);
}

LogicalRect ScrollControl::thumb_rect() const {
    const LogicalRect track = track_rect();
    const int travel = travel_span();
    const int off = std::clamp(thumb_offset_px_, 0, travel);
    const int tl = thumb_len();
    if (!horizontal_) {
        return {track.x, track.y + off, track.width, tl};
    }
    return {track.x + off, track.y, tl, track.height};
}

void ScrollControl::place_parts() {
    auto move_widget_to = [](Widget* w, LogicalPoint target) {
        if (w == nullptr) return;
        const int dx = target.x - w->bounds().x;
        const int dy = target.y - w->bounds().y;
        if (dx != 0 || dy != 0) w->translate({dx, dy});
    };
    const LogicalRect dec_r = dec_button_rect();
    const LogicalRect inc_r = inc_button_rect();
    if (dec_widget_ != nullptr) move_widget_to(dec_widget_, {dec_r.x, dec_r.y});
    if (inc_widget_ != nullptr) move_widget_to(inc_widget_, {inc_r.x, inc_r.y});
    const LogicalRect tr = thumb_rect();
    if (thumb_widget_ != nullptr) move_widget_to(thumb_widget_, {tr.x, tr.y});
}

void ScrollControl::set_user_value(int next) noexcept {
    const int clamped = std::clamp(next, min_, max_);
    if (clamped == value_) return;
    value_ = clamped;
    if (!dragging_) thumb_offset_px_ = value_to_offset(value_);
    // Native HandleMessage(FSM_SCROLL=0xc, value=orientation, param=value).
    notices_.push_back({"FSM_SCROLL", orientation(), value_});
}

bool ScrollControl::on_left_down(LogicalPoint point) {
    if (!widget_.visible() || !widget_.enabled()) return false;
    if (thumb_widget_ != nullptr && thumb_rect().contains(point)) {
        dragging_ = true;
        last_mouse_ = point;
        pressed_part_ = 0;
        return true;
    }
    if (dec_widget_ != nullptr && dec_widget_->visible()
        && dec_button_rect().contains(point)) {
        pressed_part_ = 1;
        set_user_value(value_ - 1);
        return true;
    }
    if (inc_widget_ != nullptr && inc_widget_->visible()
        && inc_button_rect().contains(point)) {
        pressed_part_ = 2;
        set_user_value(value_ + 1);
        return true;
    }
    const LogicalRect track = track_rect();
    if (track.contains(point) || client_rect_abs().contains(point)) {
        const int thumb_pos = horizontal_ ? thumb_rect().x : thumb_rect().y;
        const int p = horizontal_ ? point.x : point.y;
        // Native track click before thumb pages down, after thumb pages up.
        set_user_value(p < thumb_pos ? value_ - page_size_ : value_ + page_size_);
        pressed_part_ = 0;
        return true;
    }
    return false;
}

bool ScrollControl::on_left_up(LogicalPoint point) {
    (void)point;
    dragging_ = false;
    pressed_part_ = 0;
    thumb_offset_px_ = value_to_offset(value_);
    return true;
}

bool ScrollControl::on_mouse_move(LogicalPoint point) {
    if (!dragging_) return false;
    const LogicalRect track = track_rect();
    const int travel = travel_span();
    const int delta = horizontal_ ? (point.x - last_mouse_.x) : (point.y - last_mouse_.y);
    last_mouse_ = point;
    thumb_offset_px_ = std::clamp(thumb_offset_px_ + delta, 0, travel);
    const int next = value_from_thumb_offset(thumb_offset_px_);
    if (next != value_) {
        value_ = next;
        notices_.push_back({"FSM_SCROLL", orientation(), value_});
    }
    (void)track;
    return true;
}

bool ScrollControl::on_wheel(int delta) {
    if (!widget_.enabled() || delta == 0) return false;
    // Wheel down (negative delta) advances toward max, like vertical content.
    const int step = delta < 0 ? 1 : -1;
    const int before = value_;
    set_user_value(value_ + step);
    return value_ != before || widget_.visible();
}

bool ScrollControl::render(SoftwareRenderer& renderer) {
    (void)renderer;
    if (!widget_.visible()) return false;
    place_parts();
    return false;
}

std::vector<ControlNotice> ScrollControl::take_notices() {
    std::vector<ControlNotice> out;
    out.swap(notices_);
    return out;
}

} // namespace dhsh
