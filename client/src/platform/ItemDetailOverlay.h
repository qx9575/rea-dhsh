#pragma once

#include "chat/ItemDetail.h"
#include "platform/Win32Window.h"
#include "render/Image.h"
#include "render/SoftwareRenderer.h"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dhsh {

class ResourceProvider;

struct Rgb {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
};
struct Run {
    std::string text;
    Rgb color;
};
struct Line {
    std::vector<Run> runs;
};
struct ItemSpec {
    std::string name_gbk;
    std::string description_gbk;
    std::uint32_t icon_id = 0;
    std::string use_level;
    int stack = 0;
    bool market = false;
    bool job_flags[17] = {};
};

// Main-window item detail popup shown when an item link in chat is clicked.
// Mirrors Game.exe's code-drawn FSChatItemInfo window (1.50.42, vtable
// 0x99788c, ctor 0x48f310, paint 0x48dce0): 50% black panel, centred, 324 px
// max width, title/prefix colour from record.quality, icon at (2 + A16.x,
// 28 + A16.y), text column at 4 + A16.x + width, close button skin
// ui/ComBtn/close3. There is no SCP layout for this window.
class ItemDetailOverlay {
public:
    explicit ItemDetailOverlay(ResourceProvider& resources);

    void open(std::string_view link_id, std::string_view link_text,
        std::string_view detail);
    void close();
    void set_player_level(std::optional<int> level) { player_level_ = level; }
    bool visible() const noexcept { return visible_; }

    bool handle_event(const WindowEvent& event);
    void render(SoftwareRenderer& renderer);

private:
    using Spec = ItemSpec;

    void load_tables();
    bool lookup_spec(std::uint32_t item_id, Spec& spec) const;
    bool load_icon(std::uint32_t icon_id, Image& out, int& offset_x,
        int& offset_y) const;
    bool load_sprite(std::string_view path, Image& out) const;
    void build_panel(const ChatItemRecord* record, const Spec* spec,
        std::string_view link_text);

    ResourceProvider& resources_;
    bool visible_ = false;
    bool tables_loaded_ = false;
    bool pressed_close_ = false;
    std::optional<int> player_level_;
    std::string spec_text_;
    std::unordered_map<std::uint32_t, std::string> type_names_;
    Image panel_;
    Image close_normal_;
    Image close_pressed_;
    int panel_width_ = 0;
    int panel_height_ = 0;
    int panel_x_ = 0;
    int panel_y_ = 0;
    LogicalRect close_rect_;
};

} // namespace dhsh
