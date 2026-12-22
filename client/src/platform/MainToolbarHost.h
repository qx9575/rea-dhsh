#pragma once

#include "ui/MessageBus.h"
#include "ui/ScpWindow.h"

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dhsh {

class ResourceProvider;

// Hosts the native 800x600 main HUD buttons that Game.exe creates or lays out
// in C++ rather than through static SCP coordinates:
//   - FSBarWnd / WBarWnd bottom-right toolbar (rect 426,568,374,32; 11 slots of
//     width 31 at off_x=11, hover zoom R=96 scale 128..192, vertical submenus),
//   - FSFuncBtnSK's second-row shortcut strip (ui/main/fucnbtn_shortcut.scp),
//   - the minimap-bottom activity/status buttons (red envelope, honeymoon,
//     lucky smash egg, equipment durability, ranking).
// Resources are read on demand from the mounted PAKs through ScpWindow.
class MainToolbarHost {
public:
    using WindowLoader = std::function<std::unique_ptr<ScpWindow>(std::string_view)>;

    struct SlotLayout {
        int x = 0;
        int width = 31;
        std::uint32_t scale = 128;
    };

    MainToolbarHost(ScpWindows& windows, MessageBus& messages,
        ResourceProvider& resources, WindowLoader loader,
        std::function<void()> team_toggle = {});
    MainToolbarHost(const MainToolbarHost&) = delete;
    MainToolbarHost& operator=(const MainToolbarHost&) = delete;

    // Applies FSFuncBtnSK's runtime horizontal layout to a parsed
    // ui/main/fucnbtn_shortcut.scp document before ScpWindow validates RECTs.
    static bool resolve_func_shortcut_layout(ScpDocument& document);

    // Native WBarWnd hover-zoom primitives (Game.exe 0x8dc280 / 0x8dd780).
    static int hovered_slot_index(int mouse_x);
    static std::uint32_t hover_scale_for_distance(int dx);
    static std::uint32_t scaled_icon_size(std::uint32_t scale);
    static std::array<SlotLayout, 11> compute_toolbar_layout(int mouse_x);
    static int hovered_button_x(int mouse_x, int slot_index);

    // Native WBarBtn notification flash (slot 1 = mouseon2.tga). Default
    // offline mode enables task and friend only; opening a button's panel
    // stops its notification. Other buttons can opt in through this API.
    void set_notification(std::string_view control, bool enabled);
    bool notification_enabled(std::string_view control) const;
    // Advances the 500ms notification phase from the per-frame clock.
    // Returns true when a visible button toggled and needs a redraw.
    bool advance(double elapsed_ms);

    // Updates hover zoom and vertical submenus. Returns true when the HUD
    // needs a redraw.
    bool handle_event(const WindowEvent& event);

private:
    void ensure_func_shortcut();
    void synchronize_func_arrows();
    void build_toolbar();
    void load_minimap_buttons();
    bool update_hover(LogicalPoint point);
    void layout_toolbar(int mouse_x);
    void reset_toolbar_layout();
    void hide_submenus();

    ScpWindows& windows_;
    MessageBus& messages_;
    ResourceProvider& resources_;
    WindowLoader loader_;
    std::function<void()> team_toggle_;
    ScpWindow* toolbar_window_ = nullptr;
    struct NotificationState {
        bool enabled = false;
        bool phase = false;
        double elapsed_ms = 0.0;
    };

    int hover_index_ = -1;
    int last_mouse_x_ = -1;
    std::unordered_map<std::string, NotificationState> notifications_;
    std::vector<MessageBus::Subscription> subscriptions_;
};

} // namespace dhsh
