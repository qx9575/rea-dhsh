#include "ui/Spin.h"

#include "ui/ControlCommon.h"

#include <algorithm>
#include <climits>

namespace dhsh {
using namespace ctl_detail;

Spin::Spin(Widget& widget, Widget* dec_button, Widget* inc_button, Widget* edit_widget)
    : widget_(widget), dec_widget_(dec_button), inc_widget_(inc_button),
      edit_widget_(edit_widget) {
    const ScpNode& node = widget.node();
    min_ = INT_MIN;
    max_ = INT_MAX;
    const auto lim = parse_csv_ints(node.property("LIMIT"));
    if (lim.size() == 2 && lim[0] <= lim[1]) {
        min_ = lim[0];
        max_ = lim[1];
    }
    show_mode_ = parse_int_prop(node, "SHOWMODE", 0);
    const int init = parse_int_prop(node, "NUMBER", 0);
    value_ = std::clamp(init, min_, max_);
    sync_edit_text();
}

std::string Spin::display_text() const {
    std::string out;
    if (show_mode_ & 1) {
        out += std::to_string(min_);
        out += (show_mode_ & 4) ? "%/" : "/";
    }
    out += std::to_string(value_);
    if (show_mode_ & 4) out += "%";
    if (show_mode_ & 2) {
        out += "/";
        out += std::to_string(max_);
        if (show_mode_ & 4) out += "%";
    }
    return out;
}

void Spin::sync_edit_text() {
    if (edit_widget_ != nullptr) {
        const std::string want = display_text();
        if (edit_widget_->text() != want) edit_widget_->set_text(want);
    }
}

bool Spin::set_value(int value, bool notify) {
    const int next = std::clamp(value, min_, max_);
    if (next == value_) return false;
    value_ = next;
    sync_edit_text();
    if (notify) {
        notices_.push_back({"FSM_SPIN_CHANGE", value_, value_});
    }
    return true;
}

bool Spin::set_limit(int lo, int hi, bool notify) {
    if (lo > hi) return false;
    min_ = lo;
    max_ = hi;
    // Native LIMIT setter 0x8d3540 clamps current value with notify flag 1.
    if (value_ < min_) return set_value(min_, notify);
    if (value_ > max_) return set_value(max_, notify);
    sync_edit_text();
    return true;
}

bool Spin::on_left_down(LogicalPoint point) {
    if (!widget_.visible() || !widget_.enabled()) return false;
    armed_dec_ = dec_widget_ != nullptr && dec_widget_->visible()
        && dec_widget_->bounds().contains(point);
    armed_inc_ = inc_widget_ != nullptr && inc_widget_->visible()
        && inc_widget_->bounds().contains(point);
    return armed_dec_ || armed_inc_;
}

bool Spin::on_left_up(LogicalPoint point) {
    if (!widget_.enabled()) {
        armed_dec_ = armed_inc_ = false;
        return false;
    }
    bool handled = false;
    // Native button callbacks are FSM_BTN_MSG click completions (0x8d34c0/0x8d34e0).
    if (armed_dec_ && dec_widget_ != nullptr && dec_widget_->bounds().contains(point)) {
        dec();
        handled = true;
    } else if (armed_inc_ && inc_widget_ != nullptr && inc_widget_->bounds().contains(point)) {
        inc();
        handled = true;
    }
    armed_dec_ = armed_inc_ = false;
    return handled;
}

bool Spin::render(SoftwareRenderer& renderer) {
    (void)renderer;
    if (!widget_.visible()) return false;
    sync_edit_text();
    return false;
}

std::vector<ControlNotice> Spin::take_notices() {
    std::vector<ControlNotice> out;
    out.swap(notices_);
    return out;
}

} // namespace dhsh
