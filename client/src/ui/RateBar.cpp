#include "ui/RateBar.h"

#include "render/SoftwareRenderer.h"
#include "ui/ControlCommon.h"

#include <algorithm>
#include <cstdint>

namespace dhsh {
using namespace ctl_detail;

RateBar::RateBar(Widget& widget) : widget_(widget) {
    const ScpNode& node = widget.node();
    const auto rgn = parse_csv_ints(node.property("VALUERGN"));
    if (rgn.size() == 2 && rgn[0] < rgn[1]) {
        min_ = rgn[0];
        max_ = rgn[1];
    }
    show_type_ = parse_int_prop(node, "SHOWTYPE", 0);
    if (show_type_ != 0 && show_type_ != 1) show_type_ = 0;
    pic_width_ = parse_int_prop(node, "PICWIDTH", 0);
    align_type_ = parse_int_prop(node, "ALIGNTYPE", 0x11);
    offset_x_ = parse_int_prop(node, "OFFSETX", 0);
    offset_y_ = parse_int_prop(node, "OFFSETY", 0);
    text_color_ = scp_color_property(node, "TEXTCOLOR").value_or(RGB(255, 255, 255));
    set_value(parse_int_prop(node, "VALUE", 0));
}

void RateBar::set_value(int value) noexcept {
    // Native 0x8de3d0 clamps to [min, max].
    if (value <= min_) value_ = min_;
    else if (value >= max_) value_ = max_;
    else value_ = value;
}

bool RateBar::set_range(int min_value, int max_value) noexcept {
    if (min_value >= max_value) return false;
    min_ = min_value;
    max_ = max_value;
    set_value(value_);
    return true;
}

LogicalRect RateBar::fill_rect() const {
    const LogicalRect b = widget_.bounds();
    if (max_ <= min_ || value_ <= min_) return {b.x, b.y, 0, 0};
    const int len = show_type_ == 0 ? b.width : b.height;
    const std::int64_t span = static_cast<std::int64_t>(value_ - min_);
    const int fill = std::min<int>(len, static_cast<int>((span * len) / (max_ - min_)));
    if (fill <= 0) return {b.x, b.y, 0, 0};
    if (show_type_ == 0) return {b.x, b.y, fill, b.height};
    return {b.x, b.y + b.height - fill, b.width, fill};
}

bool RateBar::on_left_down(LogicalPoint point) {
    (void)point;
    // Native FSRateBar is a progress indicator (not a click-to-set slider);
    // returning false keeps generic mouse messages in ScpWindow on normal path.
    return false;
}

bool RateBar::render(SoftwareRenderer& renderer) {
    if (!widget_.visible() || !widget_.supported()) return false;
    bool changed = false;
    const LogicalRect client = client_area_rel(widget_);
    const LogicalRect base_clip = ctl_detail::client_area_abs(widget_);
    (void)client;
    const LogicalRect clip = intersect_rect(base_clip, renderer_clip(renderer));

    const Image* img = widget_.image();
    const LogicalRect fill = fill_rect();
    if (img != nullptr && fill.width > 0 && fill.height > 0) {
        const LogicalRect cut = intersect_rect(fill, clip);
        if (cut.width > 0 && cut.height > 0) {
            changed = draw_image_clipped(renderer, *img, {widget_.bounds().x, widget_.bounds().y}, cut) || changed;
        }
    }
    if (!widget_.text().empty()) {
        const int low = align_type_ & 0x0f;
        const int align = low == 1 ? 1 : (low == 2 ? 2 : 0);
        const LogicalRect& b = widget_.bounds();
        changed = draw_text_line(renderer, widget_.text(), b.x + offset_x_, b.y + offset_y_,
            std::max(1, b.width), clip.width > 0 ? clip : intersect_rect(b, renderer_clip(renderer)),
            text_color_, align) || changed;
    }
    return changed;
}

} // namespace dhsh
