#pragma once

#include "platform/Win32Window.h"
#include "ui/Widget.h"

namespace dhsh {

// Generic FSRateBar (RATEBAR progress bar, not interactive slider). Native
// references: ctor 0x8ddcb0, VALUE setter 0x8de3d0 (+0x25c clamped to min..max),
// PICWIDTH setter 0x8de390 (+0x260, falls back to image width when <1),
// SHOWTYPE setter 0x8de420 (parser 0x91bfb0 accepts only 0 horizontal or 1
// vertical), ALIGNTYPE +0x274 default 0x11 (text align), OFFSETX +0x278,
// OFFSETY +0x27c, render slot 24 0x8de7f0. Generic FSM_MOUSE_UP / FSM_MOUSE_DBCLK
// messages are delivered by ScpWindow; RateBar itself emits no rate FSM.
class RateBar final : public WidgetBehavior {
public:
    explicit RateBar(Widget& widget);

    const Widget& widget() const noexcept { return widget_; }
    const Widget* owner_widget() const noexcept override { return &widget_; }

    int min_value() const noexcept { return min_; }
    int max_value() const noexcept { return max_; }
    int value() const noexcept { return value_; }
    int pic_width() const noexcept { return pic_width_; }
    int show_type() const noexcept { return show_type_; }
    int align_type() const noexcept { return align_type_; }
    int offset_x() const noexcept { return offset_x_; }
    int offset_y() const noexcept { return offset_y_; }

    // Programmatic value/range setters mirror native setters (clamped, silent).
    void set_value(int value) noexcept;
    bool set_range(int min_value, int max_value) noexcept;

    LogicalRect fill_rect() const; // Window-absolute filled bar rectangle.

    bool on_left_down(LogicalPoint point) override;
    bool on_left_up(LogicalPoint point) override { (void)point; return false; }
    bool on_mouse_move(LogicalPoint point) override { (void)point; return false; }
    bool on_wheel(int delta) override { (void)delta; return false; }
    void on_cancelled() override {}
    bool render(SoftwareRenderer& renderer) override;

private:
    Widget& widget_;
    int min_ = 0;
    int max_ = 100;
    int value_ = 0;
    int pic_width_ = 0;
    int show_type_ = 0;
    int align_type_ = 0x11;
    int offset_x_ = 0;
    int offset_y_ = 0;
    COLORREF text_color_ = RGB(255, 255, 255);
};

} // namespace dhsh
