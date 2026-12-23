#pragma once

#include "platform/Win32Window.h"
#include "render/Image.h"
#include "script/ScpParser.h"

#include <array>
#include <optional>
#include <string>
#include <string_view>

namespace dhsh {

class SoftwareRenderer;

enum class WidgetType {
    window,
    button,
    static_text,
    edit,
    list_view_ex,
    rich_edit,
    combo_box,
    scroll,
    unsupported,
    check_box,
    two_state_button,
    image_list,
    list_view,
    txt_list,
    rich_text,
    tree_view,
    radio_group,
    rate_bar,
    spin,
};

class Widget;

// A native widget message queued by a behavior during an input callback and
// delivered by ScpWindow after the callback returns. native_value is the
// native HandleMessage value parameter (matched against MESSAGE <n> filters);
// item_index is the optional selected/hovered item or child index.
struct ControlNotice {
    std::string type;
    int native_value = 0;
    int item_index = -1;
};

// Optional per-widget interaction logic owned by ScpWindow and looked up by
// widget. Mouse events arrive in the window's native logical coordinates.
class WidgetBehavior {
public:
    virtual ~WidgetBehavior() = default;
    virtual bool on_left_down(LogicalPoint point) = 0;
    virtual bool on_left_up(LogicalPoint point) = 0;
    virtual bool on_mouse_move(LogicalPoint point) = 0;
    virtual bool on_wheel(int delta) = 0;
    virtual void on_cancelled() = 0;
    virtual bool render(SoftwareRenderer& renderer) = 0;

    virtual const Widget* owner_widget() const noexcept { return nullptr; }
    virtual bool wants_hover_events() const noexcept { return false; }
    virtual std::optional<std::string> item_tooltip() const { return std::nullopt; }
    virtual std::vector<ControlNotice> take_notices() { return {}; }

    // Optional generic linked-scrollbar model (used by child SCROLL sync).
    virtual bool supports_linked_scroll() const noexcept { return false; }
    virtual int linked_scroll_offset() const noexcept { return 0; }
    virtual int linked_max_scroll_offset() const noexcept { return 0; }
    virtual int linked_page_size() const noexcept { return 1; }
    virtual void set_linked_scroll_offset(int offset) { (void)offset; }
};

enum class WidgetImageState : std::size_t {
    normal = 0,
    hover = 1,
    pressed = 2,
    disabled = 3,
    notify = 4,
    selected = 5,
    selected_disabled = 6,
};

class Widget {
public:
    Widget(const ScpNode* node, std::string source_file,
        LogicalRect bounds, bool visible);

    const ScpNode& node() const noexcept { return *node_; }
    const std::string& name() const noexcept { return name_; }
    const std::string& source_file() const noexcept { return source_file_; }
    const std::string& text() const noexcept { return text_; }
    const LogicalRect& bounds() const noexcept { return bounds_; }
    // Raw CLIENTRECT declaration (widget-relative coordinates), when present.
    // RECT positions the widget inside its parent; CLIENTRECT declares the
    // inner client area used for content layout and remains widget-relative.
    const std::optional<LogicalRect>& client_rect() const noexcept {
        return client_rect_;
    }
    WidgetType type() const noexcept { return type_; }
    bool supported() const noexcept { return type_ != WidgetType::unsupported; }
    bool visible() const noexcept { return visible_; }
    bool enabled() const noexcept { return enabled_; }
    // Q8.8 render zoom used by native code-laid-out buttons (256 = 1.0x).
    // Scaled images center horizontally in bounds() and align their bottom
    // edge to bounds().bottom (WBarBtn mode 2 grows upward from y=600).
    void set_render_scale(std::uint32_t scale_q8) noexcept { render_scale_ = scale_q8; }
    std::uint32_t render_scale() const noexcept { return render_scale_; }
    LogicalRect hit_bounds() const noexcept;
    const Image* image() const noexcept;
    const Image* image(WidgetImageState state) const noexcept;
    bool intercepts_input() const noexcept;

