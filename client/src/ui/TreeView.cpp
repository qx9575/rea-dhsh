#include "ui/TreeView.h"

#include "render/SoftwareRenderer.h"
#include "ui/ControlCommon.h"

#include <algorithm>

namespace dhsh {
using namespace ctl_detail;

TreeView::TreeView(Widget& widget) : widget_(widget) {
    const ScpNode& node = widget.node();
    x_space_ = std::max(4, parse_int_prop(node, "XSPACE", 16));
    line_space_ = parse_int_prop(node, "LINESPACE", 0);
    select_type_ = parse_int_prop(node, "SELECTTYPE", 0xff);
    show_versc_ = parse_int_prop(node, "SHOWVERSC", 1);
    // Native MSGMASK handler ORs the property value into the message mask
    // (+0x3d4 default 0; 0x8ece00 with flag=1).
    msg_mask_ |= parse_int_prop(node, "MSGMASK", 0);
    text_color_ = scp_color_property(node, "TEXTCOLOR").value_or(RGB(255, 255, 255));

    for (const auto& [key, value] : node.properties) {
        if (key == "ADDTEXT") {
            add_node(scp_unquote(value));
        }
    }
}

TreeView::NodeHandle TreeView::add_node(const std::string& text,
    NodeHandle parent, const std::string& tip) {
    auto node = std::make_unique<Node>();
    node->text = text;
    node->tip = tip;
    if (parent >= 0 && parent < static_cast<int>(nodes_.size())) {
        node->parent = parent;
    }
    const int handle = static_cast<int>(nodes_.size());
    nodes_.push_back(std::move(node));
    if (nodes_[handle]->parent >= 0) {
        nodes_[static_cast<std::size_t>(nodes_[handle]->parent)]->children.push_back(handle);
    } else {
        roots_.push_back(handle);
    }
    return handle;
}

void TreeView::clear_nodes() {
    nodes_.clear();
    roots_.clear();
    selected_ = invalid_node;
    hovered_ = invalid_node;
    scroll_offset_ = 0;
}

std::size_t TreeView::child_count(NodeHandle node) const {
    if (node < 0 || node >= static_cast<int>(nodes_.size())) return 0;
    return nodes_[static_cast<std::size_t>(node)]->children.size();
}

std::string TreeView::node_text(NodeHandle node) const {
    if (node < 0 || node >= static_cast<int>(nodes_.size())) return {};
    return nodes_[static_cast<std::size_t>(node)]->text;
}

void TreeView::walk_visible(NodeHandle node, int depth,
    std::vector<VisibleRow>& out) const {
    if (node < 0 || node >= static_cast<int>(nodes_.size())) return;
    out.push_back({node, depth});
    const Node& n = *nodes_[static_cast<std::size_t>(node)];
    if (!n.expanded) return;
    for (const int child : n.children) walk_visible(child, depth + 1, out);
}

std::vector<TreeView::VisibleRow> TreeView::visible_rows() const {
    std::vector<VisibleRow> result;
    for (const int root : roots_) walk_visible(root, 0, result);
    return result;
}

std::vector<TreeView::NodeHandle> TreeView::visible_handles() const {
    std::vector<NodeHandle> out;
    for (const auto& row : visible_rows()) out.push_back(row.node);
    return out;
}

int TreeView::visible_row_count() const {
    return static_cast<int>(visible_rows().size());
}

bool TreeView::is_expanded(NodeHandle node) const {
    if (node < 0 || node >= static_cast<int>(nodes_.size())) return false;
    return nodes_[static_cast<std::size_t>(node)]->expanded;
}

bool TreeView::set_expanded(NodeHandle node, bool expanded) {
    if (node < 0 || node >= static_cast<int>(nodes_.size())) return false;
    Node& n = *nodes_[static_cast<std::size_t>(node)];
    if (n.expanded == expanded) return false;
    n.expanded = expanded;
    set_scroll_offset(scroll_offset_);
    return true;
}

bool TreeView::toggle_node(NodeHandle node) {
    if (child_count(node) == 0) return false;
    return set_expanded(node, !is_expanded(node));
}

int TreeView::selected_row() const {
    if (selected_ == invalid_node) return -1;
    const auto handles = visible_handles();
    for (std::size_t i = 0; i < handles.size(); ++i) {
        if (handles[i] == selected_) return static_cast<int>(i);
    }
    return -1;
}

bool TreeView::select_node(NodeHandle node) {
    if (node < 0 || node >= static_cast<int>(nodes_.size())) {
        const bool changed = selected_ != invalid_node;
        selected_ = invalid_node;
        return changed;
    }
    if (selected_ == node) return false;
    selected_ = node;
    return true;
}

std::optional<std::string> TreeView::item_tooltip() const {
    if (hovered_ < 0 || hovered_ >= static_cast<int>(nodes_.size())) {
        return std::nullopt;
    }
    const std::string& tip = nodes_[static_cast<std::size_t>(hovered_)]->tip;
    return tip.empty() ? std::nullopt : std::optional<std::string>(tip);
}

void TreeView::set_line_height(int height) noexcept {
    line_height_ = std::max(4, height);
    set_scroll_offset(scroll_offset_);
}

LogicalRect TreeView::client_area() const {
    return client_area_rel(widget_);
}

LogicalRect TreeView::client_area_abs() const {
    return ctl_detail::client_area_abs(widget_);
}

int TreeView::max_scroll_offset() const noexcept {
    const int rows = static_cast<int>(visible_rows().size());
    const int visible = std::max(1, client_area().height / std::max(1, row_pitch()));
    return std::max(0, rows - visible);
}

void TreeView::set_scroll_offset(int offset) noexcept {
    scroll_offset_ = std::clamp(offset, 0, max_scroll_offset());
}

bool TreeView::scroll_by(int rows) noexcept {
    if (rows == 0 || max_scroll_offset() <= 0) return false;
    const int before = scroll_offset_;
    set_scroll_offset(scroll_offset_ + rows);
    return scroll_offset_ != before;
}

std::optional<LogicalRect> TreeView::row_rect(int visible_row) const {
    const auto rows = visible_rows();
    if (visible_row < 0 || visible_row >= static_cast<int>(rows.size())) {
        return std::nullopt;
    }
    const LogicalRect client = client_area_abs();
    return LogicalRect{client.x, client.y + (visible_row - scroll_offset_) * row_pitch(),
        client.width, line_height_};
}

std::optional<LogicalRect> TreeView::item_rect(NodeHandle node) const {
    const auto rows = visible_rows();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].node == node) return row_rect(static_cast<int>(i));
    }
    return std::nullopt;
}

