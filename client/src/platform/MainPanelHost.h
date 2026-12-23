#pragma once

#include "ui/MessageBus.h"
#include "ui/ScpWindow.h"

#include <array>
#include <functional>
#include <memory>
#include <string_view>
#include <vector>

namespace dhsh {

class ResourceProvider;

// Connects the native main-bar/daynight buttons to their declared panels.
// SCP panels are loaded on demand through the same loader as the base HUD;
// already loaded windows (including smallmap and funcbtn_shortcut) are reused.
class MainPanelHost {
public:
    using WindowLoader = std::function<std::unique_ptr<ScpWindow>(std::string_view)>;

    MainPanelHost(ScpWindows& windows, MessageBus& messages,
        ResourceProvider& resources, WindowLoader loader);
    MainPanelHost(const MainPanelHost&) = delete;
    MainPanelHost& operator=(const MainPanelHost&) = delete;
    ~MainPanelHost();

    void toggle_team();

    // Stage-4 batch-1 pure local preview panels (12). Identity is the
    // source path + owned ScpWindow instance pointer, never root NAME.
    bool batch_panel_visible(std::string_view source) const;
    ScpWindow* batch_panel_window(std::string_view source) const;
    std::size_t batch_panel_load_count(std::string_view source) const;
    std::vector<LogicalRect> batch_close_rects(std::string_view source) const;

private:
    void toggle_panel(std::string_view panel, std::string_view source);
    ScpWindow* ensure_team_map_window();
    ScpWindow* ensure_team_captain_window();
    void bring_team_window_front(ScpWindow* owner);
    void team_show_ungrouped();
    void team_show_grouped(int tab_index);
    void team_captain_sync_tab(int tab_index);
    void close_panel(std::string_view panel);
    void toggle_shortcut(std::string_view panel, std::string_view source,
        std::string_view show_arrow, std::string_view hide_arrow);
    void synchronize_arrows(std::string_view panel,
        std::string_view show_arrow, std::string_view hide_arrow);
    std::unique_ptr<ScpWindow> load_emote_frame();
    void toggle_batch_panel(std::size_t index);
    void close_batch_panel(std::size_t index, std::string_view reason);

    // Stage-4 increment-2 pure local preview tab/page state for items
    // 2/6/7/9/10/12/13. No network or business-data callbacks are attached.
    void setup_batch_local_rules(std::size_t index, ScpWindow& window);
    void apply_batch_local_defaults(std::size_t index);
    void palace_sync_tabs(std::size_t batch_index, int outer, int inner);
    void ib_sync_tab1(std::size_t batch_index, int tab1_index);
    void ib_sync_tab2(std::size_t batch_index, int top_group, int tab2_index);
    void magicstar_sync_tab(std::size_t batch_index, int tab_index);
    void xingpan_sync_page(std::size_t batch_index, int page_index);
    void dailytask_apply_local_cards(ScpWindow& window);
    void mail_apply_local_pageinfo(ScpWindow& window);
    void stargod_sync_right_page(std::size_t batch_index, int right_index);
    void stargod_sync_top_tab(std::size_t batch_index, int top_index);
    void starmoon_sync_tab(std::size_t batch_index, int tab_index);
    void friend_sync_tab(std::size_t batch_index, int tab_index);
    void legend_sync_preview(std::size_t batch_index);
    void ib_refresh_tab3_widgets(std::size_t batch_index, int top_group, int tab2_index, Widget* selected_tab2);
    void log_batch_fix2_items(std::size_t index) const;

    ScpWindows& windows_;
    MessageBus& messages_;
    ResourceProvider& resources_;
    WindowLoader loader_;
    std::vector<MessageBus::Subscription> subscriptions_;

    static constexpr std::size_t kBatchPanelCount = 12;
    struct BatchPanelRuntime {
        ScpWindow* window = nullptr;
        std::size_t load_count = 0;
        std::vector<const Widget*> close_widgets;
        LocalRadioGroup* main_group = nullptr;
        std::vector<LocalRadioGroup*> inner_groups;
        LocalRadioGroup* tab3_group = nullptr;
        std::vector<Widget*> tab3_buttons;
        std::array<int, 3> cached_tab2{0, 0, 0};
        int palace_outer_index = 0;
        int palace_inner_index = 0;
        bool syncing = false;
        int legend_preview_mask = 0;
    };
    std::array<BatchPanelRuntime, kBatchPanelCount> batch_panels_;
    std::shared_ptr<int> local_alive_token_ = std::make_shared<int>(1);
    ScpWindow* team_map_win_ = nullptr;
    ScpWindow* team_captain_win_ = nullptr;
    bool team_syncing_ = false;
    LocalRadioGroup* team_captain_tabs_group_ = nullptr;
};

} // namespace dhsh
