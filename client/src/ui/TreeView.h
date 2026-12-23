#pragma once

#include "platform/Win32Window.h"
#include "ui/Widget.h"

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace dhsh {

// Generic FSTreeView (native TREEVIEW). Supports external tree nodes plus
// static ADDTEXT roots, expand/collapse on click (native toggle on LBUTTON_UP
// for default toggle mask 0xfe), selection (native SELECTTYPE default 0xff),
// and FSM_TREEVIEW notices gated by the native MSGMASK bitmask (0x8eb6e0).
class TreeView final : public WidgetBehavior {
public:
    using NodeHandle = int;
    static constexpr NodeHandle invalid_node = -1;

    struct VisibleRow {
        NodeHandle node = invalid_node;
        int depth = 0;
    };

    explicit TreeView(Widget& widget);

    const Widget& widget() const noexcept { return widget_; }
    const Widget* owner_widget() const noexcept override { return &widget_; }

    NodeHandle add_node(const std::string& text,
        NodeHandle parent = invalid_node, const std::string& tip = {});
    void clear_nodes();
    std::size_t node_count() const noexcept { return nodes_.size(); }
    std::size_t child_count(NodeHandle node) const;
    std::string node_text(NodeHandle node) const;

    std::vector<VisibleRow> visible_rows() const;
    std::vector<NodeHandle> visible_handles() const;
    int visible_row_count() const;

    bool is_expanded(NodeHandle node) const;
    bool set_expanded(NodeHandle node, bool expanded); // Programmatic, no notice.
    bool toggle_node(NodeHandle node);

    NodeHandle selected_node() const noexcept { return selected_; }
    int selected_row() const;
    bool select_node(NodeHandle node); // Programmatic, no notice.
    NodeHandle hovered_node() const noexcept { return hovered_; }
    std::optional<std::string> item_tooltip() const override;

    int line_height() const noexcept { return line_height_; }
    void set_line_height(int height) noexcept;
    int line_space() const noexcept { return line_space_; }
    int row_pitch() const noexcept { return line_height_ + std::max(0, line_space_); }
    int x_space() const noexcept { return x_space_; }
    int select_type() const noexcept { return select_type_; }
    int toggle_type() const noexcept { return toggle_type_; }
    void set_toggle_type(int value) noexcept { toggle_type_ = value; }
    int msg_mask() const noexcept { return msg_mask_; }
    void set_msg_mask(int mask) noexcept { msg_mask_ = mask; }
    int show_versc() const noexcept { return show_versc_; }

    int scroll_offset() const noexcept { return scroll_offset_; }
    int max_scroll_offset() const noexcept;
    void set_scroll_offset(int offset) noexcept;
    bool scroll_by(int rows) noexcept;

    LogicalRect client_area() const;
    LogicalRect client_area_abs() const;
    std::optional<LogicalRect> row_rect(int visible_row) const;
    std::optional<LogicalRect> item_rect(NodeHandle node) const;
    NodeHandle node_at_point(LogicalPoint point) const;
    int row_index_at(LogicalPoint point) const;
    bool toggle_box_at(LogicalPoint point, NodeHandle node) const;

    void notify_double_click(LogicalPoint point);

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
    struct Node {
        std::string text;
        std::string tip;
        int parent = invalid_node;
        std::vector<int> children;
        bool expanded = true;
    };

    void walk_visible(NodeHandle node, int depth, std::vector<VisibleRow>& out) const;
    bool apply_selection(NodeHandle node);
    void queue_tv_event(int event_code, NodeHandle node);

    Widget& widget_;
    std::vector<std::unique_ptr<Node>> nodes_;
    std::vector<int> roots_;
    NodeHandle selected_ = invalid_node;
    NodeHandle hovered_ = invalid_node;
    int line_height_ = 16;
    int line_space_ = 0;
    int x_space_ = 16;
    int select_type_ = 0xff;
    int toggle_type_ = 0xfe;
    int msg_mask_ = 0;
    int show_versc_ = 1;
    int scroll_offset_ = 0;
    bool pressed_inside_ = false;
    COLORREF text_color_ = RGB(255, 255, 255);
    std::vector<ControlNotice> notices_;
};

} // namespace dhsh
