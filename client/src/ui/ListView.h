#pragma once

#include "platform/Win32Window.h"
#include "ui/Widget.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace dhsh {

// Generic FSListView (native LISTVIEW, not LISTVIEWEX chat view). Supports
// static SCP ADDTEXT items and an external row interface with columns, native
// single/multi selection flags, SELECTTYPE down/up & button bitmask, hover
// highlight and FSM_LIST_SELECTED / FSM_LISTVIEWITEMTIP notices.
class ListView final : public WidgetBehavior {
public:
    struct Item {
        std::vector<std::string> columns;
        std::string text; // Primary text when columns is empty / first column.
        std::string tip;
        bool enabled = true;
    };

    explicit ListView(Widget& widget);

    const Widget& widget() const noexcept { return widget_; }
    const Widget* owner_widget() const noexcept override { return &widget_; }

    int add_item(const Item& item);
    int add_text(const std::string& text, const std::string& tip = {});
    bool remove_item(std::size_t index);
    void clear_items();
    std::size_t item_count() const noexcept { return items_.size(); }
    const std::vector<Item>& items() const noexcept { return items_; }

    int selected_index() const noexcept { return selected_; }
    bool is_item_selected(std::size_t index) const;
    bool select(int index); // Programmatic update, emits no FSM message.
    int hovered_index() const noexcept { return hovered_; }
    std::optional<std::string> item_tooltip() const override;

    int column_count() const noexcept { return columns_; }
    int column_width(int col) const;
    std::vector<int> column_widths() const;
    int line_height() const noexcept { return line_height_; }
    int line_space() const noexcept { return line_space_; }
    int row_pitch() const noexcept { return line_height_ + line_space_; }
    int draw_text_type() const noexcept { return draw_txt_type_; }
    int sel_hl_type() const noexcept { return sel_hl_type_; }
    bool multi_select() const noexcept { return multi_select_; }
    int select_type() const noexcept { return select_type_; }
    bool move_highlight() const noexcept { return move_highlight_; }
    int show_versc() const noexcept { return show_versc_; }

    int scroll_offset() const noexcept { return scroll_offset_; }
    int max_scroll_offset() const noexcept;
    void set_scroll_offset(int offset) noexcept;
    bool scroll_by(int rows) noexcept;

    LogicalRect client_area() const;
    LogicalRect client_area_abs() const;
    std::optional<LogicalRect> item_rect(int index) const;
    int item_index_at(LogicalPoint point) const;
    int column_index_at(LogicalPoint point) const;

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
        return std::max(1, client_area().height / std::max(1, row_pitch()));
    }
    void set_linked_scroll_offset(int offset) override { set_scroll_offset(offset); }

private:
    void apply_selection(int hit);
    void apply_click(LogicalPoint point);
    void clamp_scroll() noexcept;

    Widget& widget_;
    std::vector<Item> items_;
    std::vector<bool> selected_flags_;
    std::vector<int> col_widths_;
    int columns_ = 1;
    int line_height_ = 12;
    int line_space_ = 0;
    int draw_txt_type_ = 2;
    int sel_hl_type_ = 0;
    bool multi_select_ = false;
    int select_type_ = 15;
    bool move_highlight_ = false;
    int show_versc_ = 2;
    COLORREF sel_hl_color_ = RGB(0, 0, 255);
    unsigned sel_hl_alpha_ = 110;
    COLORREF text_color_ = RGB(255, 255, 255);
    int selected_ = -1;
    int hovered_ = -1;
    int scroll_offset_ = 0;
    bool pressed_inside_ = false;
    std::vector<ControlNotice> notices_;
};

} // namespace dhsh
