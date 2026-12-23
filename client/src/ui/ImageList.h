#pragma once

#include "platform/Win32Window.h"
#include "render/Image.h"
#include "ui/Widget.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace dhsh {

class SoftwareRenderer;

// Generic IMGLIST (native FSImgList) item data supplied by a caller. The
// replica never populates concrete game items or item-dock data on its own;
// panels render their static BMP skin and empty grid without injected items.
struct ImageListItem {
    std::string icon; // Optional logical image path (A16/APG/TGA/WIC via loader).
    std::string text;
    std::string tip;
};

// Image-list layout/selection/scroll state for SCP IMGLIST controls. Message
// sending is owned by ScpWindow (native FSM_IMAGELIST, FSM_LIST_SELECTED and
// FSM_IMGLISTITEMTIP); item-dock/drag business is intentionally not handled.
class ImageList final : public WidgetBehavior {
public:
    using Loader = std::function<std::optional<Image>(const std::string& path)>;

    ImageList(Widget& widget, Loader loader = {});

    const Widget& widget() const noexcept { return widget_; }
    const Widget* owner_widget() const noexcept override { return &widget_; }
    std::optional<std::string> item_tooltip() const override {
        return hovered_item_tip();
    }
    std::size_t item_count() const noexcept { return items_.size(); }
    int add_item(const ImageListItem& item);
    bool remove_item(std::size_t index);
    void clear_items();

    int selected_index() const noexcept { return selected_; }
    // Updates selection only (returns selected_ != before); ScpWindow emits
    // FSM_LIST_SELECTED when the value changes. Valid indices clamp to
    // [0, item_count); out-of-range selects -1 like native SetSel.
    bool select(int index);

    int hovered_item_index() const noexcept { return hovered_; }
    std::optional<std::string> hovered_item_tip() const;

    bool show_selection() const noexcept { return show_sel_; }
    bool always_select() const noexcept { return always_select_; }
    int show_type() const noexcept { return show_type_; }
    int auto_scroll() const noexcept { return auto_scroll_; }
    int item_width() const noexcept { return cell_w_; }
    int item_height() const noexcept { return cell_h_; }
    int columns_per_row() const noexcept;
    int rows_per_column() const noexcept;
    void set_spacing(int spacing_x, int spacing_y) noexcept;

    // Minimal vertical/horizontal line-scroll interface. Full SCROLL child
    // dragging / auto-scrollbar display belongs to WP-C2.
    int scroll_offset() const noexcept { return scroll_offset_; }
    int max_scroll_offset() const noexcept;
    void set_scroll_offset(int offset) noexcept;
    bool scroll_by(int delta_lines) noexcept;

    LogicalRect client_area() const;       // widget-relative effective client rect
    LogicalRect client_area_abs() const;   // window-logical effective client rect
    std::optional<LogicalRect> item_rect(int index) const;
    int item_index_at(LogicalPoint point) const;
    bool has_selection_image() const noexcept { return sel_bmp_.has_value(); }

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
    int linked_page_size() const noexcept override { return rows_per_column(); }
    void set_linked_scroll_offset(int offset) override { set_scroll_offset(offset); }

private:
    struct Entry {
        ImageListItem spec;
        std::optional<Image> icon;
    };

    Widget& widget_;
    Loader loader_;
    int cell_w_ = 16;
    int cell_h_ = 16;
    int spacing_x_ = 0;
    int spacing_y_ = 0;
    int text_offset_x_ = 0;
    int text_offset_y_ = 0;
    int img_offset_x_ = 0;
    int img_offset_y_ = 0;
    LogicalRect sel_rect_{0, 0, 0, 0};
    LogicalPoint sel_bmp_offset_{0, 0};
    bool show_sel_ = true;
    bool always_select_ = false;
    bool always_first_ = true;
    int show_type_ = 0;
    int auto_scroll_ = 0;
    std::optional<Image> sel_bmp_;
    std::vector<Entry> items_;
    int selected_ = 0;
    int hovered_ = -1;
    int scroll_offset_ = 0;
    bool pressed_inside_ = false;
    std::vector<ControlNotice> notices_;
};

} // namespace dhsh
