#pragma once

#include "platform/Win32Window.h"
#include "ui/Widget.h"

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace dhsh {

// Generic FSRichText (RICHTEXT) display and link basics. Parses the native
// markup evidenced in Game.exe format strings:
//   <INFO COLOR="0x...">...</INFO>   colored inline span
//   <HTTP COLOR="..." UPCOLOR="..." DOWNCOLOR="..." LINK="...">...</HTTP>
//   <BR> / newline                  line break
// Plain text uses widget TEXTCOLOR. This is not chat business: no chat model,
// item link popups or network code. Link clicks invoke an optional external
// callback and also flow through ScpWindow's generic mouse FSM messages.
class RichText final : public WidgetBehavior {
public:
    struct LinkHit {
        std::string link;
        std::string text;
        LogicalRect rect; // Window-absolute hit rectangle.
        COLORREF normal_color;
        COLORREF up_color;
        COLORREF down_color;
    };

    using LinkHandler = std::function<void(const std::string& link, const std::string& text)>;

    explicit RichText(Widget& widget);

    const Widget& widget() const noexcept { return widget_; }
    const Widget* owner_widget() const noexcept override { return &widget_; }

    void set_text(const std::string& utf8);
    void append_text(const std::string& utf8);
    void clear_text();
    const std::string& text() const noexcept { return text_; }

    int auto_scroll() const noexcept { return auto_scroll_; }
    COLORREF text_color() const noexcept { return text_color_; }
    int line_height() const noexcept { return line_height_; }
    void set_line_height(int height) noexcept;

    std::size_t line_count() const;
    LogicalRect client_area() const;
    LogicalRect client_area_abs() const;
    int content_height() const;

    int scroll_offset() const noexcept { return scroll_offset_; }
    int max_scroll_offset() const;
    void set_scroll_offset(int offset);
    bool scroll_by(int lines);

    std::optional<std::string> link_at(LogicalPoint point) const;
    std::optional<LinkHit> hovered_link_info() const;
    const std::optional<std::string>& hovered_link() const noexcept { return hovered_link_; }
    const std::optional<std::string>& last_clicked_link() const noexcept { return last_clicked_link_; }
    void set_link_handler(LinkHandler handler) { link_handler_ = std::move(handler); }

    bool wants_hover_events() const noexcept override { return true; }
    bool on_left_down(LogicalPoint point) override;
    bool on_left_up(LogicalPoint point) override;
    bool on_mouse_move(LogicalPoint point) override;
    bool on_wheel(int delta) override;
    void on_cancelled() override { pressed_link_index_ = -1; }
    bool render(SoftwareRenderer& renderer) override;

    bool supports_linked_scroll() const noexcept override { return true; }
    int linked_scroll_offset() const noexcept override { return scroll_offset_; }
    int linked_max_scroll_offset() const noexcept override { return max_scroll_offset(); }
    int linked_page_size() const noexcept override {
        return std::max(1, client_area().height / std::max(1, line_height_));
    }
    void set_linked_scroll_offset(int offset) override { set_scroll_offset(offset); }

private:
    struct Style {
        COLORREF color = RGB(255, 255, 255);
        bool link = false;
        std::string link_url;
        COLORREF up_color = RGB(255, 220, 80);
        COLORREF down_color = RGB(255, 130, 80);
    };
    struct PlacedSpan {
        std::string text;
        Style style;
        int x = 0;      // Relative to client origin.
        int y = 0;      // Content-relative line top.
        int width = 0;
    };
    struct LaidLine {
        std::vector<PlacedSpan> spans;
    };

    void ensure_layout() const;
    void parse_segments(std::vector<PlacedSpan>& flat, bool& /*unused*/) const;
    int visible_line_capacity() const;
    int link_span_index_at(LogicalPoint point) const;

    Widget& widget_;
    std::string text_;
    int auto_scroll_ = 0;
    COLORREF text_color_ = RGB(255, 255, 255);
    int line_height_ = 15;
    mutable bool layout_dirty_ = true;
    mutable std::vector<LaidLine> lines_;
    int scroll_offset_ = 0;
    int hovered_link_index_ = -1; // Index into visible LinkHit positions or flat?
    int pressed_link_index_ = -1;
    std::optional<std::string> hovered_link_;
    std::optional<std::string> last_clicked_link_;
    LinkHandler link_handler_;
    mutable std::vector<LinkHit> link_hits_;
};

} // namespace dhsh