int TreeView::row_index_at(LogicalPoint point) const {
    const LogicalRect client = client_area_abs();
    if (!client.contains(point) || line_height_ <= 0) return -1;
    const auto rows = visible_rows();
    const int pitch = row_pitch();
    const int local_y = point.y - client.y;
    for (int i = std::max(0, scroll_offset_); i < static_cast<int>(rows.size()); ++i) {
        const int y = (i - scroll_offset_) * pitch;
        if (y >= client.height) break;
        if (local_y >= y && local_y < y + line_height_) return i;
    }
    return -1;
}

TreeView::NodeHandle TreeView::node_at_point(LogicalPoint point) const {
    const auto rows = visible_rows();
    const int idx = row_index_at(point);
    return idx >= 0 && idx < static_cast<int>(rows.size()) ? rows[idx].node : invalid_node;
}

bool TreeView::toggle_box_at(LogicalPoint point, NodeHandle node) const {
    const auto rows = visible_rows();
    for (std::size_t i = 0; i < rows.size(); ++i) {
        if (rows[i].node != node) continue;
        const auto rect = row_rect(static_cast<int>(i));
        if (!rect.has_value()) return false;
        const int bx = rect->x + rows[i].depth * x_space_;
        return point.x >= bx - 2 && point.x <= bx + 12
            && point.y >= rect->y && point.y < rect->y + line_height_;
    }
    return false;
}

void TreeView::queue_tv_event(int event_code, NodeHandle node) {
    // Native 0x8eb6e0: if ((msg_mask & event_code) == 0) suppress FSM_TREEVIEW.
    if ((msg_mask_ & event_code) == 0) return;
    notices_.push_back({"FSM_TREEVIEW", event_code, node});
}

bool TreeView::apply_selection(NodeHandle node) {
    const bool changed = select_node(node);
    if (changed && node != invalid_node) {
        // Native selection helper 0x8edb60 -> 0x8ebee0 emits FSM_TREEVIEW code 1.
        queue_tv_event(1, node);
    }
    return changed;
}

bool TreeView::on_left_down(LogicalPoint point) {
    if (!widget_.visible() || !widget_.enabled()) return false;
    pressed_inside_ = client_area_abs().contains(point);
    if (!pressed_inside_) return false;
    const NodeHandle hit = node_at_point(point);
    // Native LBUTTON_DOWN slot 36 emits event code 0x100 first.
    queue_tv_event(0x100, hit);
    if (select_type_ & 1) {
        if (select_type_ & 2) apply_selection(hit);
    }
    return true;
}

