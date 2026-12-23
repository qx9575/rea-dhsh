#pragma once

#include "platform/Win32Window.h"
#include "ui/Widget.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace dhsh {

// Standalone FSTxtList (WINDOW TYPE=TXTLIST, distinct from ComboBox's
// FIXEDPART TXTLIST popup). Reuses native FSTxtList defaults: selected index
// -1, fixed row height 12 for SHOWTYPE<=10, SELECTTYPE 1 (left button), click
// on mouse down, FSM_LIST_SELECTED emitted on selection change only.
class TxtList final : public WidgetBehavior {
public:
    struct Item {
        std::string text;
        std::string tip;
    };

    explicit TxtList(Widget& widget);

    const Widget& widget() const noexcept { return widget_; }
    const Widget* owner_widget() const noexcept override { return &widget_; }

    int add_item(const Item& item);
    int add_text(const std::string& text, const std::string& tip = {}) {
        return add_item({text, tip});
    }
    bool remove_item(std::size_t index);
    void clear_items();
    std::size_t item_count() const noexcept { return items_.size(); }
    const std::vector<Item>& items() const noexcept { return items_; }

    int selected_index() const noexcept { return selected_; }
    // Mirrors native SetSel (0x8cd720): returns whether selection changed.
    bool select(int index);
    int hovered_index() const noexcept { return hovered_; }
    std::optional<std::string> item_tooltip() const override;

    int line_height() const noexcept { return line_height_; }
    void set_line_height(int height) noexcept;
    int show_type() const noexcept { return show_type_; }
    int select_type() const noexcept { return select_type_; }
    bool select_on_down() const noexcept { return select_on_down_; }
    void set_select_on_down(bool on_down) noexcept { select_on_down_ = on_down; }
    bool move_highlight() const noexcept { return move_highlight_; }
    int auto_scroll() const noexcept { return auto_scroll_; }
    int sel_draw_type() const noexcept { return sel_draw_type_; }
    COLORREF sel_draw_color() const noexcept { return sel_draw_color_; }
    bool close_no_reset() const noexcept { return close_no_reset_; }

    int scroll_offset() const noexcept { return scroll_offset_; }
    int max_scroll_offset() const noexcept;
    void set_scroll_offset(int offset) noexcept;
    bool scroll_by(int rows) noexcept;

    LogicalRect client_area() const;
    LogicalRect client_area_abs() const;
    std::optional<LogicalRect> item_rect(int index) const;
    int item_index_at(LogicalPoint point) const;

    bool wants_hover_events() const noexcept override { return true; }
    bool on_left_down(LogicalPoint point) override;
    bool on_left_up(LogicalPoint point) override;
    bool on_mouse_move(LogicalPoint point) override;
    bool on_wheel(int delta) override;
    void on_cancelled() override { pressed_inside_ = false; }
    bool render(SoftwareRenderer& renderer) override;
    std::vector<ControlNotice> take_notices() override;

    bool supports_linked_scroll() const noexcept override { return true; }
    int linked_scroll_offset() const noexcept override { return scroll_offset_; }
    int linked_max_scroll_offset() const noexcept override { return max_scroll_offset(); }
    int linked_page_size() const noexcept override {
        return std::max(1, client_area().height / std::max(1, line_height_));
    }
    void set_linked_scroll_offset(int offset) override { set_scroll_offset(offset); }

private:
    void apply_click(LogicalPoint point, int button_id);
    void clamp_scroll() noexcept;

    Widget& widget_;
    std::vector<Item> items_;
    int selected_ = -1;
    int hovered_ = -1;
    int line_height_ = 12;
    int show_type_ = 0;
    int select_type_ = 1;
    bool select_on_down_ = true;
    bool move_highlight_ = false;
    int auto_scroll_ = 0;
    int sel_draw_type_ = 0;
    COLORREF sel_draw_color_ = RGB(0, 0, 255);
    unsigned sel_draw_alpha_ = 110;
    COLORREF move_hl_color_ = RGB(0, 0, 255);
    bool close_no_reset_ = false;
    COLORREF text_color_ = RGB(255, 255, 255);
    int scroll_offset_ = 0;
    bool pressed_inside_ = false;
    std::vector<ControlNotice> notices_;
};

} // namespace dhsh