    void set_image(Image image);
    void set_image(WidgetImageState state, Image image);
    void mark_unsupported() noexcept { type_ = WidgetType::unsupported; }
    // Local HIDE/runtime state is independent of ancestor visibility. Hiding
    // and revealing a parent must not reveal a child hidden by SCP or code.
    void set_visible(bool visible) noexcept {
        local_visible_ = visible;
        visible_ = parent_visible_ && local_visible_;
    }
    void set_parent_visible(bool visible) noexcept {
        parent_visible_ = visible;
        visible_ = parent_visible_ && local_visible_;
    }
    void set_enabled(bool enabled) noexcept { enabled_ = enabled; }
    // State bit 0 (FS2StButton/FSCheckBox +0x248): ISCHECKED for CHECKBOX,
    // Selected visual state for TWOSTBTN. Independent of transient press.
    bool checked() const noexcept { return checked_; }
    void set_checked(bool checked) noexcept { checked_ = checked; }
    // Local radio visual latch: renders plain BUTTON with its hover/state-1
    // image (native FSButton state 1) while keeping local enabled state.
    void set_selected_visual(bool selected) noexcept { selected_visual_ = selected; }
    bool selected_visual() const noexcept { return selected_visual_; }
    void set_tooltip_enabled(bool enabled) noexcept { tooltip_enabled_ = enabled; }
    bool tooltip_enabled() const noexcept { return tooltip_enabled_; }
    // Notification flash state (native slot 1 = mouseon2.tga). Independent of
    // hover: ScpWindow renders hover first while the phase timer keeps running.
    void set_notification_enabled(bool enabled) noexcept {
        notification_enabled_ = enabled;
        if (!enabled) {
            notification_phase_ = false;
        }
    }
    bool notification_enabled() const noexcept { return notification_enabled_; }
    void set_notification_phase(bool on) noexcept { notification_phase_ = on; }
    bool notification_phase() const noexcept { return notification_phase_; }
    // Shifts the widget without resizing; descendants keep their own
    // offsets, so callers move whole subtrees via ScpWindow.
    void translate(LogicalPoint delta) noexcept {
        bounds_.x += delta.x;
        bounds_.y += delta.y;
    }
    void set_size(std::int32_t width, std::int32_t height) noexcept {
        bounds_.width = width;
        bounds_.height = height;
    }
    void set_client_rect(LogicalRect rect) { client_rect_ = rect; }
    void set_text(std::string text) { text_ = std::move(text); }
    // Native FSButton formatted text path 0x8d4b36..0x8d4c0e centers text when
    // +0x25c byte2 == 0 (ctor default 0 at 0x8d5046); opt-in centered draw.
    void set_text_centered(bool centered) noexcept { text_centered_ = centered; }
    bool text_centered() const noexcept { return text_centered_; }
    void set_text_color(COLORREF color) noexcept { text_color_override_ = color; }
    std::optional<COLORREF> text_color_override() const noexcept { return text_color_override_; }

private:
    Widget(const ScpNode& node, std::string source_file,
        LogicalRect bounds, bool visible);

    const ScpNode* node_ = nullptr;
    std::string source_file_;
    std::string name_;
    std::string text_;
    bool text_centered_ = false;
    std::optional<COLORREF> text_color_override_;
    LogicalRect bounds_;
    std::optional<LogicalRect> client_rect_;
    WidgetType type_ = WidgetType::unsupported;
    bool parent_visible_ = true;
    bool local_visible_ = true;
    bool visible_ = true;
    bool enabled_ = true;
    bool checked_ = false;
    bool selected_visual_ = false;
    bool tooltip_enabled_ = true;
    bool notification_enabled_ = false;
    bool notification_phase_ = false;
    std::uint32_t render_scale_ = 256;
    std::array<std::optional<Image>, 7> images_;
};

// Parses an "r,g,b" SCP color property such as TEXTCOLOR.
std::optional<COLORREF> scp_color_property(
    const ScpNode& node, std::string_view name);

// Native small UI font observed in the original 1.50.35 client. The caller
// owns the returned GDI font. Keeping one factory makes rasterization and
// measurement use the same default instead of drifting between widget types.
HFONT create_default_ui_font();

// Actual GDI line height of create_default_ui_font(), plus the generic
// single-line list row's symmetric 2px top/bottom spacing.
int default_ui_list_row_height();

// GDI rasterization of one UTF-8 text run clipped to `clip` (window
// coordinates). The result is a clip-sized RGBA image carrying per-pixel
// coverage in alpha, or an empty image when nothing is drawable.
Image rasterize_text_image(std::string_view text, const LogicalRect& bounds,
    const LogicalRect& clip, COLORREF color, bool centered = false);

// Moves a byte offset by whole UTF-8 codepoints; the result always lands on
// a codepoint boundary clamped to [0, text.size()].
std::size_t utf8_advance(std::string_view text, std::size_t offset,
    long long delta);

// Width in logical pixels of one UTF-8 run using create_default_ui_font().
int measure_ui_text_width(std::string_view text);

} // namespace dhsh