bool TreeView::on_left_up(LogicalPoint point) {
    const bool was_pressed = pressed_inside_;
    pressed_inside_ = false;
    if (!widget_.enabled() || !was_pressed) return false;
    if (!client_area_abs().contains(point)) return true;
    const NodeHandle hit = node_at_point(point);
    // Native LBUTTON_UP slot 37 emits event code 0x200 before selection/toggle.
    queue_tv_event(0x200, hit);
    if (!(select_type_ & 1)) {
        if (select_type_ & 2) apply_selection(hit);
    }
    if ((toggle_type_ & 1) == 0) {
        if ((toggle_type_ & 2) && hit != invalid_node) {
            // Toggle icon box toggles; clicking branch label toggles too unless
            // already handled by selection-only region. Keep branch row toggle
            // consistent with native 0x8edc30 item toggle helper.
            if (child_count(hit) > 0) {
                const bool now_open = !is_expanded(hit);
                set_expanded(hit, now_open);
                queue_tv_event(now_open ? 0x20 : 0x10, hit);
            }
        }
    }
    return true;
}

void TreeView::notify_double_click(LogicalPoint point) {
    const NodeHandle hit = node_at_point(point);
    queue_tv_event(0x40, hit);
}

bool TreeView::on_mouse_move(LogicalPoint point) {
    const NodeHandle next = widget_.enabled() ? node_at_point(point) : invalid_node;
    const bool changed = next != hovered_;
    hovered_ = next;
    return changed;
}

bool TreeView::on_wheel(int delta) {
    if (delta == 0 || max_scroll_offset() <= 0) return false;
    int lines = delta / 120;
    if (lines == 0) lines = delta > 0 ? 1 : -1;
    return scroll_by(-lines);
}

bool TreeView::render(SoftwareRenderer& renderer) {
    if (!widget_.visible() || !widget_.supported()) return false;
    const LogicalRect client = client_area_abs();
    const LogicalRect clip = intersect_rect(client, renderer_clip(renderer));
    if (clip.width <= 0 || clip.height <= 0) return false;
    const auto rows = visible_rows();
    if (rows.empty()) return false;

    bool changed = false;
    for (int i = std::max(0, scroll_offset_); i < static_cast<int>(rows.size()); ++i) {
        const auto rect_opt = row_rect(i);
        if (!rect_opt.has_value()) continue;
        const LogicalRect row_cut = intersect_rect(*rect_opt, clip);
        if (row_cut.height <= 0) continue;
        const VisibleRow& vr = rows[static_cast<std::size_t>(i)];
        if (vr.node == hovered_ && vr.node != selected_) {
            changed = fill_rect_clipped(renderer, *rect_opt, clip, RGB(120, 160, 220), 40) || changed;
        }
        if (vr.node == selected_) {
            changed = fill_rect_clipped(renderer, *rect_opt, clip, RGB(0, 80, 200), 90) || changed;
        }

        const int indent_x = client.x + vr.depth * x_space_;
        const bool branch = child_count(vr.node) > 0;
        const int box_y = row_cut.y + std::max(0, (row_cut.height - 9) / 2);
        if (branch) {
            // 9x9 tree toggle box outline with +/- bar using solid fills.
            const int bx = indent_x + 1;
            changed = fill_rect_clipped(renderer, {bx, box_y, 9, 1}, clip, text_color_, 230) || changed;
            changed = fill_rect_clipped(renderer, {bx, box_y + 8, 9, 1}, clip, text_color_, 230) || changed;
            changed = fill_rect_clipped(renderer, {bx, box_y, 1, 9}, clip, text_color_, 230) || changed;
            changed = fill_rect_clipped(renderer, {bx + 8, box_y, 1, 9}, clip, text_color_, 230) || changed;
            changed = fill_rect_clipped(renderer, {bx + 2, box_y + 4, 5, 1}, clip, text_color_, 230) || changed;
            if (!is_expanded(vr.node)) {
                changed = fill_rect_clipped(renderer, {bx + 4, box_y + 2, 1, 5}, clip, text_color_, 230) || changed;
            }
        }
        const int text_x = indent_x + 12;
        changed = draw_text_line(renderer, node_text(vr.node), text_x, row_cut.y,
            std::max(1, client.x + client.width - text_x - 2), row_cut,
            text_color_, 0) || changed;
    }
    return changed;
}

std::vector<ControlNotice> TreeView::take_notices() {
    std::vector<ControlNotice> out;
    out.swap(notices_);
    return out;
}

} // namespace dhsh
