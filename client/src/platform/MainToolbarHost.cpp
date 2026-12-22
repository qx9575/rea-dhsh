#include "platform/MainToolbarHost.h"

#include "resource/ResourceProvider.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <utility>

namespace dhsh {
namespace {

// Native WBarWnd geometry (Game.exe 0x467760 / 0x8db650).
constexpr int kToolbarWndX = 426;
constexpr int kToolbarWndY = 568;
constexpr int kToolbarWndW = 374;
constexpr int kToolbarWndH = 32;
constexpr int kLayoutOffX = 11;
constexpr int kLayoutOffY = 0;
constexpr int kLayoutW = 350;
constexpr int kLayoutH = 32;
constexpr int kSlotCount = 11;
constexpr int kSlotW = kLayoutW / kSlotCount;
constexpr int kOriginX = kToolbarWndX + kLayoutOffX;
constexpr int kHoverRadius = 96;
constexpr std::uint32_t kBaseScale = 128;
constexpr std::uint32_t kMaxScale = 192;
constexpr int kShortcutStep = 38;
constexpr int kBarBgOffsetY = 14;
constexpr double kNotifyIntervalMs = 500.0;

struct SubButtonSpec {
    std::string_view name;
    std::string_view image;
    std::string_view tips;
    std::string_view code;
};

struct MainButtonSpec {
    std::string_view name;
    std::string_view image;
    std::string_view tips;
    std::string_view code;
    std::vector<SubButtonSpec> children;
};

// Children are declared in native order: index 0 sits at the bottom and the
// stack grows upward (PlaceBtnSubmenuStack, 0x8dbf09).
const std::vector<MainButtonSpec>& main_button_specs() {
    static const std::vector<MainButtonSpec> specs = {
        {"barwnd_toolbar_attr", "ui/bar/Btnfemale", "\xE4\xBA\xBA\xE7\x89\xA9\xE7\x8A\xB6\xE6\x80\x81\n\xE5\xBF\xAB\xE6\x8D\xB7\xE9\x94\xAE\xEF\xBC\x9A""ALT-W",
            "OnToolbarAttr", {}},
        {"barwnd_toolbar_pocket", "ui/bar/goods", "\xE7\x89\xA9\xE5\x93\x81\n\xE5\xBF\xAB\xE6\x8D\xB7\xE9\x94\xAE\xEF\xBC\x9A""ALT-E",
            "OnToolbarPocket", {}},
        {"barwnd_toolbar_starpalace", "ui/bar/starpalace", "\xE6\x98\x9F\xE5\xAE\xAB\xE5\x9B\xBE\xE9\x89\xB4",
            "OnToolbarStarPalace", {            {"barwnd_toolbar_starlegend", "ui/bar/starlegend", "\xE6\x98\x9F\xE5\xAE\xBF\xE4\xBC\xA0\xE8\xAF\xB4", "OnToolbarStarLegend"},
            {"barwnd_toolbar_stargod", "ui/bar/stargod", "\xE6\x98\x9F\xE7\xA5\x9E\xE9\x99\x8D\xE4\xB8\xB4", "OnToolbarStarGod"},
            {"barwnd_toolbar_starmoon", "ui/bar/starmoon", "\xE6\x82\xA8\xE9\x9C\x80\xE8\xA6\x81\xE5\x9C\xA8\xE6\x98\x9F\xE7\xA5\x9E\xE9\x99\x84\xE4\xBD\x93\xE4\xB8\xAD\xE8\xA3\x85\xE5\xA4\x87\xE4\xBB\xBB\xE6\x84\x8F\xE4\xB8\x80\xE4\xB8\xAA\xE7\xAA\x81\xE7\xA0\xB4""4\xE7\xBA\xA7\xE7\x9A\x84\xE9\x87\x91\xE5\x8D\xA1\xE6\x88\x96\xE7\xBA\xA2\xE5\x8D\xA1\xEF\xBC\x8C\xE5\xB9\xB6\xE6\xB6\x88\xE8\x80\x97\xE4\xBB\xBB\xE6\x84\x8F\xE4\xB8\x80\xE5\xBC\xA0""10\xE7\xBA\xA7\xE9\x87\x91\xE5\x8D\xA1\xE5\x8F\x8A""1080\xE5\x89\xAF\xE6\x9C\xAC\xE7\xA7\xAF\xE5\x88\x86\xEF\xBC\x8C\xE6\x96\xB9\xE5\x8F\xAF\xE8\xA7\xA3\xE9\x94\x81\xE6\x98\x9F\xE4\xB8\xBB\xE5\x8A\x9F\xE8\x83\xBD\xE3\x80\x82", "OnToolbarStarMoon"},
            {"barwnd_toolbar_xingpan", "ui/bar/xingpan", "\xE6\x98\x9F\xE7\x9B\x98", "OnToolbarXingPan"}}},
        {"barwnd_toolbar_pop1", "ui/bar/trade", "",
            "OnToolbarPop1", {            {"barwnd_toolbar_trade", "ui/bar/swap", "\xE4\xBA\xA4\xE6\x98\x93\n\xE5\xBF\xAB\xE6\x8D\xB7\xE9\x94\xAE\xEF\xBC\x9A""ALT-X", "OnToolbarTrade"},
            {"barwnd_toolbar_give", "ui/bar/give", "\xE7\xBB\x99\xE4\xBA\x88\n\xE5\xBF\xAB\xE6\x8D\xB7\xE9\x94\xAE\xEF\xBC\x9A""ALT-G", "OnToolbarGive"}}},
        {"barwnd_toolbar_magic", "ui/bar/magicstar", "\xE9\xAD\x94\xE6\x98\x9F\xE9\x99\x8D\xE4\xB8\x96 #red\xE5\xBD\x93\xE5\x89\x8D\xE5\x8F\xAF\xE8\xBF\x9B\xE8\xA1\x8C\xE6\x97\xB6\xE8\xBF\x90\xE5\x8D\x9C\xE5\x8D\xA6",
            "OnToolbarMagic", {            {"barwnd_toolbar_xingmingjuan", "ui/bar/enter_xingmingjuan", "\xE6\x98\x9F\xE5\x91\xBD\xE5\x8D\xB7", "OnToolbarXingMingJuan"}}},
        {"barwnd_toolbar_team", "ui/bar/organise", "\xE7\xBB\x84\xE9\x98\x9F\n\xE5\xBF\xAB\xE6\x8D\xB7\xE9\x94\xAE\xEF\xBC\x9A""ALT-T",
            "OnFindTeam", {}},
        {"barwnd_toolbar_task", "ui/bar/task", "\xE4\xBB\xBB\xE5\x8A\xA1\n\xE5\xBF\xAB\xE6\x8D\xB7\xE9\x94\xAE\xEF\xBC\x9A""ALT-Q",
            "OnToolbarTask", {            {"barwnd_toolbar_dailytask", "ui/bar/dailytask", "\xE4\xBB\x8A\xE6\x97\xA5\xE4\xBB\xBB\xE5\x8A\xA1", "OnToolbarDailyTask"}}},
        {"barwnd_toolbar_clan", "ui/bar/btnclan", "\xE5\xAE\xB6\xE6\x97\x8F\n\xE5\xBF\xAB\xE6\x8D\xB7\xE9\x94\xAE\xEF\xBC\x9A""ALT-J",
            "OnToolbarClan", {            {"barwnd_toolbar_faction", "ui/bar/faction", "\xE5\xB8\xAE\xE6\xB4\xBE\n\xE5\xBF\xAB\xE6\x8D\xB7\xE9\x94\xAE\xEF\xBC\x9A""ALT-B", "OnToolbarFaction"},
            {"barwnd_toolbar_camp", "ui/bar/camp", "\xE9\x98\xB5\xE8\x90\xA5", "OnToolbarCamp"}}},
        {"barwnd_toolbar_friend", "ui/bar/friend", "\xE5\xA5\xBD\xE5\x8F\x8B\n\xE5\xBF\xAB\xE6\x8D\xB7\xE9\x94\xAE\xEF\xBC\x9A""ALT-F",
            "OnToolbarFriend", {            {"barwnd_toolbar_home", "ui/bar/home", "\xE5\xAE\xB6\xE5\x9B\xAD", "OnToolbarHome"}}},
        {"barwnd_toolbar_shop", "ui/bar/market", "\xE5\x85\x83\xE5\xAE\x9D\xE5\x95\x86\xE5\xBA\x97",
            "OnToolbarShop", {            {"barwnd_toolbar_changwantequan", "ui/bar/enter_changwantequan", "\xE7\x95\x85\xE7\x8E\xA9\xE7\x89\xB9\xE6\x9D\x83", "OnToolbarChangWanTeQuan"}}},
        {"barwnd_toolbar_mail", "ui/bar/mail", "\xE4\xBF\xA1\xE7\xAE\xB1\n\xE5\xBF\xAB\xE6\x8D\xB7\xE9\x94\xAE\xEF\xBC\x9A""ALT-L",
            "OnToolbarMail", {}},
    };
    return specs;
}

std::string lower(std::string_view value) {
    std::string result(value);
    std::transform(result.begin(), result.end(), result.begin(), [](char c) {
        return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    });
    return result;
}

ScpNode make_node(std::string type, std::string_view name, LogicalRect rect) {
    ScpNode node;
    node.kind = "WINDOW";
    node.type = std::move(type);
    node.properties = {
        {"NAME", '"' + std::string(name) + '"'},
        {"RECT", std::to_string(rect.x) + ',' + std::to_string(rect.y) + ','
            + std::to_string(rect.width) + ',' + std::to_string(rect.height)},
    };
    return node;
}

void set_property(ScpNode& node, std::string key, std::string value) {
    for (auto& [existing, current] : node.properties) {
        if (existing == key) {
            current = std::move(value);
            return;
        }
    }
    node.properties.emplace_back(std::move(key), std::move(value));
}

void add_button_properties(ScpNode& node, std::string_view image,
    std::string_view tips, std::string_view code, bool hidden) {
    set_property(node, "BMPPATH", '"' + std::string(image) + '"');
    if (!tips.empty()) {
        set_property(node, "TIPS", '"' + std::string(tips) + '"');
    }
    if (hidden) {
        set_property(node, "HIDE", "\"1\"");
    }
    if (!code.empty()) {
        set_property(node, "MESSAGE",
            "FSM_BTN_MSG 1 CODE \"" + std::string(code) + "\"");
    }
}

struct MinimapButtonLayout {
    std::string_view path;
    std::string_view root;
    LogicalRect bounds;
};

constexpr MinimapButtonLayout kMinimapButtons[] = {
    {"ui/activity/redenvelope/redenvelopebtn.scp", "redenvelopebtn", {629, 130, 32, 32}},
    {"ui/main/honeymoonbtn.scp", "honeymoonbtn", {669, 130, 40, 32}},
    {"ui/main/petsmasheggbtn.scp", "PetSmashEggBtn", {704, 130, 40, 32}},
    {"ui/main/equipreparetips.scp", "reparetipbar", {730, 129, 32, 32}},
    {"ui/main/rankbtn.scp", "rankbtn", {760, 130, 40, 32}},
};

} // namespace

MainToolbarHost::MainToolbarHost(ScpWindows& windows, MessageBus& messages,
    ResourceProvider& resources, WindowLoader loader, std::function<void()> team_toggle)
    : windows_(windows), messages_(messages), resources_(resources),
      loader_(std::move(loader)), team_toggle_(std::move(team_toggle)) {
    ensure_func_shortcut();
    build_toolbar();
    load_minimap_buttons();
    for (const MainButtonSpec& spec : main_button_specs()) {
        const std::string control(spec.name);
        const std::string code(spec.code);
        const bool is_team = control == "barwnd_toolbar_team";
        subscriptions_.push_back(messages_.subscribe(control, "FSM_BTN_MSG",
            [this, control, code, is_team](const UiMessage& message) {
                if (message.code != code) {
                    return;
                }
                // Opening a button's panel stops its yellow-star notification.
                set_notification(control, false);
                if (is_team && team_toggle_) {
                    team_toggle_();
                }
            }));
        if (control == "barwnd_toolbar_pop1") {
            continue;
        }
        for (const SubButtonSpec& child : spec.children) {
            const std::string child_control(child.name);
            const std::string child_code(child.code);
            subscriptions_.push_back(messages_.subscribe(child_control, "FSM_BTN_MSG",
                [this, child_control, child_code](const UiMessage& message) {
                    if (message.code == child_code) {
                        set_notification(child_control, false);
                    }
                }));
        }
    }
    // pop1 is a hover-only container in the original client; clicking it (or
    // its trade/give entries without a target) has no panel action.
    for (const std::string_view control : {std::string_view("barwnd_toolbar_pop1"),
             std::string_view("barwnd_toolbar_trade"), std::string_view("barwnd_toolbar_give")}) {
        subscriptions_.push_back(messages_.subscribe(std::string(control), "FSM_BTN_MSG",
            [](const UiMessage&) {}));
    }
    // Default offline notifications evidenced in the original client; other
    // buttons stay off unless explicitly enabled through set_notification.
    set_notification("barwnd_toolbar_task", true);
    set_notification("barwnd_toolbar_friend", true);
}

void MainToolbarHost::set_notification(std::string_view control, bool enabled) {
    if (toolbar_window_ == nullptr) {
        return;
    }
    Widget* widget = toolbar_window_->find_widget(control);
    if (widget == nullptr) {
        return;
    }
    NotificationState& state = notifications_[std::string(control)];
    state.enabled = enabled;
    state.elapsed_ms = 0.0;
    if (!enabled) {
        state.phase = false;
        widget->set_notification_enabled(false);
        return;
    }
    state.phase = true;
    widget->set_notification_enabled(true);
    widget->set_notification_phase(true);
}

bool MainToolbarHost::notification_enabled(std::string_view control) const {
    const auto found = notifications_.find(std::string(control));
    return found != notifications_.end() && found->second.enabled;
}

bool MainToolbarHost::advance(double elapsed_ms) {
    if (!(elapsed_ms > 0.0) || toolbar_window_ == nullptr) {
        return false;
    }
    bool changed = false;
    for (auto& [control, state] : notifications_) {
        if (!state.enabled) {
            continue;
        }
        state.elapsed_ms += elapsed_ms;
        while (state.elapsed_ms >= kNotifyIntervalMs) {
            state.elapsed_ms -= kNotifyIntervalMs;
            state.phase = !state.phase;
            if (Widget* widget = toolbar_window_->find_widget(control)) {
                widget->set_notification_phase(state.phase);
                if (widget->visible()) {
                    changed = true;
                }
            }
        }
    }
    return changed;
}

bool MainToolbarHost::resolve_func_shortcut_layout(ScpDocument& document) {
    for (ScpNode& root : document.windows) {
        const std::string* name = root.property("NAME");
        if (name == nullptr || scp_unquote(*name) != "funcbtn_shortcut") {
            continue;
        }
        std::size_t index = 0;
        for (ScpNode& child : root.children) {
            if (lower(child.type) != "button") {
                continue;
            }
            set_property(child, "RECT", std::to_string(index * kShortcutStep)
                + ",-5,32,24");
            ++index;
        }
        return index != 0;
    }
    return false;
}

int MainToolbarHost::hovered_slot_index(int mouse_x) {
    if (mouse_x < 0) {
        return -1;
    }
    const int index = (mouse_x - kOriginX) / kSlotW;
    return index >= 0 && index < kSlotCount ? index : -1;
}

std::uint32_t MainToolbarHost::hover_scale_for_distance(int dx) {
    const int distance = std::min(kHoverRadius, std::abs(dx));
    const double remaining = static_cast<double>(kHoverRadius - distance);
    const double ratio = (remaining * remaining)
        / static_cast<double>(kHoverRadius * kHoverRadius);
    return static_cast<std::uint32_t>(static_cast<int>(
        static_cast<double>(kBaseScale)
        + ratio * static_cast<double>(kMaxScale - kBaseScale)));
}

std::uint32_t MainToolbarHost::scaled_icon_size(std::uint32_t scale) {
    return (64U * scale) >> 8;
}

int MainToolbarHost::hovered_button_x(int mouse_x, int slot_index) {
    const int slot_x = kOriginX + kSlotW * slot_index;
    const int cx = slot_x + kSlotW / 2;
    const int icon_w = static_cast<int>(
        scaled_icon_size(hover_scale_for_distance(mouse_x - cx)));
    return mouse_x - ((mouse_x - slot_x) * icon_w) / kSlotW;
}

std::array<MainToolbarHost::SlotLayout, 11> MainToolbarHost::compute_toolbar_layout(
    int mouse_x) {
    std::array<SlotLayout, 11> result{};
    const int hovered = hovered_slot_index(mouse_x);
    if (hovered < 0) {
        for (int i = 0; i < kSlotCount; ++i) {
            result[i] = {kOriginX + kSlotW * i, kSlotW, kBaseScale};
        }
        return result;
    }
    for (int i = 0; i < kSlotCount; ++i) {
        const int cx = kOriginX + kSlotW * i + kSlotW / 2;
        const int dx = std::abs(mouse_x - cx);
        const std::uint32_t scale = hover_scale_for_distance(dx);
        result[i] = {0, static_cast<int>(scaled_icon_size(scale)), scale};
    }
    result[hovered].x = hovered_button_x(mouse_x, hovered);
    for (int i = hovered - 1; i >= 0; --i) {
        result[i].x = result[i + 1].x - result[i].width;
    }
    for (int i = hovered + 1; i < kSlotCount; ++i) {
        result[i].x = result[i - 1].x + result[i - 1].width;
    }
    return result;
}

void MainToolbarHost::ensure_func_shortcut() {
    for (auto& window : windows_) {
        if (window == nullptr) {
            continue;
        }
        const Widget* first = window->find_widget("seriesFestivalBtn");
        if (first == nullptr) {
            continue;
        }
        if (!first->supported()) {
            try {
                auto replacement = loader_("ui/main/fucnbtn_shortcut.scp");
                if (replacement != nullptr) {
                    const Widget* root = window->find_widget("funcbtn_shortcut");
                    const bool visible = root != nullptr && root->visible();
                    replacement->set_widget_subtree_visible("funcbtn_shortcut", visible);
                    window = std::move(replacement);
                }
            } catch (const std::exception& error) {
                std::cerr << "SCP funcbtn_shortcut relayout failed: " << error.what() << '\n';
            }
        }
        synchronize_func_arrows();
        return;
    }
    try {
        if (auto window = loader_("ui/main/fucnbtn_shortcut.scp")) {
            windows_.push_back(std::move(window));
            synchronize_func_arrows();
        }
    } catch (const std::exception& error) {
        std::cerr << "SCP funcbtn_shortcut load failed: " << error.what() << '\n';
    }
}

void MainToolbarHost::synchronize_func_arrows() {
    bool visible = false;
    for (const auto& window : windows_) {
        if (window == nullptr) {
            continue;
        }
        if (const Widget* target = window->find_widget("funcbtn_shortcut")) {
            visible = target->visible();
            break;
        }
    }
    for (const auto& window : windows_) {
        if (window == nullptr) {
            continue;
        }
        if (window->find_widget("bar_funcbtn_show") != nullptr) {
            window->set_widget_subtree_visible("bar_funcbtn_show", !visible);
        }
        if (window->find_widget("bar_funcbtn_hide") != nullptr) {
            window->set_widget_subtree_visible("bar_funcbtn_hide", visible);
        }
    }
}

void MainToolbarHost::build_toolbar() {
    ScpDocument document;
    document.source_file = "native/ui/main/toolbar.scp";
    ScpNode root = make_node("WIN", "barwnd_toolbar",
        {kToolbarWndX, kToolbarWndY, kToolbarWndW, kToolbarWndH});

    // Native 376x24 bkbmp_800 drawn at (426,582); the viewport clips y>=600.
    ScpNode background = make_node("STATIC", "barwnd_toolbar_bg",
        {0, kBarBgOffsetY, 376, 24});
    set_property(background, "BMP", "\"ui/bar/bkbmp_800.a16\"");
    root.children.push_back(std::move(background));

    const auto& specs = main_button_specs();
    for (std::size_t index = 0; index < specs.size(); ++index) {
        const MainButtonSpec& spec = specs[index];
        ScpNode button = make_node("BUTTON", spec.name,
            {kLayoutOffX + static_cast<int>(index) * kSlotW,
                kLayoutOffY, kSlotW, kLayoutH});
        add_button_properties(button, spec.image, spec.tips, spec.code, false);
        root.children.push_back(std::move(button));
    }

    for (const MainButtonSpec& spec : specs) {
        for (const SubButtonSpec& child : spec.children) {
            ScpNode button = make_node("BUTTON", child.name, {0, 0, kSlotW, kLayoutH});
            add_button_properties(button, child.image, child.tips, child.code, true);
            root.children.push_back(std::move(button));
        }
    }
    document.windows.push_back(std::move(root));

    auto window = std::make_unique<ScpWindow>(std::move(document), resources_, messages_);
    toolbar_window_ = window.get();
    for (const MainButtonSpec& spec : specs) {
        if (Widget* button = toolbar_window_->find_widget(spec.name)) {
            button->set_render_scale(kBaseScale);
        }
        for (const SubButtonSpec& child : spec.children) {
            if (Widget* widget = toolbar_window_->find_widget(child.name)) {
                widget->set_render_scale(kBaseScale);
            }
        }
    }
    windows_.push_back(std::move(window));
}

void MainToolbarHost::load_minimap_buttons() {
    for (const MinimapButtonLayout& layout : kMinimapButtons) {
        std::unique_ptr<ScpWindow> window;
        try {
            window = loader_(layout.path);
        } catch (const std::exception& error) {
            std::cerr << "SCP minimap button load failed file=" << layout.path
                      << ": " << error.what() << '\n';
            continue;
        }
        if (window == nullptr) {
            continue;
        }
        window->set_widget_bounds(layout.root, layout.bounds);
        windows_.push_back(std::move(window));
    }
}

bool MainToolbarHost::handle_event(const WindowEvent& event) {
    if (event.type == WindowEvent::Type::input_cancelled) {
        if (hover_index_ >= 0) {
            reset_toolbar_layout();
            return true;
        }
        return false;
    }
    if (event.type != WindowEvent::Type::mouse_move
        || !event.logical_position.has_value() || toolbar_window_ == nullptr) {
        return false;
    }
    return update_hover(*event.logical_position);
}

bool MainToolbarHost::update_hover(LogicalPoint point) {
    if (toolbar_window_ == nullptr) {
        return false;
    }
    if (point.y >= kToolbarWndY && point.y < kToolbarWndY + kLayoutH) {
        const int hovered = hovered_slot_index(point.x);
        if (hovered >= 0) {
            if (hovered == hover_index_ && point.x == last_mouse_x_) {
                return false;
            }
            hover_index_ = hovered;
            last_mouse_x_ = point.x;
            layout_toolbar(point.x);
            return true;
        }
    }
    if (hover_index_ >= 0) {
        const MainButtonSpec& active = main_button_specs()[hover_index_];
        const Widget* anchor = toolbar_window_->find_widget(active.name);
        bool inside_union = anchor != nullptr && anchor->hit_bounds().contains(point);
        for (const SubButtonSpec& child : active.children) {
            if (inside_union) {
                break;
            }
            const Widget* widget = toolbar_window_->find_widget(child.name);
            if (widget != nullptr && widget->visible()
                && widget->hit_bounds().contains(point)) {
                inside_union = true;
            }
        }
        if (inside_union) {
            return false;
        }
        reset_toolbar_layout();
        return true;
    }
    return false;
}

void MainToolbarHost::layout_toolbar(int mouse_x) {
    const auto layout = compute_toolbar_layout(mouse_x);
    const auto& specs = main_button_specs();
    for (std::size_t i = 0; i < specs.size(); ++i) {
        const std::string_view name = specs[i].name;
        toolbar_window_->set_widget_bounds(name,
            {layout[i].x, kToolbarWndY, layout[i].width, kLayoutH});
        if (Widget* button = toolbar_window_->find_widget(name)) {
            button->set_render_scale(layout[i].scale);
        }
    }
    hide_submenus();
    if (hover_index_ < 0 || hover_index_ >= static_cast<int>(specs.size())) {
        return;
    }
    const MainButtonSpec& active = specs[hover_index_];
    const SlotLayout& slot = layout[hover_index_];
    if (active.children.empty()) {
        return;
    }
    // Children share the parent's base address and scaled width so parent
    // and children keep the exact same draw/hit left edge at every scale.
    // Each child inherits the parent's current scale (no independent tween)
    // and steps up by (slot_h + scaled_h) / 2: 32px at scale 128, 40px at
    // scale 192 (the former fixed 528/488/... slots are the 192 special
    // case). Bottom alignment grows the stack upward like the main button.
    const int scaled_h = static_cast<int>(scaled_icon_size(slot.scale));
    const int step_y = (kLayoutH + scaled_h) / 2;
    const int bottom_edge = kToolbarWndY + kLayoutH - step_y;
    for (std::size_t index = 0; index < active.children.size(); ++index) {
        const SubButtonSpec& child = active.children[index];
        const int slot_y = bottom_edge - kLayoutH
            - step_y * static_cast<int>(index);
        toolbar_window_->set_widget_bounds(child.name,
            {slot.x, slot_y, slot.width, kLayoutH});
        if (Widget* widget = toolbar_window_->find_widget(child.name)) {
            widget->set_render_scale(slot.scale);
        }
        toolbar_window_->set_widget_subtree_visible(child.name, true);
    }
}

void MainToolbarHost::hide_submenus() {
    for (const MainButtonSpec& spec : main_button_specs()) {
        for (const SubButtonSpec& child : spec.children) {
            toolbar_window_->set_widget_subtree_visible(child.name, false);
        }
    }
}

void MainToolbarHost::reset_toolbar_layout() {
    hide_submenus();
    for (std::size_t i = 0; i < main_button_specs().size(); ++i) {
        const std::string_view name = main_button_specs()[i].name;
        toolbar_window_->set_widget_bounds(name,
            {kOriginX + kSlotW * static_cast<int>(i), kToolbarWndY, kSlotW, kLayoutH});
        if (Widget* button = toolbar_window_->find_widget(name)) {
            button->set_render_scale(kBaseScale);
        }
    }
    hover_index_ = -1;
    last_mouse_x_ = -1;
}

} // namespace dhsh
