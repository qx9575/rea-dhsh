#pragma once

#include "platform/Win32Window.h"
#include "ui/Widget.h"

#include <string>
#include <vector>

namespace dhsh {

// Generic FSSpin (SPIN numeric stepper with DEC/INC buttons and child EDIT).
// Native references: ctor 0x8d37a0 (+0x238 value default 0, +0x23c min default
// INT_MIN, +0x240 max default INT_MAX, +0x248 DEC button, +0x24c INC button,
// +0x250 EDIT child, +0x244 SHOWMODE), LIMIT setter 0x8d3540, SetNumber
// 0x8d32c0 (clamps and emits FSM_SPIN_CHANGE 0x14 when flag set and value
// changes; edit text formatted per SHOWMODE bits 1/2/4), DEC callback 0x8d34c0
// and INC callback 0x8d34e0 (triggered by FSM_BTN_MSG click).
class Spin final : public WidgetBehavior {
public:
    Spin(Widget& widget, Widget* dec_button, Widget* inc_button, Widget* edit_widget);

    const Widget& widget() const noexcept { return widget_; }
    const Widget* owner_widget() const noexcept override { return &widget_; }

    int value() const noexcept { return value_; }
    int number() const noexcept { return value_; }
    int min_value() const noexcept { return min_; }
    int max_value() const noexcept { return max_; }
    int show_mode() const noexcept { return show_mode_; }
    Widget* dec_button() const noexcept { return dec_widget_; }
    Widget* inc_button() const noexcept { return inc_widget_; }
    Widget* edit_widget() const noexcept { return edit_widget_; }

    std::string display_text() const;
    void sync_edit_text();

    // Programmatic update (silent by default like native SetNumber flag 0).
    bool set_value(int value, bool notify = false);
    bool set_limit(int lo, int hi, bool notify = false);
    bool inc() { return value_ >= max_ ? false : set_value(value_ + 1, true); }
    bool dec() { return value_ <= min_ ? false : set_value(value_ - 1, true); }

    bool on_left_down(LogicalPoint point) override;
    bool on_left_up(LogicalPoint point) override;
    bool on_mouse_move(LogicalPoint point) override { (void)point; return false; }
    bool on_wheel(int delta) override { (void)delta; return false; }
    void on_cancelled() override { armed_dec_ = false; armed_inc_ = false; }
    bool render(SoftwareRenderer& renderer) override;
    std::vector<ControlNotice> take_notices() override;

private:
    Widget& widget_;
    Widget* dec_widget_ = nullptr;
    Widget* inc_widget_ = nullptr;
    Widget* edit_widget_ = nullptr;
    int min_ = -2147483647 - 1;
    int max_ = 2147483647;
    int value_ = 0;
    int show_mode_ = 0;
    bool armed_dec_ = false;
    bool armed_inc_ = false;
    std::vector<ControlNotice> notices_;
};

} // namespace dhsh
