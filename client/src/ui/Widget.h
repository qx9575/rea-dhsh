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
};

class Widget;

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
};

enum class WidgetImageState : std::size_t {
    normal = 0,
    hover = 1,
    pressed = 2,
    disabled = 3,
    notify = 4,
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

private:
    Widget(const ScpNode& node, std::string source_file,
        LogicalRect bounds, bool visible);

    const ScpNode* node_ = nullptr;
    std::string source_file_;
    std::string name_;
    std::string text_;
    LogicalRect bounds_;
    std::optional<LogicalRect> client_rect_;
    WidgetType type_ = WidgetType::unsupported;
    bool parent_visible_ = true;
    bool local_visible_ = true;
    bool visible_ = true;
    bool enabled_ = true;
    bool tooltip_enabled_ = true;
    bool notification_enabled_ = false;
    bool notification_phase_ = false;
    std::uint32_t render_scale_ = 256;
    std::array<std::optional<Image>, 5> images_;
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
    const LogicalRect& clip, COLORREF color);

// Moves a byte offset by whole UTF-8 codepoints; the result always lands on
// a codepoint boundary clamped to [0, text.size()].
std::size_t utf8_advance(std::string_view text, std::size_t offset,
    long long delta);

} // namespace dhsh
