#pragma once

#include "platform/Win32Window.h"
#include "ui/Widget.h"

#include <vector>

namespace dhsh {

// Generic FSScroll (standalone SCROLL or linked child SCROLL of generic list
// controls). Native references (Game.exe 1.50.42):
// - range setter 0x8e0580 (+0x23c min, +0x240 max; orders endpoints, clamps value)
// - value setter 0x8e0600 (+0x244 value, requires min<=v<=max; silent)
// - page setter 0x8e0640 (+0x248 page, requires 0<page<=max-min)
// - CLIENTRECT setter 0x8e03f0 (+0x238 orientation 0 vertical / 1 horizontal,
//   travel span = client axis length minus thumb axis length)
// - dec/inc/page step helpers 0x8e0140 / 0x8e00e0 / 0x8e0210 / 0x8e01a0
// - drag move 0x8e09d0 (+0x280 dragging, delta from last mouse clamped to track)
// - drag value commit slot 78 (0x8e0280) emits FSM_SCROLL (0xc) with native
//   value=orientation and param=current value only when value changes.
// Child parts: first FIXEDPART BUTTON = dec, second = inc, TWOSTBTN = thumb.
class ScrollControl final : public WidgetBehavior {
public:
    ScrollControl(Widget& widget, Widget* dec_button, Widget* inc_button,
        Widget* thumb_button);

    const Widget& widget() const noexcept { return widget_; }
    const Widget* owner_widget() const noexcept override { return &widget_; }

    int min_value() const noexcept { return min_; }
    int max_value() const noexcept { return max_; }
    int value() const noexcept { return value_; }
    int page_size() const noexcept { return page_size_; }
    bool is_horizontal() const noexcept { return horizontal_; }
    int orientation() const noexcept { return horizontal_ ? 1 : 0; }

    // Programmatic setters mirror native setters and never emit FSM_SCROLL.
    bool set_range(int a, int b) noexcept;
    bool set_page_size(int page) noexcept;
    bool set_value(int value) noexcept;
    void set_value_clamped(int value) noexcept;
    void set_horizontal(bool horizontal) noexcept { horizontal_ = horizontal; }

    LogicalRect client_rect_abs() const;
    LogicalRect dec_button_rect() const;
    LogicalRect inc_button_rect() const;
    LogicalRect track_rect() const;
    LogicalRect thumb_rect() const;
    int travel_span() const;
    int value_from_thumb_offset(int offset_px) const noexcept;

    bool dragging() const noexcept { return dragging_; }

    bool on_left_down(LogicalPoint point) override;
    bool on_left_up(LogicalPoint point) override;
    bool on_mouse_move(LogicalPoint point) override;
    bool on_wheel(int delta) override;
    void on_cancelled() override { dragging_ = false; pressed_part_ = 0; }
    bool render(SoftwareRenderer& renderer) override;
    std::vector<ControlNotice> take_notices() override;

    void place_parts();

private:
    int value_to_offset(int value) const noexcept;
    void set_user_value(int next) noexcept;
    int dec_len() const;
    int inc_len() const;
    int thumb_len() const;

    Widget& widget_;
    Widget* dec_widget_ = nullptr;
    Widget* inc_widget_ = nullptr;
    Widget* thumb_widget_ = nullptr;
    int min_ = 0;
    int max_ = 100;
    int value_ = 0;
    int page_size_ = 10;
    bool horizontal_ = false;
    bool dragging_ = false;
    int thumb_offset_px_ = 0;
    LogicalPoint last_mouse_{0, 0};
    int pressed_part_ = 0; // 0 none, 1 dec, 2 inc
    std::vector<ControlNotice> notices_;
};

} // namespace dhsh
