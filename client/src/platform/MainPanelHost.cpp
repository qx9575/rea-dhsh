#include "platform/MainPanelHost.h"

#include "resource/NzDecoder.h"
#include "resource/ResourceError.h"
#include "resource/ResourceProvider.h"

#include <algorithm>
#include <array>
#include <charconv>
#include <cctype>
#include <cstdio>
#include <cstdint>
#include <cstdlib>

#include <memory>
#include <cstddef>
#include <iostream>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace dhsh {
namespace {

struct PanelBinding {
    std::string_view control;
    std::string_view type;
    std::string_view code;
    std::string_view panel;
    std::string_view source;
};

constexpr PanelBinding kPanelBindings[] = {
    {"btn_revert", "FSM_BTN_MSG", "OnRapidResponse", "chat_revert", ""},
    {"chat_font_choose_btn", "FSM_MOUSE_UP", "OnShowColor", "chat_font_choose", ""},
    {"bar_smile", "FSM_BTN_MSG", "OnSelFace", "chat_face", "emote.csv"},
    {"bar_body_action", "FSM_BTN_MSG", "OnFace", "body", "ui/body/body.scp"},
    {"home_btnlist_bg_rightpoint", "FSM_BTN_MSG", "OnHomeBtn", "home_btnlist",
        "ui/home/home_btnlist.scp"},
    {"bar_worldmap", "FSM_BTN_MSG", "OnSwitchSmallMap", "sys_smallmap_win",
        "ui/main/smallmap.scp"},
    {"daynight_minimapbtn", "FSM_MOUSE_UP", "OnSwitchSmallestMap", "sys_map",
        "ui/main/minimap.scp"},
    {"daynight_mapname", "FSM_MOUSE_UP", "OnSwitchSmallestMap", "sys_map",
        "ui/main/minimap.scp"},
    {"newhelp_btn", "FSM_BTN_MSG", "OnOpenNewHelp", "newhelp",
        "ui/help/newhelp.scp"},
};

struct PanelCloseBinding {
    std::string_view control;
    std::string_view type;
    std::string_view code;
    std::string_view panel;
};

constexpr PanelCloseBinding kPanelCloseBindings[] = {
    {"newhelp_close", "FSM_BTN_MSG", "OnCloseWin", "newhelp"},
    {"minimap_close", "FSM_MOUSE_UP", "OnCloseMapWnd", "sys_map"},
};

struct BatchCloseRule {
    std::string_view widget_name;  // empty matches an unnamed OnClose button in this instance
    std::string_view message_type;
    std::string_view code;
};

struct BatchVisibilityRule {
    std::string_view widget_name;
    bool visible;
};

struct BatchPanelSpec {
    std::string_view key;
    std::string_view source;
    std::string_view toolbar_control;
    std::string_view open_code;
    std::vector<BatchCloseRule> closes;
    std::vector<BatchVisibilityRule> initial_visibility;
};

const std::array<BatchPanelSpec, 12>& batch_panel_specs() {
    static const std::array<BatchPanelSpec, 12> specs = {{
        {"task", "ui/task/task_main.scp", "barwnd_toolbar_task", "OnToolbarTask",
            {{"task_close", "FSM_BTN_MSG", "OnClose"}}, {}},
        {"dailytask", "ui/task/dailytask_main.scp", "barwnd_toolbar_dailytask", "OnToolbarDailyTask",
            {{"give_close", "FSM_BTN_MSG", "OnClose"}}, {}},
        {"clan", "ui/clan/clanmain.scp", "barwnd_toolbar_clan", "OnToolbarClan",
            {{"clanmain_close", "FSM_MOUSE_UP", "OnClose"}}, {}},
        {"friend", "ui/friend/friend.scp", "barwnd_toolbar_friend", "OnToolbarFriend",
            {{"Friend_sub_close", "FSM_BTN_MSG", "OnClose"},
                {"Friend_blacklist_close", "FSM_BTN_MSG", "OnClose"}}, {}},
        {"mail", "ui/mail/mail_main.scp", "barwnd_toolbar_mail", "OnToolbarMail",
            {{"mail_main_receive_close", "FSM_BTN_MSG", "OnClose"},
                {"mail_main_send_close", "FSM_BTN_MSG", "OnClose"}},
            // Initial receive-page rule (VAs from 1.50.42 build, to be
            // re-pinned for 1.50.45 in per-window round): receive visible,
            // send hidden. Without it both
            // pages ship HIDE-less and overlap in the raw SCP.
            {{"mail_main_receive", true}, {"mail_main_send", false}}},
        {"shop", "ui/ib/ib_main3.scp", "barwnd_toolbar_shop", "OnToolbarShop",
            {{"ib_main_close", "FSM_BTN_MSG", "OnClose"}}, {}},
        {"magicstar", "ui/magicstar/main.scp", "barwnd_toolbar_magic", "OnToolbarMagic",
            {{"main_close", "FSM_BTN_MSG", "OnClose"}}, {}},
        {"starpalace", "ui/stargod/palace.scp", "barwnd_toolbar_starpalace", "OnToolbarStarPalace",
            {{"", "FSM_BTN_MSG", "OnClose"}},
            // Native 0x674c60 loop applies wndTitle/win/inner visibility in host sync.
            {}},
        {"starlegend", "ui/stargod/Legend.scp", "barwnd_toolbar_starlegend", "OnToolbarStarLegend",
            {{"", "FSM_BTN_MSG", "OnClose"}}, {}},
        {"stargod", "ui/stargod/Main.scp", "barwnd_toolbar_stargod", "OnToolbarStarGod",
            {{"BtnClose", "FSM_BTN_MSG", "OnClose"}}, {}},
        {"starmoon", "ui/stargod/starmoon/starMoonMain.scp", "barwnd_toolbar_starmoon", "OnToolbarStarMoon",
            {{"btn_close", "FSM_BTN_MSG", "OnClose"}}, {}},
        {"xingpan", "ui/xingpan/xingpan.scp", "barwnd_toolbar_xingpan", "OnToolbarXingPan",
            {{"btn_Close", "FSM_BTN_MSG", "OnClose"}},
            {{"bg_xingpan", true}, {"bg_xingyuan", false}, {"bg_xingtu", false},
                {"bg_tujian", false}, {"bg_XYBB", false}, {"bg_XYCN", false}}},
    }};
    return specs;
}

std::string trim(std::string_view value) {
    constexpr std::string_view whitespace = " \t\r\n";
    const std::size_t first = value.find_first_not_of(whitespace);
    if (first == std::string_view::npos) {
        return {};
    }
    const std::size_t last = value.find_last_not_of(whitespace);
    return std::string(value.substr(first, last - first + 1));
}

std::vector<std::string_view> csv_fields(std::string_view line) {
    std::vector<std::string_view> fields;
    std::size_t begin = 0;
    while (true) {
        const std::size_t comma = line.find(',', begin);
        fields.push_back(line.substr(begin, comma == std::string_view::npos
            ? std::string_view::npos : comma - begin));
        if (comma == std::string_view::npos) {
            return fields;
        }
        begin = comma + 1;
    }
}

int csv_integer(std::string_view field) {
    const std::string value = trim(field);
    int result = 0;
    const auto parsed = std::from_chars(value.data(), value.data() + value.size(), result);
    if (value.empty() || parsed.ec != std::errc{}
        || parsed.ptr != value.data() + value.size()) {
        throw ResourceError("invalid integer in emote.csv: " + value);
    }
    return result;
}

struct EmoteConfig {
    LogicalRect frame;
    std::string background;
    LogicalRect list;
    int item_width = 0;
    int item_height = 0;
    int frame_ms = 0;
};

EmoteConfig load_emote_config(ResourceProvider& resources) {
    std::vector<std::byte> bytes = resources.bytes("emote.csv");
    if (bytes.size() >= 2 && bytes[0] == std::byte{'N'} && bytes[1] == std::byte{'Z'}) {
        bytes = NzDecoder::decode(bytes);
    }
    const std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::vector<std::vector<std::string_view>> rows;
    std::size_t begin = 0;
    while (begin < text.size()) {
        const std::size_t end = text.find('\n', begin);
        const std::string_view line(text.data() + begin,
            (end == std::string::npos ? text.size() : end) - begin);
        if (!trim(line).empty()) {
            rows.push_back(csv_fields(line));
        }
        if (end == std::string::npos) {
            break;
        }
        begin = end + 1;
    }
    if (rows.size() < 5 || rows[0].size() < 5 || rows[1].size() < 2
        || rows[2].size() < 5 || rows[3].size() < 3 || rows[4].size() < 2) {
        throw ResourceError("emote.csv is missing its native frame/list declarations");
    }
    EmoteConfig config{
        {csv_integer(rows[0][1]), csv_integer(rows[0][2]),
            csv_integer(rows[0][3]), csv_integer(rows[0][4])},
        trim(rows[1][1]),
        {csv_integer(rows[2][1]), csv_integer(rows[2][2]),
            csv_integer(rows[2][3]), csv_integer(rows[2][4])},
        csv_integer(rows[3][1]), csv_integer(rows[3][2]), csv_integer(rows[4][1]),
    };
    if (config.frame.width <= 0 || config.frame.height <= 0
        || config.list.width <= 0 || config.list.height <= 0
        || config.item_width <= 0 || config.item_height <= 0 || config.frame_ms <= 0
        || config.background.empty()) {
        throw ResourceError("emote.csv contains an invalid frame/list declaration");
    }
    return config;
}


const ScpNode* find_node_named(const ScpNode& node, std::string_view name) {
    if (const std::string* np = node.property("NAME")) {
        if (scp_unquote(*np) == name) {
            return &node;
        }
    }
    for (const ScpNode& child : node.children) {
        if (const ScpNode* found = find_node_named(child, name)) {
            return found;
        }
    }
    return nullptr;
}

const ScpNode* find_node_named_in_doc(const ScpWindow& window, std::string_view name) {
    for (const ScpNode& root : window.document().windows) {
        if (const ScpNode* found = find_node_named(root, name)) {
            return found;
        }
    }
    return nullptr;
}

Widget* widget_for_node_ptr(ScpWindow& window, const ScpNode* target) {
    if (target == nullptr) {
        return nullptr;
    }
    for (std::size_t i = 0; i < window.widgets().size(); ++i) {
        Widget* w = window.widget_at(i);
        if (w != nullptr && &w->node() == target) {
            return w;
        }
    }
    return nullptr;
}

Widget* direct_named_child(ScpWindow& window, std::string_view parent_name,
    std::string_view child_name) {
    const ScpNode* parent_node = find_node_named_in_doc(window, parent_name);
    if (parent_node == nullptr) {
        return nullptr;
    }
    for (const ScpNode& child : parent_node->children) {
        if (const std::string* np = child.property("NAME")) {
            if (scp_unquote(*np) == child_name) {
                return widget_for_node_ptr(window, &child);
            }
        }
    }
    return nullptr;
}

std::vector<Widget*> direct_button_children(ScpWindow& window,
    std::string_view parent_name) {
    std::vector<Widget*> out;
    const ScpNode* parent_node = find_node_named_in_doc(window, parent_name);
    if (parent_node == nullptr) {
        return out;
    }
    for (const ScpNode& child : parent_node->children) {
        if (child.kind != "WINDOW" || child.type != "BUTTON") {
            continue;
        }
        if (Widget* w = widget_for_node_ptr(window, &child)) {
            out.push_back(w);
        }
    }
    return out;
}

std::string trim_param_copy(std::string_view value) {
    return trim(value);
}

std::string user_param_value(const Widget& widget, std::string_view key) {
    // Native GetParamString (0x8b5370 -> param map at +0x1a0) reads named keys
    // from repeated USERPARAM declarations ("tab3=...", "type=...", "sort=...").
    for (const auto& [prop_key, raw_value] : widget.node().properties) {
        if (prop_key != "USERPARAM") {
            continue;
        }
        const std::string line = scp_unquote(raw_value);
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos) {
            continue;
        }
        if (trim_param_copy(std::string_view(line).substr(0, eq)) == key) {
            return trim_param_copy(std::string_view(line).substr(eq + 1));
        }
    }
    return {};
}

std::vector<std::string> split_semicolon_list(const std::string& value) {
    std::vector<std::string> out;
    std::size_t begin = 0;
    while (begin <= value.size()) {
        const std::size_t end = value.find(';', begin);
        const std::string item = trim(value.substr(begin,
            end == std::string::npos ? std::string::npos : end - begin));
        if (!item.empty()) {
            out.push_back(item);
        }
        if (end == std::string::npos) {
            break;
        }
        begin = end + 1;
    }
    return out;
}

bool ends_with_lower_a16(std::string_view path) {
    if (path.size() < 4) {
        return false;
    }
    std::string tail(path.substr(path.size() - 4));
    for (char& ch : tail) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return tail == ".a16";
}

LogicalPoint a16_hotspot_offset(ResourceProvider& resources, std::string_view raw_path) {
    std::string path(raw_path);
    std::replace(path.begin(), path.end(), '\\', '/');
    if (!ends_with_lower_a16(path)) {
        return {0, 0};
    }
    try {
        std::vector<std::byte> data;
        try {
            data = resources.bytes(path);
        } catch (const std::exception&) {
            if (path.starts_with("ui/")) {
                data = resources.bytes(path.substr(3));
            } else {
                return {0, 0};
            }
        }
        if (data.size() >= 2 && data[0] == std::byte{'N'} && data[1] == std::byte{'Z'}) {
            data = NzDecoder::decode(data);
        }
        if (data.size() < 10) {
            return {0, 0};
        }
        const auto read_i16 = [&](std::size_t off) -> std::int32_t {
            const unsigned lo = std::to_integer<unsigned>(data[off]);
            const unsigned hi = std::to_integer<unsigned>(data[off + 1]);
            return static_cast<std::int16_t>(static_cast<unsigned short>(lo | (hi << 8)));
        };
        return {read_i16(4), read_i16(6)};
    } catch (const std::exception&) {
        return {0, 0};
    }
}

struct LegendCsvLayout {
    int star_id = 1;
    std::array<std::array<int, 2>, 7> pos{};
    std::array<std::array<int, 4>, 6> line{};
};

std::optional<LegendCsvLayout> load_legend_csv_first_row(ResourceProvider& resources) {
    std::vector<std::byte> bytes;
    bool loaded = false;
    for (const char* path : {"config/ui/stargod/Legend.csv", "ui/stargod/Legend.csv",
             "stargod/Legend.csv"}) {
        try {
            bytes = resources.bytes(path);
            loaded = true;
            break;
        } catch (const std::exception&) {
        }
    }
    if (!loaded) {
        return std::nullopt;
    }
    if (bytes.size() >= 2 && bytes[0] == std::byte{'N'} && bytes[1] == std::byte{'Z'}) {
        bytes = NzDecoder::decode(bytes);
    }
    const std::string text(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    std::vector<std::vector<std::string_view>> rows;
    std::size_t begin = 0;
    while (begin < text.size()) {
        const std::size_t end = text.find('\n', begin);
        const std::string_view line(text.data() + begin,
            (end == std::string::npos ? text.size() : end) - begin);
        if (!trim(line).empty()) {
            rows.push_back(csv_fields(line));
        }
        if (end == std::string::npos) {
            break;
        }
        begin = end + 1;
    }
    if (rows.size() < 2 || rows[1].size() < 15) {
        return std::nullopt;
    }
    auto parse_int = [](std::string_view v) -> int {
        const std::string t = trim(v);
        int out = 0;
        if (t.empty()) {
            return 0;
        }
        std::from_chars(t.data(), t.data() + t.size(), out);
        return out;
    };
    auto split_pipe = [](std::string_view field) -> std::vector<std::string_view> {
        std::vector<std::string_view> parts;
        std::size_t start = 0;
        while (true) {
            const std::size_t bar = field.find('|', start);
            parts.push_back(field.substr(start, bar == std::string_view::npos
                ? std::string_view::npos : bar - start));
            if (bar == std::string_view::npos) {
                return parts;
            }
            start = bar + 1;
        }
    };
    const std::vector<std::string_view>& cols = rows[1];
    LegendCsvLayout layout;
    layout.star_id = parse_int(cols[0]);
    if (layout.star_id < 1 || layout.star_id > 16) {
        layout.star_id = 1;
    }
    for (int i = 0; i < 7; ++i) {
        const auto p = split_pipe(cols[2 + i]);
        if (p.size() >= 2) {
            layout.pos[i] = {parse_int(p[0]), parse_int(p[1])};
        }
    }
    for (int j = 0; j < 6; ++j) {
        const auto l = split_pipe(cols[9 + j]);
        if (l.size() >= 4) {
            layout.line[j] = {parse_int(l[0]), parse_int(l[1]),
                parse_int(l[2]), parse_int(l[3])};
        }
    }
    return layout;
}

struct BoolFlagGuard {
    bool& flag;
    explicit BoolFlagGuard(bool& f) : flag(f) { flag = true; }
    ~BoolFlagGuard() { flag = false; }
};


} // namespace

MainPanelHost::MainPanelHost(ScpWindows& windows, MessageBus& messages,
    ResourceProvider& resources, WindowLoader loader)
    : windows_(windows), messages_(messages), resources_(resources),
      loader_(std::move(loader)) {
    // Reserve capacity once at construction (outside handle_scp_event loops)
    // so loading a window lazily inside a MessageBus click callback push_backs
    // into windows_ without reallocating and invalidating reverse iterators.
    windows_.reserve(windows_.size() + 64);
    for (const PanelBinding& binding : kPanelBindings) {
        subscriptions_.push_back(messages_.subscribe(std::string(binding.control),
            std::string(binding.type), [this, binding](const UiMessage& message) {
                if (message.code == binding.code) {
                    toggle_panel(binding.panel, binding.source);
                }
            }));
    }
    // Bottom bar bar_worldteam also carries native CODE OnFindTeam (same team
    // window action as toolbar barwnd_toolbar_team); route to the pinned team
    // preview instead of legacy team_worldteam.
    subscriptions_.push_back(messages_.subscribe("bar_worldteam", "FSM_BTN_MSG",
        [this](const UiMessage& message) {
            if (message.code == "OnFindTeam") {
                toggle_team();
            }
        }));
    for (const PanelCloseBinding& binding : kPanelCloseBindings) {
        subscriptions_.push_back(messages_.subscribe(std::string(binding.control),
            std::string(binding.type), [this, binding](const UiMessage& message) {
                if (message.code == binding.code) {
                    close_panel(binding.panel);
                }
            }));
    }
    for (const std::string_view control : {std::string_view("bar_barbtn_show"),
             std::string_view("bar_barbtn_hide")}) {
        subscriptions_.push_back(messages_.subscribe(std::string(control), "FSM_BTN_MSG",
            [this](const UiMessage& message) {
                if (message.code == "OnSwitchSkillList") {
                    toggle_shortcut("skill_shortcut", "ui/user/skillskey.scp",
                        "bar_barbtn_show", "bar_barbtn_hide");
                }
            }));
    }
    for (const std::string_view control : {std::string_view("bar_funcbtn_show"),
             std::string_view("bar_funcbtn_hide")}) {
        subscriptions_.push_back(messages_.subscribe(std::string(control), "FSM_BTN_MSG",
            [this](const UiMessage& message) {
                if (message.code == "OnSwitchFuncList") {
                    toggle_shortcut("funcbtn_shortcut", "ui/main/fucnbtn_shortcut.scp",
                        "bar_funcbtn_show", "bar_funcbtn_hide");
                }
            }));
    }
    for (std::size_t i = 0; i < kBatchPanelCount; ++i) {
        const BatchPanelSpec& spec = batch_panel_specs()[i];
        const std::string open_code(spec.open_code);
        subscriptions_.push_back(messages_.subscribe(std::string(spec.toolbar_control),
            "FSM_BTN_MSG", [this, i, open_code](const UiMessage& message) {
                if (message.code == open_code) {
                    toggle_batch_panel(i);
                }
            }));
    }
    // Synchronize only already loaded state. In particular this does not load
    // the skill bar (or any other on-demand panel) during startup.
    synchronize_arrows("skill_shortcut", "bar_barbtn_show", "bar_barbtn_hide");
    synchronize_arrows("funcbtn_shortcut", "bar_funcbtn_show", "bar_funcbtn_hide");
}

void MainPanelHost::toggle_team() {
    // 1.50.45 native team manager has separate singleton windows (not stacked):
    // FSMapTeamList ("teamlist_map.scp") singleton at [0xac2144] via getter
    // 0x5e2cc0 for ungrouped nearby/apply/create, and
    // FSHeaderTeamMateList ("teamlist_captain.scp") singleton at [0xac2140] via
    // getter 0x5e25a0 for grouped team/member and captain management. Toolbar
    // toggle: close if any preview window is open; otherwise open default
    // ungrouped nearby preview.
    const bool any_visible = (team_map_win_ != nullptr && team_map_win_->root_visible())
        || (team_captain_win_ != nullptr && team_captain_win_->root_visible());
    if (any_visible) {
        if (team_map_win_ != nullptr) team_map_win_->set_root_visible(false);
        if (team_captain_win_ != nullptr) team_captain_win_->set_root_visible(false);
        std::cout << "BatchTeamState state=closed" << std::endl;
        return;
    }
    team_show_ungrouped();
}

ScpWindow* MainPanelHost::ensure_team_map_window() {
    if (team_map_win_ != nullptr) {
        return team_map_win_;
    }
    auto window = loader_("ui/team/teamlist_map.scp");
    if (window == nullptr) {
        return nullptr;
    }
    team_map_win_ = window.get();
    windows_.push_back(std::move(window));
    ScpWindow& win = *team_map_win_;

    // Native teamlist_nearby2.a16 is 344x400 with A16 header (8,0) on root
    // teamlist_map; child buttons draw at widget_pos + RECT while A16 draws at
    // widget_pos + (8,0). Our renderer draws root BMP at root bounds and child
    // images at child bounds, so per-widget one-time delta = child_img_off -
    // (8,0) reproduces native draw positions (verified pixel-exact against
    // team.png TR: create (57,364), apply (139,364), invite (221,364), close
    // close3 at (307,3)). Root bounds size set to natural image size.
    Widget* root = win.widget_at(0);
    LogicalPoint base_off{8, 0};
    if (root != nullptr) {
        if (const Image* img = root->image()) {
            root->set_size(static_cast<std::int32_t>(img->width),
                static_cast<std::int32_t>(img->height));
        }
        if (const std::string* bmp = root->node().property("BMP")) {
            base_off = a16_hotspot_offset(resources_, scp_unquote(*bmp));
        }
    }
    for (std::size_t i = 1; i < win.widgets().size(); ++i) {
        Widget* w = win.widget_at(i);
        if (w == nullptr) continue;
        LogicalPoint img_off{0, 0};
        if (const std::string* bmp = w->node().property("BMP")) {
            img_off = a16_hotspot_offset(resources_, scp_unquote(*bmp));
        }
        w->translate(LogicalPoint{img_off.x - base_off.x, img_off.y - base_off.y});
    }

    // Local preview subscriptions (never network):
    // - OnCreateTeam button (Btncreate.apg): native FSMapTeamList OnCreateTeam
    //   0x5e2b20 calls team manager then ShowWindow(0,1) on itself. Here local
    //   click switches to grouped preview and hides ungrouped window.
    Widget* create_btn = win.find_widget("teamlist_nearby_create");
    Widget* close_btn = win.find_widget("teamlist_map_close");
    const std::weak_ptr<int> weak_alive(local_alive_token_);
    if (create_btn != nullptr) {
        subscriptions_.push_back(messages_.subscribe("teamlist_nearby_create", "FSM_BTN_MSG",
            [this, weak_alive, create_btn](const UiMessage& message) {
                if (weak_alive.expired() || message.source_widget != create_btn
                    || message.code != "OnCreateTeam") {
                    return;
                }
                team_show_grouped(1);
            }));
    }
    // Native OnClose 0x5e2d50 on teamlist_map_close ShowWindow(0,1) hides window.
    if (close_btn != nullptr) {
        subscriptions_.push_back(messages_.subscribe("teamlist_map_close", "FSM_MOUSE_UP",
            [this, weak_alive, close_btn](const UiMessage& message) {
                if (weak_alive.expired() || message.source_widget != close_btn
                    || message.code != "OnClose" || team_map_win_ == nullptr) {
                    return;
                }
                team_map_win_->set_root_visible(false);
                std::cout << "BatchTeamState state=closed source=teamlist_map" << std::endl;
            }));
    }

    // Hit labels for live physical acceptance (geometry fixed after one-time shift).
    const auto emit_item = [&](std::string_view label, const Widget* w) {
        if (w == nullptr) return;
        const LogicalRect b = w->hit_bounds();
        std::cout << "BatchTeamItem window=map label=" << label
                  << " cx=" << (b.x + b.width / 2) << " cy=" << (b.y + b.height / 2)
                  << std::endl;
    };
    emit_item("map_create", create_btn);
    emit_item("map_apply", win.find_widget("teamlist_nearby_apply"));
    emit_item("map_invite", win.find_widget("teamlist_nearby_invite"));
    emit_item("map_close", close_btn);
    return team_map_win_;
}

ScpWindow* MainPanelHost::ensure_team_captain_window() {
    if (team_captain_win_ != nullptr) {
        return team_captain_win_;
    }
    auto window = loader_("ui/team/teamlist_captain.scp");
    if (window == nullptr) {
        return nullptr;
    }
    team_captain_win_ = window.get();
    windows_.push_back(std::move(window));
    ScpWindow& win = *team_captain_win_;

    // Native FSHeaderTeamMateList InitChild 0x5e2000 binds teamlist_main to
    // +0x530 (0x5e2011) and teamlist_nearby to +0x538 (0x5e2033). Each child
    // page has A16 bg (teamlist_member_new2.a16 / teamlist_nearby2.a16, 344x400,
    // header (8,0)) with tab highlight baked in. Keep each page widget at its
    // initial bounds origin (bg draws at root+(0,0)) and shift descendants from
    // initial bounds by img_off - (8,0) once; root-level give_close shifts by
    // -(8,0) to (307,3) over baked cyan X on both backgrounds (verified against
    // team.png TL and BL positions).
    const char* pages[] = {"teamlist_main", "teamlist_nearby"};
    for (const char* pname : pages) {
        Widget* page_w = win.find_widget(pname);
        if (page_w == nullptr) continue;
        if (const Image* img = page_w->image()) {
            page_w->set_size(static_cast<std::int32_t>(img->width),
                static_cast<std::int32_t>(img->height));
        }
        LogicalPoint base_off{8, 0};
        if (const std::string* bmp = page_w->node().property("BMP")) {
            base_off = a16_hotspot_offset(resources_, scp_unquote(*bmp));
        }
        std::vector<std::pair<Widget*, LogicalPoint>> deltas;
        std::function<void(const ScpNode&)> collect = [&](const ScpNode& node) {
            for (const ScpNode& child : node.children) {
                if (Widget* w = widget_for_node_ptr(win, &child)) {
                    LogicalPoint img_off{0, 0};
                    if (const std::string* bmp = child.property("BMP")) {
                        img_off = a16_hotspot_offset(resources_, scp_unquote(*bmp));
                    }
                    deltas.emplace_back(w, LogicalPoint{
                        img_off.x - base_off.x, img_off.y - base_off.y});
                }
                collect(child);
            }
        };
        collect(page_w->node());
        for (const auto& [w, delta] : deltas) {
            w->translate(delta);
        }
    }
    if (Widget* close_w = win.find_widget("give_close")) {
        close_w->translate(LogicalPoint{-8, 0});
    }
    // Note: asklist_Btn is inside a /* ... */ block comment in updated SCP
    // (lines 251-258), so parsed tree already excludes it (matches team.png BL).

    // Two switch tab buttons live on opposite pages (native pure ShowWindow
    // handlers have zero SetBMP calls): teamlist_showplayerlist on teamlist_main
    // is the "附近玩家" switch (OnShowPlayerList 0x5e2370 shows teamlist_nearby
    // and hides teamlist_main); teamlist_showmember on teamlist_nearby is the
    // "队伍成员" switch (OnShowTeamInfo 0x5e2160 shows teamlist_main and hides
    // teamlist_nearby). LocalRadioGroup index 0 = nearby, index 1 = member;
    // grouped default page is teamlist_main (index 1) per SCP (teamlist_main
    // visible, teamlist_nearby HIDE=1) and team.png BL.
    LocalRadioGroup* tab_group = win.add_local_radio_group(
        {win.find_widget("teamlist_showplayerlist"), win.find_widget("teamlist_showmember")},
        1, LocalRadioGroup::Style::DisableSelected, false, true);
    if (tab_group != nullptr) {
        tab_group->set_on_changed([this, weak_alive = std::weak_ptr<int>(local_alive_token_)](int selected) {
            if (!weak_alive.expired()) {
                team_captain_sync_tab(selected);
            }
        });
        team_captain_tabs_group_ = tab_group;
    }

    // Local disband preview: OnDismiss 0x5e20b0 is business entry (calls team
    // manager dismiss); locally switch back to ungrouped preview state only.
    Widget* disband_btn = win.find_widget("disband_Btn");
    const std::weak_ptr<int> weak_alive(local_alive_token_);
    if (disband_btn != nullptr) {
        subscriptions_.push_back(messages_.subscribe("disband_Btn", "FSM_BTN_MSG",
            [this, weak_alive, disband_btn](const UiMessage& message) {
                if (weak_alive.expired() || message.source_widget != disband_btn
                    || message.code != "OnDismiss") {
                    return;
                }
                team_show_ungrouped();
            }));
    }
    // give_close in teamlist_captain.scp uses local SHOWHIDE on root (SCP
    // MESSAGE FSM_MOUSE_UP -1 SHOWHIDE "teamlist_captain") -> ScpWindow local
    // toggle already hides root without host hook.

    const auto emit_item = [&](std::string_view label, const Widget* w) {
        if (w == nullptr) return;
        const LogicalRect b = w->hit_bounds();
        std::cout << "BatchTeamItem window=captain label=" << label
                  << " cx=" << (b.x + b.width / 2) << " cy=" << (b.y + b.height / 2)
                  << std::endl;
    };
    emit_item("cap_disband", disband_btn);
    emit_item("cap_close", win.find_widget("give_close"));
    emit_item("cap_tab_nearby", win.find_widget("teamlist_showplayerlist"));
    emit_item("cap_tab_member", win.find_widget("teamlist_showmember"));
    emit_item("cap_exalt", win.find_widget("exalt_Btn"));
    emit_item("cap_kickout", win.find_widget("kickout_Btn"));
    emit_item("cap_invite", win.find_widget("teamlist_nearby_invite"));
    return team_captain_win_;
}

void MainPanelHost::bring_team_window_front(ScpWindow* owner) {
    const auto found = std::find_if(windows_.begin(), windows_.end(),
        [&](const std::unique_ptr<ScpWindow>& w) { return w.get() == owner; });
    if (found != windows_.end() && found + 1 != windows_.end()) {
        std::rotate(found, found + 1, windows_.end());
    }
}

void MainPanelHost::team_show_ungrouped() {
    ScpWindow* map_win = ensure_team_map_window();
    if (map_win == nullptr) return;
    if (team_captain_win_ != nullptr) {
        team_captain_win_->set_root_visible(false);
    }
    // Default ungrouped nearby view per native FSMapTeamList open helper
    // 0x5e2d80 arg 0 (shows create +0x49c and apply +0x4a0 via slot +0x28 at
    // 0x5e2dcf/0x5e2df3; invite stays visible in SCP).
    map_win->set_widget_subtree_visible("teamlist_nearby_create", true);
    map_win->set_widget_subtree_visible("teamlist_nearby_apply", true);
    map_win->set_widget_subtree_visible("teamlist_nearby_invite", true);
    map_win->set_root_visible(true);
    // No windows_ reorder inside bus callbacks; only one team window is visible at once.
    std::cout << "BatchTeamState state=ungrouped tab=0" << std::endl;
}

void MainPanelHost::team_show_grouped(int tab_index) {
    ScpWindow* cap_win = ensure_team_captain_window();
    if (cap_win == nullptr) return;
    if (team_map_win_ != nullptr) {
        team_map_win_->set_root_visible(false);
    }
    if (tab_index != 0 && tab_index != 1) tab_index = 1;
    team_captain_sync_tab(tab_index);
    cap_win->set_root_visible(true);
}

void MainPanelHost::team_captain_sync_tab(int tab_index) {
    if (team_captain_win_ == nullptr || team_syncing_) {
        return;
    }
    if (tab_index != 0 && tab_index != 1) return;
    BoolFlagGuard guard(team_syncing_);
    ScpWindow& win = *team_captain_win_;
    if (team_captain_tabs_group_ != nullptr) {
        team_captain_tabs_group_->select(tab_index, false);
    }
    // Native pinned handlers: OnShowPlayerList 0x5e2370 hides +0x530
    // (teamlist_main) via ShowWindow(0,1) and shows +0x538 (teamlist_nearby);
    // OnShowTeamInfo 0x5e2160 shows +0x530 and hides +0x538.
    win.set_widget_subtree_visible("teamlist_nearby", tab_index == 0);
    win.set_widget_subtree_visible("teamlist_main", tab_index == 1);
    std::cout << "BatchTeamState state=grouped tab=" << tab_index << std::endl;
}

MainPanelHost::~MainPanelHost() {
    // Expire weak tokens held by LocalRadioGroup callbacks before windows die.
    local_alive_token_.reset();
    for (MessageBus::Subscription token : subscriptions_) {
        messages_.unsubscribe(token);
    }
}

bool MainPanelHost::batch_panel_visible(std::string_view source) const {
    const ScpWindow* window = batch_panel_window(source);
    return window != nullptr && window->root_visible();
}

ScpWindow* MainPanelHost::batch_panel_window(std::string_view source) const {
    const auto& specs = batch_panel_specs();
    for (std::size_t i = 0; i < specs.size(); ++i) {
        if (specs[i].source == source) {
            return batch_panels_[i].window;
        }
    }
    return nullptr;
}

std::size_t MainPanelHost::batch_panel_load_count(std::string_view source) const {
    const auto& specs = batch_panel_specs();
    for (std::size_t i = 0; i < specs.size(); ++i) {
        if (specs[i].source == source) {
            return batch_panels_[i].load_count;
        }
    }
    return 0;
}

std::vector<LogicalRect> MainPanelHost::batch_close_rects(std::string_view source) const {
    std::vector<LogicalRect> result;
    for (std::size_t i = 0; i < kBatchPanelCount; ++i) {
        if (batch_panel_specs()[i].source != source) {
            continue;
        }
        for (const Widget* widget : batch_panels_[i].close_widgets) {
            if (widget != nullptr) {
                result.push_back(widget->hit_bounds());
            }
        }
        break;
    }
    return result;
}

void MainPanelHost::toggle_batch_panel(std::size_t index) {
    const BatchPanelSpec& spec = batch_panel_specs()[index];
    BatchPanelRuntime& rt = batch_panels_[index];
    if (rt.window != nullptr) {
        if (rt.window->root_visible()) {
            close_batch_panel(index, "toolbar");
        } else {
            // Bring this instance above HUD/toolbar and previously opened
            // popups (end of windows_: painted last, hit tested first).
            // Moving unique_ptr keeps ScpWindow/Widget heap addresses.
            const auto found = std::find_if(windows_.begin(), windows_.end(),
                [&](const std::unique_ptr<ScpWindow>& w) { return w.get() == rt.window; });
            if (found != windows_.end() && found + 1 != windows_.end()) {
                std::rotate(found, found + 1, windows_.end());
            }
            rt.window->set_root_visible(true);
            apply_batch_local_defaults(index);
            std::cout << "BatchPanel open source=" << spec.source << " key=" << spec.key
                      << " instance=" << static_cast<const void*>(rt.window)
                      << " windows=" << windows_.size() << " loads=" << rt.load_count
                      << std::endl;
        }
        return;
    }

    std::unique_ptr<ScpWindow> loaded;
    try {
        loaded = loader_(spec.source);
    } catch (const std::exception& error) {
        std::cerr << "SCP batch panel load failed file=" << spec.source << ": "
                  << error.what() << '\n';
        return;
    }
    if (loaded == nullptr || loaded->widgets().empty()) {
        std::cerr << "SCP batch panel root missing file=" << spec.source << '\n';
        return;
    }
    rt.load_count += 1;
    ScpWindow* raw = loaded.get();
    raw->set_root_visible(true);
    for (const BatchVisibilityRule& rule : spec.initial_visibility) {
        raw->set_widget_subtree_visible(rule.widget_name, rule.visible);
    }

    // Bind close entries on this exact instance's source widgets. Local
    // FSM_SHOW / FSM_SWITCHSHOW actions never dispatch to the bus and are
    // skipped here as well; they remain purely local to this ScpWindow.
    const std::vector<UiMessage> declarations = raw->message_declarations();
    std::vector<std::pair<const Widget*, std::string>> bound;
    for (const UiMessage& decl : declarations) {
        if (decl.local_action != UiLocalAction::none || decl.source_widget == nullptr) {
            continue;
        }
        for (const BatchCloseRule& rule : spec.closes) {
            if (decl.type != rule.message_type || decl.code != rule.code) {
                continue;
            }
            if (!rule.widget_name.empty() && decl.control != rule.widget_name) {
                continue;
            }
            const std::pair<const Widget*, std::string> key{decl.source_widget, decl.type};
            if (std::find(bound.begin(), bound.end(), key) != bound.end()) {
                continue;
            }
            bound.push_back(key);
            rt.close_widgets.push_back(decl.source_widget);
            const Widget* expected_widget = decl.source_widget;
            const std::string expected_code(decl.code);
            subscriptions_.push_back(messages_.subscribe(decl.control, decl.type,
                [this, index, expected_widget, expected_code](const UiMessage& message) {
                    if (message.source_widget != expected_widget
                        || message.code != expected_code) {
                        return;
                    }
                    close_batch_panel(index, "close_button");
                }));
            break;
        }
    }

    windows_.push_back(std::move(loaded));
    rt.window = raw;
    setup_batch_local_rules(index, *raw);
    log_batch_fix2_items(index);
    std::string close_pt = "none";
    if (!rt.close_widgets.empty()) {
        const LogicalRect r = rt.close_widgets.front()->hit_bounds();
        close_pt = std::to_string(r.x + r.width / 2) + ',' + std::to_string(r.y + r.height / 2);
    }
    std::cout << "BatchPanel open source=" << spec.source << " key=" << spec.key
              << " instance=" << static_cast<const void*>(rt.window)
              << " windows=" << windows_.size() << " loads=" << rt.load_count
              << " close_pt=" << close_pt << std::endl;
}

void MainPanelHost::close_batch_panel(std::size_t index, std::string_view reason) {
    const BatchPanelSpec& spec = batch_panel_specs()[index];
    BatchPanelRuntime& rt = batch_panels_[index];
    if (rt.window == nullptr) {
        return;
    }
    rt.window->set_root_visible(false);
    std::cout << "BatchPanel close source=" << spec.source << " key=" << spec.key
              << " reason=" << reason
              << " instance=" << static_cast<const void*>(rt.window)
              << " windows=" << windows_.size() << std::endl;
}


void MainPanelHost::setup_batch_local_rules(std::size_t index, ScpWindow& window) {
    const std::string_view key = batch_panel_specs()[index].key;
    BatchPanelRuntime& rt = batch_panels_[index];
    const std::weak_ptr<int> weak_alive(local_alive_token_);

    if (key == "task") {
        // Item 9: HoverImage + select_on_press local 7-button group, default current.
        const char* names[] = {"task_current", "task_gut", "task_daily",
            "task_home", "task_faction", "task_camp", "task_effort"};
        std::vector<Widget*> members;
        for (const char* name : names) {
            if (Widget* w = direct_named_child(window, "task_main", name)) {
                members.push_back(w);
            }
        }
        if (members.size() == 7) {
            rt.main_group = window.add_local_radio_group(members, 0,
                LocalRadioGroup::Style::HoverImage, false, true);
            if (rt.main_group != nullptr) {
                const std::string key_copy(key);
                rt.main_group->set_on_changed([weak_alive, key_copy](int selected) {
                    if (weak_alive.expired()) {
                        return;
                    }
                    std::cout << "BatchFix2State key=" << key_copy
                              << " selected=" << selected << std::endl;
                });
            }
        }
        return;
    }

    if (key == "dailytask") {
        // Item 10 (1.50.45): taskbg.a16 is 584x448 with A16 header (0,16) while
        // SCP root RECT is 300x300. Native draws root A16 at root_pos + header
        // (0,16) and child widgets at root_pos + RECT (verified by pixel-exact
        // template matches in reference jinri.png: close3 (540,87), cards
        // (37,122)/(213,122), giveup (77,339) relative to taskbg draw origin).
        // Our renderer draws root BMP at root bounds without header, so size
        // root to 584x448 and shift direct children once by -(0,16).
        Widget* root = window.widget_at(0);
        const Image* bg_image = root != nullptr ? root->image() : nullptr;
        LogicalPoint bg_off{0, 16};
        if (root != nullptr && root->node().property("BMP") != nullptr) {
            bg_off = a16_hotspot_offset(resources_,
                scp_unquote(*root->node().property("BMP")));
        }
        if (root != nullptr && bg_image != nullptr) {
            root->set_size(static_cast<std::int32_t>(bg_image->width),
                static_cast<std::int32_t>(bg_image->height));
            std::vector<Widget*> children;
            for (const ScpNode& child : root->node().children) {
                if (Widget* w = widget_for_node_ptr(window, &child)) {
                    children.push_back(w);
                }
            }
            const LogicalPoint delta{-bg_off.x, -bg_off.y};
            for (Widget* w : children) {
                w->translate(delta);
            }
        }
        dailytask_apply_local_cards(window);
        std::cout << "BatchFix4State key=dailytask root_w="
                  << (root != nullptr ? root->bounds().width : 0)
                  << " root_h=" << (root != nullptr ? root->bounds().height : 0)
                  << " close_rel_x=" << (window.find_widget("give_close") != nullptr && root != nullptr
                        ? window.find_widget("give_close")->bounds().x - root->bounds().x : -1)
                  << " close_rel_y=" << (window.find_widget("give_close") != nullptr && root != nullptr
                        ? window.find_widget("give_close")->bounds().y - root->bounds().y : -1)
                  << std::endl;
        return;
    }

    if (key == "mail") {
        mail_apply_local_pageinfo(window);
        Widget* pi = window.find_widget("mail_main_receive_pageinfo");
        Widget* ra = window.find_widget("mail_main_receive_receiveall");
        Widget* pu = window.find_widget("mail_main_receive_pageup");
        std::cout << "BatchFix4State key=mail pi_x=" << (pi != nullptr ? pi->bounds().x : -1)
                  << " pi_w=" << (pi != nullptr ? pi->bounds().width : 0)
                  << " pu_right=" << (pu != nullptr ? pu->bounds().x + pu->bounds().width : -1)
                  << " ra_x=" << (ra != nullptr ? ra->bounds().x : -1)
                  << std::endl;
        return;
    }

    if (key == "shop") {
        // Item 12 (1.50.45): native shop init 0x580290 calls OnSelectTab1
        // (0x57fd40) on ib_main_gold at 0x580637 -> default top3 index 0.
        // Switch helper 0x57fc90: top3 SetEnable(i != sel) (0x57fcb4), selected
        // tab2grp ShowWindow(1,1), previous group ShowWindow(0,1)
        // (0x57fceb/0x57fd0b). Native OnSelectTab1 side visibility
        // (0x57fd67..0x57fda5): bindYBbg only for tab1==2, rg_gold_silver/goldbg
        // for tab1!=2 (offsets mapped in shop init 0x580290..0x580490).
        rt.main_group = window.add_local_radio_group(
            {window.find_widget("ib_main_gold"),
                window.find_widget("ib_main_vip"),
                window.find_widget("ib_main_bindyb")},
            0, LocalRadioGroup::Style::DisableSelected, false, false);

        const char* tab2_parents[] = {
            "ib_main_tab2grp1", "ib_main_tab2grp2", "ib_main_tab2grp3"};
        for (const char* parent : tab2_parents) {
            std::vector<Widget*> members = direct_button_children(window, parent);
            rt.inner_groups.push_back(window.add_local_radio_group(members, 0,
                LocalRadioGroup::Style::DisableSelected, false, false));
        }

        rt.tab3_buttons = direct_button_children(window, "ib_main_tab3grp");
        std::sort(rt.tab3_buttons.begin(), rt.tab3_buttons.end(),
            [](const Widget* a, const Widget* b) {
                auto num = [](const Widget* w) {
                    const std::string n = w->name();
                    return std::atoi(n.c_str() + (n.rfind("tab3_", 0) == 0 ? 5 : 0));
                };
                return num(a) < num(b);
            });
        if (rt.tab3_buttons.size() == 12) {
            rt.tab3_group = window.add_local_radio_group(rt.tab3_buttons, 0,
                LocalRadioGroup::Style::DisableSelected, false, false);
            // Native init 0x5805b8 sets tab3_recent.apg on slot [+0x4e4] (12th
            // tab3 button tab3_12) and ShowWindow(1,1) at 0x5805ce; 0x57f810
            // loops all 12 buttons for SetEnable single-select.
            window.set_widget_skin(rt.tab3_buttons[11],
                "ui/ib/main3/tab3_recent.apg");
            rt.tab3_buttons[11]->set_visible(true);
        }

        // ib_main_whichpage is WINDOW TYPE=BUTTON: native FSButton default
        // +0x25c byte2 == 0 centers text (0x8d4bf9..0x8d4c0e; ctor +0x25c=0 at
        // 0x8d5046). Enable centered draw for its page text.
        if (Widget* wp = window.find_widget("ib_main_whichpage")) {
            wp->set_text_centered(true);
        }

        if (rt.main_group != nullptr) {
            rt.main_group->set_on_changed([this, index, weak_alive](int selected) {
                if (!weak_alive.expired()) {
                    ib_sync_tab1(index, selected);
                }
            });
        }
        for (std::size_t g = 0; g < rt.inner_groups.size(); ++g) {
            LocalRadioGroup* grp = rt.inner_groups[g];
            if (grp != nullptr) {
                grp->set_on_changed([this, index, g, weak_alive](int selected) {
                    if (weak_alive.expired()) {
                        return;
                    }
                    const int top = batch_panels_[index].main_group != nullptr
                        ? batch_panels_[index].main_group->selected_index() : 0;
                    ib_sync_tab2(index, top, selected);
                });
            }
        }
        // Native draws gold/silver strip A16 BMPs at widget_pos + header_off
        // ((15,0) for ib_main_gold800bg/silver800bg) while the radio TGA circles
        // draw at widget_pos without header (verified against shop.png: ref
        // circle draw (161,517), strip draw (176,514) under ref mapping +6,+9
        // from root-relative widget pos). Render draws BMP at widget bounds,
        // so translate the two strip widgets once by their own A16 header_off.
        // Checkbox bounds and text strings stay untouched; ib_sync_tab1 only
        // toggles visibility, keeping alignment across top-3 switches/reopen.
        const char* gold_strip_names[] = {
            "ib_main_goldbg_gold", "ib_main_goldbg_silver"};
        for (const char* sn : gold_strip_names) {
            Widget* sw = window.find_widget(sn);
            if (sw != nullptr) {
                if (const std::string* bmp = sw->node().property("BMP")) {
                    sw->translate(a16_hotspot_offset(resources_, scp_unquote(*bmp)));
                }
            }
        }
        apply_batch_local_defaults(index);
        return;
    }

    if (key == "starpalace") {
        // Item 2 (1.50.45): OnSwitchTab0 handler 0x675020 (push 0x6752dc) and
        // OnSwitchTab1 handler 0x675050 (push 0x675305) call switch 0x674c60;
        // InitChild 0x66ea00 binds wndTitle to +0x498, tab to +0x4b8, win to +0x4f8.
        // DisableSelected matches SetEnable(i!=sel) at 0x674d78 / 0x674da2.
        rt.main_group = window.add_local_radio_group_by_code("StarPalace",
            "OnSwitchTab0", 0, LocalRadioGroup::Style::DisableSelected);
        for (int i = 0; i < 4; ++i) {
            const std::string parent = "win_" + std::to_string(i);
            rt.inner_groups.push_back(window.add_local_radio_group_by_code(parent,
                "OnSwitchTab1", 0, LocalRadioGroup::Style::DisableSelected));
        }
        if (rt.main_group != nullptr) {
            rt.main_group->set_on_changed([this, index, weak_alive](int selected) {
                // OnSwitchTab0 0x675033 passes inner index 0 on outer tab switch.
                if (!weak_alive.expired()) {
                    palace_sync_tabs(index, selected, 0);
                }
            });
        }
        for (std::size_t i = 0; i < rt.inner_groups.size(); ++i) {
            LocalRadioGroup* inner = rt.inner_groups[i];
            if (inner != nullptr) {
                inner->set_on_changed([this, index, weak_alive](int selected) {
                    if (weak_alive.expired()) {
                        return;
                    }
                    palace_sync_tabs(index,
                        batch_panels_[index].palace_outer_index, selected);
                });
            }
        }
        apply_batch_local_defaults(index);
        return;
    }
    if (key == "magicstar") {
        // Item 7 (1.50.45): native tab buttons Tab0..3 are transparent hit zones
        // over the tab labels baked into native bg_1..4.a16 (decoded header strip
        // check: bg_1 highlights 祭天祈神, bg_2 魔星升阶, bg_3 魔星传承, bg_4
        // 重返天界). Tab member fields +0x4a8..+0x4b4 (bound via "Tab%d" loop at
        // 0x7603e1) are only referenced by ShowWindow slot +0x28 in OnTab1..4
        // (0x762ad0/0x762b70/0x762c10/0x762cb0) and zero skin-setter (0x8d3ef0)
        // calls exist in the module window. Native hides selected Tab button
        // (ShowWindow(0,1) on selected, 1,1 on others, e.g. 0x762b0f..0x762b48).
        // ctor 0x763e2b sets current page [+0x708]=1 and OnTab1 shows magicstar_1
        // (+0x498) and hides magicstar_2..4 (+0x49c..+0x4a4). Page-1 reset helper
        // 0x761310 hides noname (+0x52c) via ShowWindow(0,1) at 0x761388/0x761458.
        std::vector<Widget*> tabs = {
            window.find_widget("Tab0"), window.find_widget("Tab1"),
            window.find_widget("Tab2"), window.find_widget("Tab3")};
        rt.main_group = window.add_local_radio_group(tabs, 0,
            LocalRadioGroup::Style::HoverImage, false, false);
        if (rt.main_group != nullptr) {
            rt.main_group->set_on_changed([this, index, weak_alive](int selected) {
                if (!weak_alive.expired()) {
                    magicstar_sync_tab(index, selected);
                }
            });
        }

        // Native A16 draw origin = widget_pos + header(x_off,y_off). Compensate
        // each non-root widget once against magicstar_1's bg_1 offset so that
        // e.g. bg_oblation.a16 (header 18,270) renders over the altar as in
        // reference moxing.png instead of over header labels. Geometry applied
        // once at load; reopen only resets tab selection/visibility.
        LogicalPoint base_off{0, 0};
        if (Widget* ms1 = window.find_widget("magicstar_1")) {
            if (const std::string* bmp = ms1->node().property("BMP")) {
                base_off = a16_hotspot_offset(resources_, scp_unquote(*bmp));
            }
        }
        for (std::size_t i = 1; i < window.widgets().size(); ++i) {
            Widget* w = window.widget_at(i);
            if (w == nullptr) {
                continue;
            }
            LogicalPoint img_off{0, 0};
            if (const std::string* bmp = w->node().property("BMP")) {
                img_off = a16_hotspot_offset(resources_, scp_unquote(*bmp));
            }
            w->translate(LogicalPoint{img_off.x - base_off.x, img_off.y - base_off.y});
        }
        // Empty local preview uses bg_oblation's baked blue slots rather than
        // overlapping attribute/1..4 colored element tiles.
        for (int f = 1; f <= 4; ++f) {
            window.set_widget_subtree_visible("bg_frame_" + std::to_string(f), false);
        }
        apply_batch_local_defaults(index);
        return;
    }

    if (key == "xingpan") {
        // Item 6 (1.50.45): init 0x776890 maps bg_xingpan/bg_xingyuan/bg_xingtu/
        // bg_tujian to +0x4b8/+0x4bc/+0x4c0/+0x4c4 and btn_title_xingpan/xingyuan/
        // TJ to +0x4c8/+0x4cc/+0x4d0. Handlers 0x77bd60/70/80 push 1/2/3 into page
        // switch 0x77baa0 (SetEnable on the 3 tab buttons). Open handler 0x77d920
        // calls 0x77baa0(1) at 0x77d952 -> default page 1 星盘 shows both
        // bg_xingpan and bg_xingtu (0x77bca4 branch).
        rt.main_group = window.add_local_radio_group(
            {window.find_widget("btn_title_xingpan"),
                window.find_widget("btn_title_xingyuan"),
                window.find_widget("btn_title_TJ")},
            0, LocalRadioGroup::Style::DisableSelected, false, false);
        if (rt.main_group != nullptr) {
            rt.main_group->set_on_changed([this, index, weak_alive](int selected) {
                if (!weak_alive.expired()) {
                    xingpan_sync_page(index, selected);
                }
            });
        }

        // One-time A16 header offset compensation relative to root bg_mainBG
        // (formula draw = widget_pos + img_off verified pixel-exact against
        // reference xingpan.png template matches). Apply per-widget translate
        // from initial positions so parent moves never double-shift children.
        Widget* root = window.widget_at(0);
        LogicalPoint root_off{36, 0};
        if (root != nullptr && root->node().property("BMP") != nullptr) {
            root_off = a16_hotspot_offset(resources_, scp_unquote(*root->node().property("BMP")));
        }
        std::vector<std::pair<Widget*, LogicalPoint>> adjustments;
        std::function<void(const ScpNode&)> collect = [&](const ScpNode& node) {
            if (Widget* w = widget_for_node_ptr(window, &node)) {
                LogicalPoint img_off{0, 0};
                if (const std::string* bmp = node.property("BMP")) {
                    img_off = a16_hotspot_offset(resources_, scp_unquote(*bmp));
                }
                adjustments.emplace_back(w, LogicalPoint{
                    img_off.x - root_off.x, img_off.y - root_off.y});
            }
            for (const ScpNode& child : node.children) {
                collect(child);
            }
        };
        const char* group_roots[] = {
            "bg_xingpan", "bg_xingtu", "bg_xingyuan", "bg_tujian"};
        for (const char* name : group_roots) {
            if (const ScpNode* node = find_node_named_in_doc(window, name)) {
                collect(*node);
            }
        }
        for (const auto& [w, delta] : adjustments) {
            w->translate(delta);
        }
        // Root-level close and right 3 tab buttons are direct root children
        // outside bg_* subtrees. Their TGA/APG draw offset is (0,0), while
        // native draws root bg_mainBG.a16 at root_pos + root_off ((36,0)).
        // bg_* subtrees above already subtract root_off relative to root BMP
        // draw origin; apply the same -root_off translation once to these 4
        // root-level buttons (verified vs xingpan.png: root BMP draw (22,-5),
        // close draw (556,35) -> rel root BMP (534,40), tabs rel (534,70/158/246)).
        const char* root_level_buttons[] = {
            "btn_Close", "btn_title_xingpan", "btn_title_xingyuan", "btn_title_TJ"};
        for (const char* bn : root_level_buttons) {
            if (Widget* bw = window.find_widget(bn)) {
                bw->translate(LogicalPoint{-root_off.x, -root_off.y});
            }
        }
        // SCP literal "lucktxt*" placeholders are replaced by native business
        // values; leave empty in local preview instead of faking values.
        for (std::size_t i = 0; i < window.widgets().size(); ++i) {
            Widget* w = window.widget_at(i);
            if (w != nullptr && w->text().starts_with("lucktxt")) {
                w->set_text("");
            }
        }
        apply_batch_local_defaults(index);
        return;
    }

    if (key == "stargod") {
        // Item 4 (1.50.45): FSStarGodMain vtable 0x9f73ec, ctor 0x660ba0 sets
        // [+0x4a0]=6 and open reset 0x65c7d0 routes through page switch
        // 0x65ad90 jump table 0x65b1a0 where case 6/0 selects page key 0
        // (BtnTabUsed / TabPageUsed / MainUsedBG.a16). Right 5 buttons use
        // SetEnable slot +0x24 (DisableSelected) and SetBMP slot +0x138 on root
        // (MainUsedBG / MainListBG / MainPrayBG / stargodbg / generalgod mainbg).
        // Top adventure sub-tabs SetEnable 3 tabs (tab_task/tab_davids/
        // tab_achievement); tab_secrettask handler 0x6531f0 only toasts.
        std::vector<Widget*> right_tabs = {
            window.find_widget("BtnTabUsed"), window.find_widget("BtnTabList"),
            window.find_widget("BtnTabPray"), window.find_widget("BtnTabAdvent"),
            window.find_widget("BtnTabGeneral")};
        rt.main_group = window.add_local_radio_group(right_tabs, 0,
            LocalRadioGroup::Style::DisableSelected, false, false);
        if (rt.main_group != nullptr) {
            rt.main_group->set_on_changed([this, index, weak_alive](int selected) {
                if (!weak_alive.expired()) {
                    stargod_sync_right_page(index, selected);
                }
            });
        }
        std::vector<Widget*> top_tabs = {
            window.find_widget("tab_task"), window.find_widget("tab_davids"),
            window.find_widget("tab_achievement")};
        LocalRadioGroup* top_group = window.add_local_radio_group(top_tabs, 0,
            LocalRadioGroup::Style::DisableSelected, false, false);
        rt.inner_groups.push_back(top_group);
        if (top_group != nullptr) {
            top_group->set_on_changed([this, index, weak_alive](int selected) {
                if (!weak_alive.expired()) {
                    stargod_sync_top_tab(index, selected);
                }
            });
        }
        apply_batch_local_defaults(index);
        return;
    }

    if (key == "starmoon") {
        // Item 5 (1.50.45): FSStarMoonMain vtable 0xa062ec. OnTab0/1/2
        // (0x6ac270/80/90) push 0/1/2 into tab switch 0x6ac1b0. Open reset
        // 0x6ac2a0 pushes 0 at 0x6ac2af -> default page index 0 (page_0 =
        // main_page_0.a16 highlighting 星主附体, matching SCP tab_0 HIDE=1).
        // In 0x6ac1b0 selected tab button is ShowWindow(0,1) (hidden) and other
        // tab buttons ShowWindow(1,1); tab buttons have no BMP skin in SCP and
        // native calls zero SetBMP (+0x138) in InitChild (0x6aac20) - they are
        // transparent hit zones over labels baked in main_page_{n}.a16.
        // main_page_{0..2}.a16 are 600x456 with A16 header (20,12): keep page_k
        // at its SCP position and apply each child's (img_off - page_off) delta
        // once from initial positions; root-level btn_close and tab_0..2 get
        // the same -(20,12) offset so close3 and hit boxes align with baked art.
        std::vector<Widget*> tabs = {
            window.find_widget("tab_0"), window.find_widget("tab_1"),
            window.find_widget("tab_2")};
        rt.main_group = window.add_local_radio_group(tabs, 0,
            LocalRadioGroup::Style::HoverImage, false, false);
        if (rt.main_group != nullptr) {
            rt.main_group->set_on_changed([this, index, weak_alive](int selected) {
                if (!weak_alive.expired()) {
                    starmoon_sync_tab(index, selected);
                }
            });
        }

        const char* page_names[] = {"page_0", "page_1", "page_2"};
        for (const char* pname : page_names) {
            Widget* page_w = window.find_widget(pname);
            if (page_w == nullptr) {
                continue;
            }
            const Image* img = page_w->image();
            if (img != nullptr) {
                page_w->set_size(static_cast<std::int32_t>(img->width),
                    static_cast<std::int32_t>(img->height));
            }
            LogicalPoint base_off{20, 12};
            if (const std::string* bmp = page_w->node().property("BMP")) {
                base_off = a16_hotspot_offset(resources_, scp_unquote(*bmp));
            }
            std::vector<std::pair<Widget*, LogicalPoint>> deltas;
            std::function<void(const ScpNode&)> collect = [&](const ScpNode& node) {
                for (const ScpNode& child : node.children) {
                    if (Widget* w = widget_for_node_ptr(window, &child)) {
                        LogicalPoint img_off{0, 0};
                        if (const std::string* bmp = child.property("BMP")) {
                            img_off = a16_hotspot_offset(resources_, scp_unquote(*bmp));
                        }
                        deltas.emplace_back(w, LogicalPoint{
                            img_off.x - base_off.x, img_off.y - base_off.y});
                    }
                    collect(child);
                }
            };
            collect(page_w->node());
            for (const auto& [w, delta] : deltas) {
                w->translate(delta);
            }
            if (std::string_view(pname) == "page_0") {
                const char* root_top_names[] = {"btn_close", "tab_0", "tab_1", "tab_2"};
                for (const char* rn : root_top_names) {
                    Widget* rw = window.find_widget(rn);
                    if (rw != nullptr) {
                        rw->translate(LogicalPoint{-base_off.x, -base_off.y});
                    }
                }
            }
        }
        apply_batch_local_defaults(index);
        return;
    }

    if (key == "friend") {
        // Friend 1.50.45 FSFriend (vtable 0x9a8f04, ctor 0x4d99c0, InitChild
        // 0x4db830): native binds Friend_sub (+0x860) and Friend_blacklist
        // (+0x864). OnShowBlackList 0x4d3d20 does ShowWindow(slot +0x28)
        // Friend_blacklist(1,1) and Friend_sub(0,1); OnShowFriendList 0x4d3d50
        // does Friend_sub(1,1) and Friend_blacklist(0,1). Default open page is
        // Friend_sub (bg_friend.a16 highlights 好友 tab baked at top; SCP
        // Friend_blacklist HIDE=1), matching reference haoyou.png.
        std::vector<Widget*> tab_btns = {
            window.find_widget("Friend_sub_blacklist"),
            window.find_widget("Friend_blacklist_friend")};
        rt.main_group = window.add_local_radio_group(tab_btns, 1,
            LocalRadioGroup::Style::DisableSelected, false, true);
        if (rt.main_group != nullptr) {
            rt.main_group->set_on_changed([this, index, weak_alive](int selected) {
                if (!weak_alive.expired()) {
                    friend_sync_tab(index, selected);
                }
            });
        }

        // InitChild 0x4db830 sets each frdgrp%d direct Friend_Grp1..5 bar text
        // via SetText slot +0xd8 (0x4db99f): j=0..2 "%s%d"(haoyou-group label, j+1) at
        // 0x4db93f, j=3 stranger label (0x4db984), j=4 trust label (0x4db998); text color
        // set to 0xffffff via slot +0xf8 at 0x4db92e/0x4db933 (overrides SCP
        // TEXTCOLOR=0,0,0). Text offset fields +0x184=0xfffb(-5)/+0x186=0xfffd
        // (-3) at 0x4db912/0x4db91b with bar label center measured at x~115
        // relative Friend_sub in haoyou.png (bar x=10 -> 210px centered box).
        const char* bar_texts[] = {
            "\xE5\xA5\xBD\xE5\x8F\x8B\xE5\x88\x86\xE7\xBB\x84\x31", "\xE5\xA5\xBD\xE5\x8F\x8B\xE5\x88\x86\xE7\xBB\x84\x32", "\xE5\xA5\xBD\xE5\x8F\x8B\xE5\x88\x86\xE7\xBB\x84\x33", "\xE9\x99\x8C\xE7\x94\x9F\xE4\xBA\xBA", "\xE4\xBF\xA1\xE4\xBB\xBB\xE4\xBC\x99\xE4\xBC\xB4"};
        for (int g = 1; g <= 5; ++g) {
            Widget* grp = window.find_widget("frdgrp" + std::to_string(g));
            if (grp == nullptr) {
                continue;
            }
            if (const Image* gimg = grp->image()) {
                grp->set_size(static_cast<std::int32_t>(gimg->width),
                    static_cast<std::int32_t>(gimg->height));
            }
            for (const ScpNode& child : grp->node().children) {
                Widget* bw = widget_for_node_ptr(window, &child);
                if (bw == nullptr) {
                    continue;
                }
                const std::string nm = bw->name();
                if (nm.rfind("Friend_Grp", 0) != 0 || nm.size() != 11
                    || nm < "Friend_Grp1" || nm > "Friend_Grp5") {
                    continue;
                }
                const int idx = nm.back() - '1';
                bw->set_text(bar_texts[idx]);
                bw->set_text_color(RGB(255, 255, 255));
                bw->set_text_centered(true);
                bw->set_size(210, bw->bounds().height);
            }
        }
        // Top friend-count bar button (direct child Friend_frdnum of Friend_sub)
        // keeps SCP default text "好友数量(0/120)" (do not fake reference 5/180).
        if (Widget* sub_w = window.find_widget("Friend_sub")) {
            for (const ScpNode& child : sub_w->node().children) {
                Widget* w = widget_for_node_ptr(window, &child);
                if (w != nullptr && w->name() == "Friend_frdnum") {
                    w->set_text_color(RGB(255, 255, 255));
                    w->set_text_centered(true);
                    w->set_size(210, w->bounds().height);
                    // frdgrp1's bggrp1 top baked bar also lands at y=30 and
                    // paints after siblings (declared later in SCP); raise
                    // this bar button so its skin and text draw on top.
                    window.bring_widget_to_front(w);
                }
            }
        }

        // One-time native A16 header draw compensation from initial absolute
        // bounds: native draws each widget's A16 BMP at widget_pos + img_off
        // (bg_friend header (0,0), bggrp1..5 header (0,29)), whereas our
        // renderer draws at widget bounds. Translating each widget by its own
        // img_off places frdgrp_k bg at root+(0,29) while leaving child bar
        // buttons at exact native RECT positions (verified pixel-exact in
        // Python simulation against haoyou.png). Applied once in setup only.
        for (std::size_t i = 1; i < window.widgets().size(); ++i) {
            Widget* w = window.widget_at(i);
            if (w == nullptr) {
                continue;
            }
            if (const std::string* bmp = w->node().property("BMP")) {
                const LogicalPoint off = a16_hotspot_offset(resources_, scp_unquote(*bmp));
                if (off.x != 0 || off.y != 0) {
                    w->translate(off);
                }
            }
        }
        apply_batch_local_defaults(index);
        return;
    }

    if (key == "starlegend") {
        // Native FSStarLegend (vtable 0x9fadd4) InitChild 0x66a6f0 binds
        // WndPhase0..6 (+0x6ec..+0x704) and WndPhaseLine01..56 (+0x708..+0x71c).
        // Refresh 0x66a050 sets root SetBMP (slot +0x138, 0x66a107) to
        // "ui/stargod/LegendBG%d.a16" with star_id - 1, hides WndAnim when no
        // active effect (0x66a193), and for each phase i sets WndPhase{i}
        // RECT (slot +0xd0) to {posX[i], posY[i], 40, 40} from Legend.csv.
        // State 0 uses Phase40/x0.a16 (0x66a27d); state >= 2 uses Phase40/{i+1}.a16
        // (0x66a220). Line j is visible only when its phase state == 2
        // (0x66a4ea cmp byte ptr [ecx],2) with skin PhaseLine/{star_id-1}-{j}.a16
        // and SetRect {x,y,w,h} straight from the CSV line columns.
        // Server packets supply star_id and phase states (+0x498 via 0x66ab80);
        // offline static preview uses Legend.csv row 1 (star_id=1) and state-0
        // blue stars by default. Clicking a phase locally previews its native
        // state-2 orb + corresponding native PhaseLine skin without network.
        const auto layout_opt = load_legend_csv_first_row(resources_);
        if (!layout_opt.has_value()) {
            std::cout << "BatchLegendCsv ok=0" << std::endl;
            return;
        }
        const LegendCsvLayout layout = *layout_opt;
        Widget* root = window.widget_at(0);
        if (root == nullptr) {
            return;
        }
        window.set_widget_skin(root, "ui/stargod/LegendBG"
            + std::to_string(layout.star_id - 1) + ".a16");
        window.set_widget_subtree_visible("WndAnim", false);
        const LogicalRect rb = root->bounds();

        static const char* const line_names[6] = {
            "WndPhaseLine01", "WndPhaseLine12", "WndPhaseLine23",
            "WndPhaseLine34", "WndPhaseLine45", "WndPhaseLine56"};
        for (int j = 0; j < 6; ++j) {
            Widget* w = window.find_widget(line_names[j]);
            if (w == nullptr) {
                continue;
            }
            const int lx = layout.line[j][0];
            const int ly = layout.line[j][1];
            w->set_size(layout.line[j][2], layout.line[j][3]);
            w->translate(LogicalPoint{(rb.x + lx) - w->bounds().x,
                (rb.y + ly) - w->bounds().y});
            window.set_widget_skin(w, "ui/stargod/PhaseLine/"
                + std::to_string(layout.star_id - 1) + "-"
                + std::to_string(j) + ".a16");
            window.set_widget_mouse_passthrough(w, true);
            window.set_widget_subtree_visible(line_names[j], false);
        }

        for (int i = 0; i < 7; ++i) {
            Widget* w = window.find_widget("WndPhase" + std::to_string(i));
            if (w == nullptr) {
                continue;
            }
            const int px = layout.pos[i][0];
            const int py = layout.pos[i][1];
            w->set_size(40, 40);
            w->translate(LogicalPoint{(rb.x + px) - w->bounds().x,
                (rb.y + py) - w->bounds().y});
            window.set_widget_draw_hook(w,
                [](SoftwareRenderer& renderer, const Widget& widget) -> bool {
                    const Image* im = widget.image();
                    if (im == nullptr) {
                        return false;
                    }
                    const LogicalRect b = widget.bounds();
                    const int dx = b.x + (b.width - static_cast<std::int32_t>(im->width)) / 2;
                    const int dy = b.y + (b.height - static_cast<std::int32_t>(im->height)) / 2;
                    return renderer.draw(*im, dx, dy);
                });
            window.set_widget_drag_bubble(w, false);
            const Widget* expected_w = w;
            const std::string control_name("WndPhase" + std::to_string(i));
            subscriptions_.push_back(messages_.subscribe(control_name, "FSM_MOUSE_UP",
                [this, index, weak_alive, expected_w, i](const UiMessage& message) {
                    if (weak_alive.expired() || message.source_widget != expected_w
                        || message.code != "OnClickPhase") {
                        return;
                    }
                    batch_panels_[index].legend_preview_mask ^= (1 << i);
                    legend_sync_preview(index);
                }));
            const LogicalRect hb = w->hit_bounds();
            std::cout << "BatchLegendItem source=ui/stargod/Legend.scp label=legend_phase_"
                      << i << " cx=" << hb.x + hb.width / 2
                      << " cy=" << hb.y + hb.height / 2 << std::endl;
        }
        std::cout << "BatchLegendCsv ok=1 star=" << layout.star_id
                  << " root_x=" << rb.x << " root_y=" << rb.y << std::endl;
        rt.legend_preview_mask = 0;
        legend_sync_preview(index);
        return;
    }

}

void MainPanelHost::legend_sync_preview(std::size_t batch_index) {
    BatchPanelRuntime& rt = batch_panels_[batch_index];
    if (rt.window == nullptr) {
        return;
    }
    ScpWindow& window = *rt.window;
    static const char* const line_names[6] = {
        "WndPhaseLine01", "WndPhaseLine12", "WndPhaseLine23",
        "WndPhaseLine34", "WndPhaseLine45", "WndPhaseLine56"};
    for (int i = 0; i < 7; ++i) {
        Widget* w = window.find_widget("WndPhase" + std::to_string(i));
        if (w == nullptr) {
            continue;
        }
        const bool active = ((rt.legend_preview_mask >> i) & 1) != 0;
        window.set_widget_skin(w, active
            ? ("ui/stargod/Phase40/" + std::to_string(i + 1) + ".a16")
            : std::string("ui/stargod/Phase40/x0.a16"));
    }
    // Local active preview maps to native state==2 line visibility (0x66a4ea).
    for (int j = 0; j < 6; ++j) {
        const bool line_on = j < 6 && (((rt.legend_preview_mask >> j) & 1) != 0);
        window.set_widget_subtree_visible(line_names[j], line_on);
    }
    std::cout << "BatchLegendState key=starlegend star=1 mask="
              << rt.legend_preview_mask << std::endl;
}

void MainPanelHost::apply_batch_local_defaults(std::size_t index) {
    BatchPanelRuntime& rt = batch_panels_[index];
    const std::string_view key = batch_panel_specs()[index].key;
    if (rt.window == nullptr) {
        return;
    }
    if (key == "task") {
        if (rt.main_group != nullptr) {
            rt.main_group->select(0, false);
        }
    } else if (key == "shop") {
        rt.cached_tab2 = {0, 0, 0};
        if (rt.main_group != nullptr) {
            rt.main_group->select(0, false);
        }
        ib_sync_tab1(index, 0);
    } else if (key == "starpalace") {
        palace_sync_tabs(index, 0, 0);
    } else if (key == "magicstar") {
        if (rt.main_group != nullptr) {
            rt.main_group->select(0, false);
        }
        magicstar_sync_tab(index, 0);
    } else if (key == "xingpan") {
        if (rt.main_group != nullptr) {
            rt.main_group->select(0, false);
        }
        xingpan_sync_page(index, 0);
    } else if (key == "stargod") {
        stargod_sync_top_tab(index, 0);
        stargod_sync_right_page(index, 0);
    } else if (key == "starmoon") {
        starmoon_sync_tab(index, 0);
    } else if (key == "friend") {
        for (int g = 1; g <= 5; ++g) {
            rt.window->set_widget_subtree_visible("frdgrp" + std::to_string(g), g == 1);
        }
        rt.window->set_widget_subtree_visible("Friend_DefBottomBar", true);
        rt.window->set_widget_subtree_visible("Friend_TrustBottomBar", false);
        friend_sync_tab(index, 1);
    } else if (key == "starlegend") {
        rt.legend_preview_mask = 0;
        legend_sync_preview(index);
    }
}

void MainPanelHost::palace_sync_tabs(std::size_t batch_index, int outer, int inner) {
    BatchPanelRuntime& rt = batch_panels_[batch_index];
    if (rt.window == nullptr || outer < 0 || outer > 3 || rt.main_group == nullptr) {
        return;
    }
    if (rt.syncing) {
        return;
    }
    BoolFlagGuard guard(rt.syncing);
    rt.palace_outer_index = outer;
    rt.palace_inner_index = inner;
    ScpWindow& window = *rt.window;

    rt.main_group->select(outer, false);

    // Native switch loop 0x674d56..0x674dc3 (1.50.45):
    //   wndTitle_i ShowWindow(i==outer) (0x674d67),
    //   tab_i SetEnable(i!=outer) (0x674d78 via DisableSelected group),
    //   win_i ShowWindow(i==outer) (0x674d83),
    //   inner tab_{i}_{j} SetEnable(j!=inner) and win_{i}_{j}
    //   ShowWindow(j==inner) (0x674da2 / 0x674db5).
    for (int i = 0; i < 4; ++i) {
        if (Widget* title = window.find_widget("wndTitle" + std::to_string(i))) {
            title->set_visible(i == outer);
        }
        window.set_widget_subtree_visible("win_" + std::to_string(i), i == outer);
        LocalRadioGroup* inner_grp = i < static_cast<int>(rt.inner_groups.size())
            ? rt.inner_groups[i] : nullptr;
        const int inner_size = inner_grp != nullptr ? inner_grp->size() : 0;
        if (inner_grp != nullptr && inner >= 0 && inner < inner_size) {
            inner_grp->select(inner, false);
        }
        for (int j = 0; j < inner_size; ++j) {
            window.set_widget_subtree_visible("win_" + std::to_string(i)
                + "_" + std::to_string(j), j == inner);
        }
    }
    const Widget* t0 = window.find_widget("wndTitle0");
    std::cout << "BatchFix2State key=starpalace outer=" << outer
              << " inner=" << inner
              << " title0_vis=" << (t0 != nullptr && t0->visible() ? 1 : 0)
              << " title1_vis=" << (window.find_widget("wndTitle1") != nullptr
                  && window.find_widget("wndTitle1")->visible() ? 1 : 0)
              << std::endl;
}

void MainPanelHost::ib_refresh_tab3_widgets(std::size_t batch_index, int top_group,
    int tab2_index, Widget* selected_tab2) {
    BatchPanelRuntime& rt = batch_panels_[batch_index];
    if (rt.window == nullptr || rt.tab3_buttons.empty()) {
        return;
    }
    ScpWindow& window = *rt.window;
    // Native 0x57f8f0 (0x57fa27..0x57fb04): USERPARAM "tab3" (';' list) -> format
    // "ui/ib/main3/%s.apg" (0x9cbba8) -> skin setter 0x8d3ef0 -> ShowWindow(1,1),
    // unused slots ShowWindow(0,1) (0x57faeb). Then 0x57f810 SetEnable(i != sel3).
    std::vector<std::string> tokens = selected_tab2 != nullptr
        ? split_semicolon_list(user_param_value(*selected_tab2, "tab3"))
        : std::vector<std::string>{};
    const std::size_t manageable = rt.tab3_buttons.size() >= 1
        ? std::min<std::size_t>(rt.tab3_buttons.size() - 1, 11) : 0;
    std::size_t shown = 0;
    for (std::size_t j = 0; j < manageable; ++j) {
        Widget* btn = rt.tab3_buttons[j];
        if (btn == nullptr) {
            continue;
        }
        if (j < tokens.size()) {
            window.set_widget_skin(btn,
                "ui/ib/main3/" + tokens[j] + ".apg");
            btn->set_visible(true);
            ++shown;
        } else {
            btn->set_visible(false);
        }
    }
    if (rt.tab3_buttons.size() == 12 && rt.tab3_buttons[11] != nullptr) {
        window.set_widget_skin(rt.tab3_buttons[11],
            "ui/ib/main3/tab3_recent.apg");
        rt.tab3_buttons[11]->set_visible(true);
    }
    if (rt.tab3_group != nullptr) {
        rt.tab3_group->select(0, false);
    }
    std::cout << "BatchFix2State key=shop tab1=" << top_group
              << " tab2=" << tab2_index << " tab3_shown=" << shown << std::endl;
}

void MainPanelHost::ib_sync_tab1(std::size_t batch_index, int tab1_index) {
    BatchPanelRuntime& rt = batch_panels_[batch_index];
    if (rt.window == nullptr || tab1_index < 0 || tab1_index > 2) {
        return;
    }
    if (rt.syncing) {
        return;
    }
    BoolFlagGuard guard(rt.syncing);
    ScpWindow& window = *rt.window;
    if (rt.main_group != nullptr) {
        rt.main_group->select(tab1_index, false);
    }
    for (int g = 0; g < 3; ++g) {
        window.set_widget_subtree_visible("ib_main_tab2grp" + std::to_string(g + 1),
            g == tab1_index);
    }
    // Native OnSelectTab1 0x57fd67..0x57fda5 side visibility (offsets mapped in
    // shop init 0x580290: +0x600 bindYBbg, +0x604 rg_gold_silver, +0x163c goldbg,
    // +0x1640 CLS:MyMoney:szSilverYB).
    window.set_widget_subtree_visible("ib_main_bindYBbg", tab1_index == 2);
    window.set_widget_subtree_visible("ib_main_rg_gold_silver", tab1_index != 2);
    window.set_widget_subtree_visible("ib_main_goldbg", tab1_index != 2);
    window.set_widget_subtree_visible("CLS:MyMoney:szSilverYB", tab1_index != 2);

    LocalRadioGroup* t2g = tab1_index < static_cast<int>(rt.inner_groups.size())
        ? rt.inner_groups[tab1_index] : nullptr;
    int tab2_index = rt.cached_tab2[tab1_index];
    if (t2g == nullptr || tab2_index < 0 || tab2_index >= t2g->size()) {
        tab2_index = 0;
    }
    if (t2g != nullptr) {
        t2g->select(tab2_index, false);
        ib_refresh_tab3_widgets(batch_index, tab1_index, tab2_index,
            t2g->member(tab2_index));
    }
}

void MainPanelHost::ib_sync_tab2(std::size_t batch_index, int top_group, int tab2_index) {
    BatchPanelRuntime& rt = batch_panels_[batch_index];
    if (rt.window == nullptr || top_group < 0 || top_group > 2
        || top_group >= static_cast<int>(rt.inner_groups.size())
        || rt.inner_groups[top_group] == nullptr) {
        return;
    }
    LocalRadioGroup* t2g = rt.inner_groups[top_group];
    if (tab2_index < 0 || tab2_index >= t2g->size() || rt.syncing) {
        return;
    }
    BoolFlagGuard guard(rt.syncing);
    rt.cached_tab2[top_group] = tab2_index;
    t2g->select(tab2_index, false);
    ib_refresh_tab3_widgets(batch_index, top_group, tab2_index,
        t2g->member(tab2_index));
}

void MainPanelHost::magicstar_sync_tab(std::size_t batch_index, int tab_index) {
    BatchPanelRuntime& rt = batch_panels_[batch_index];
    if (rt.window == nullptr || tab_index < 0 || tab_index > 3 || rt.syncing) {
        return;
    }
    BoolFlagGuard guard(rt.syncing);
    ScpWindow& window = *rt.window;
    if (rt.main_group != nullptr) {
        rt.main_group->select(tab_index, false);
    }
    // Native OnTab1..OnTab4 ShowWindow semantics: selected Tab button hidden
    // (revealing highlighted baked label in bg_{n}.a16), others shown; selected
    // magicstar_{n} page shown with its child title_{n}.
    for (int i = 0; i < 4; ++i) {
        window.set_widget_subtree_visible("Tab" + std::to_string(i), i != tab_index);
        window.set_widget_subtree_visible("magicstar_" + std::to_string(i + 1),
            i == tab_index);
    }
    window.set_widget_subtree_visible("noname", false);
    std::cout << "BatchFix3State key=magicstar tab=" << tab_index
              << " page_vis=" << tab_index + 1 << std::endl;
}

void MainPanelHost::xingpan_sync_page(std::size_t batch_index, int page_index) {
    BatchPanelRuntime& rt = batch_panels_[batch_index];
    if (rt.window == nullptr || page_index < 0 || page_index > 2 || rt.syncing) {
        return;
    }
    BoolFlagGuard guard(rt.syncing);
    ScpWindow& window = *rt.window;
    if (rt.main_group != nullptr) {
        rt.main_group->select(page_index, false);
    }
    // Native page switch 0x77baa0 (1.50.45): page 1 branch 0x77bca4 shows
    // bg_xingpan + bg_xingtu; page 2 branch 0x77bbfa shows bg_xingyuan + bg_xingtu;
    // page 3 branch 0x77baf8 shows bg_tujian only. Offset mapping verified in
    // init 0x776890.
    window.set_widget_subtree_visible("bg_xingpan", page_index == 0);
    window.set_widget_subtree_visible("bg_xingtu", page_index != 2);
    window.set_widget_subtree_visible("bg_xingyuan", page_index == 1);
    window.set_widget_subtree_visible("bg_tujian", page_index == 2);
    window.set_widget_subtree_visible("bg_XYBB", false);
    window.set_widget_subtree_visible("bg_XYCN", false);
    std::cout << "BatchFix3State key=xingpan page=" << (page_index + 1)
              << " bg_pan=" << (page_index == 0 ? 1 : 0)
              << " bg_tu=" << (page_index != 2 ? 1 : 0) << std::endl;
}

void MainPanelHost::dailytask_apply_local_cards(ScpWindow& window) {
    // Native InitChild 0x5d2b00 hides card title/dec/item via ShowWindow(0,1)
    // (slot +0x28 at 0x5d2cb7/0x5d2cc3/0x5d2ccf) and succeed_icon_%d at 0x5d2d30.
    // Native card state/skin handler 0x5d27a0 picks cardup.a16 for state 0 at
    // 0x5d284b/0x5d288e (SetBMP slot +0x138); succeed.a16 at 0x5d287c is only
    // for state 3 (completed). Keep close3 skin on give_close: in native
    // (zero "give_close" string refs in Game.exe) close3 32x24 sits at (540,87)
    // relative to taskbg and cleanly covers its baked cyan X (jinri.png).
    for (int i = 1; i <= 3; ++i) {
        const std::string suffix = std::to_string(i);
        if (Widget* card = window.find_widget("task_card" + suffix)) {
            window.set_widget_skin(card, "ui/task/dailytask/cardup.a16");
        }
        for (const char* part : {"_title", "_dec", "_item"}) {
            window.set_widget_subtree_visible("task_card" + suffix + part, false);
        }
        window.set_widget_subtree_visible("succeed_icon_" + suffix, false);
    }
    // Native weekly counter format "%d/21" (0x5d27e9); static local preview
    // shows 0/21 without filling business task data.
    if (Widget* wc = window.find_widget("week_count")) {
        char buf[16]{};
        std::snprintf(buf, sizeof(buf), "%d/21", 0);
        wc->set_text(buf);
        // Native STATIC without TEXTCOLOR uses widget member +0x150 RGB565
        // initialized to 0 (black) by base ctor 0x8b8a60 at 0x8b8a84/0x8b8b07
        // (read by GetTextColor 0x9209c4 -> 0x8b4550). Keep position/0/21 text.
        wc->set_text_color(RGB(0, 0, 0));
    }
}

void MainPanelHost::mail_apply_local_pageinfo(ScpWindow& window) {
    // Native mail page handlers OnListPageup 0x5323b0 / OnListPagedown 0x532450
    // write member +0x498 (bound at 0x5322af via pageinfo lookup 0x53229e)
    // through slot +0xd4 format helper 0x8b4e30 with format "%d / %d"
    // (string VA 0x99f0d4). Slot +0xd4 does not change RECT or alignment, and
    // SCP pageinfo RECT=59,288,160,16 overlaps receiveall. Native text format
    // "%d / %d" with local preview pages 1 / 1 is centered in the gap between
    // pageup and receiveall (left of 全收 button), without mail data.
    Widget* pageup = window.find_widget("mail_main_receive_pageup");
    Widget* receiveall = window.find_widget("mail_main_receive_receiveall");
    Widget* pageinfo = window.find_widget("mail_main_receive_pageinfo");
    if (pageup == nullptr || receiveall == nullptr || pageinfo == nullptr) {
        return;
    }
    const LogicalRect ub = pageup->bounds();
    const LogicalRect rb = receiveall->bounds();
    const int left = ub.x + ub.width;
    const int right = rb.x;
    if (right > left) {
        window.set_widget_bounds("mail_main_receive_pageinfo",
            {left, rb.y, right - left, 16});
    }
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%d / %d", 1, 1);
    pageinfo->set_text(buf);
    pageinfo->set_text_centered(true);
}

void MainPanelHost::stargod_sync_right_page(std::size_t batch_index, int right_index) {
    BatchPanelRuntime& rt = batch_panels_[batch_index];
    if (rt.window == nullptr || right_index < 0 || right_index > 4) {
        return;
    }
    {
        BoolFlagGuard guard(rt.syncing);
        if (rt.main_group != nullptr) {
            rt.main_group->select(right_index, false);
        }
    }
    ScpWindow& window = *rt.window;
    // Native page key edi in 0x65ad90 for right 0..4 is 0,1,2,3,5 (BtnTabPray
    // also covers key 4 for general-god pray). Root SetBMP paths from jump
    // table 0x65b1a0 cases and OnSelectTabUsed 0x65b229 / OnSelectTabPray
    // 0x65b485 / case 3 0x65af87 / case 5 0x65b036 / case 1 helper 0x654cb0.
    const char* root_bgs[] = {
        "ui/stargod/MainUsedBG.a16", "ui/stargod/MainListBG.a16",
        "ui/stargod/MainPrayBG.a16",
        "ui/stargod/stargodadventure/stargodbg.a16",
        "ui/stargod/generalgod/mainbg.a16"};
    const char* page_names[] = {
        "TabPageUsed", "TabPageList", "TabPagePray", "adventure_main",
        "TabPageGeneral"};
    if (Widget* root = window.widget_at(0)) {
        window.set_widget_skin(root, root_bgs[right_index]);
    }
    for (int i = 0; i < 5; ++i) {
        window.set_widget_subtree_visible(page_names[i], i == right_index);
    }
    if (right_index == 2) {
        // OnSelectTabPray 0x65b4dc..0x65b55c: star sub-page shown, general
        // sub-page hidden; BtnSubTabStar SetEnable(0) (+0x1014), BtnSubTabGeneral
        // SetEnable(1) (+0x1010).
        window.set_widget_subtree_visible("TabPagePray_star", true);
        window.set_widget_subtree_visible("TabPagePray_general", false);
        if (Widget* star_b = window.find_widget("BtnSubTabStar")) {
            star_b->set_enabled(false);
        }
        if (Widget* gen_b = window.find_widget("BtnSubTabGeneral")) {
            gen_b->set_enabled(true);
        }
    }
    if (right_index == 3) {
        // switch_65ad90 case 3 (0x65afdc..0x65b020) enters adventure on default
        // top sub-tab task (tab_task SetEnable(0), advent_task_win ShowWindow(1)).
        stargod_sync_top_tab(batch_index, 0);
    }
    std::cout << "BatchFix5State key=stargod right=" << right_index << std::endl;
}

void MainPanelHost::stargod_sync_top_tab(std::size_t batch_index, int top_index) {
    BatchPanelRuntime& rt = batch_panels_[batch_index];
    if (rt.window == nullptr || top_index < 0 || top_index > 2) {
        return;
    }
    LocalRadioGroup* top_group = rt.inner_groups.empty() ? nullptr : rt.inner_groups[0];
    {
        BoolFlagGuard guard(rt.syncing);
        if (top_group != nullptr) {
            top_group->select(top_index, false);
        }
    }
    ScpWindow& window = *rt.window;
    // OnAdventSwitchTask 0x654910 / Davids 0x6549a0 / Achievement 0x6544a0:
    // advent_task_win (+0xda0), advent_details_win (+0xda4), advent_achievement_win
    // (+0xf3c) ShowWindow (+0x28) only one visible; tab_task (+0xda8), tab_davids
    // (+0xdac), tab_achievement (+0xfbc) SetEnable (+0x24) selected 0 others 1.
    const char* pages[] = {"advent_task_win", "advent_details_win", "advent_achievement_win"};
    for (int i = 0; i < 3; ++i) {
        window.set_widget_subtree_visible(pages[i], i == top_index);
    }
    std::cout << "BatchFix5State key=stargod_top top=" << top_index << std::endl;
}

void MainPanelHost::starmoon_sync_tab(std::size_t batch_index, int tab_index) {
    BatchPanelRuntime& rt = batch_panels_[batch_index];
    if (rt.window == nullptr || tab_index < 0 || tab_index > 2 || rt.syncing) {
        return;
    }
    BoolFlagGuard guard(rt.syncing);
    ScpWindow& window = *rt.window;
    if (rt.main_group != nullptr) {
        rt.main_group->select(tab_index, false);
    }
    for (int i = 0; i < 3; ++i) {
        window.set_widget_subtree_visible("tab_" + std::to_string(i), i != tab_index);
        window.set_widget_subtree_visible("page_" + std::to_string(i), i == tab_index);
    }
    std::cout << "BatchFix5State key=starmoon tab=" << tab_index << std::endl;
}

void MainPanelHost::friend_sync_tab(std::size_t batch_index, int tab_index) {
    BatchPanelRuntime& rt = batch_panels_[batch_index];
    if (rt.window == nullptr || tab_index < 0 || tab_index > 1 || rt.syncing) {
        return;
    }
    BoolFlagGuard guard(rt.syncing);
    if (rt.main_group != nullptr) {
        rt.main_group->select(tab_index, false);
    }
    // tab_index 0 = 屏蔽 blacklist page, 1 = 好友 friend list page. Matches
    // native OnShowBlackList 0x4d3d20 / OnShowFriendList 0x4d3d50 ShowWindow
    // on Friend_blacklist (+0x864) and Friend_sub (+0x860); group expansion
    // inside Friend_sub is preserved across top-tab switches.
    rt.window->set_widget_subtree_visible("Friend_blacklist", tab_index == 0);
    rt.window->set_widget_subtree_visible("Friend_sub", tab_index == 1);
    std::cout << "BatchFix6State key=friend tab=" << tab_index << std::endl;
}

void MainPanelHost::log_batch_fix2_items(std::size_t index) const {
    const BatchPanelRuntime& rt = batch_panels_[index];
    if (rt.window == nullptr) {
        return;
    }
    ScpWindow& window = *rt.window;
    const std::string_view key = batch_panel_specs()[index].key;
    const std::string source(batch_panel_specs()[index].source);
    const auto emit_item = [&](std::string_view label, const Widget* w) {
        if (w == nullptr) {
            return;
        }
        const LogicalRect b = w->hit_bounds();
        std::cout << "BatchFix2Item source=" << source << " key=" << key
                  << " label=" << label << " widget=" << w->name()
                  << " cx=" << (b.x + b.width / 2)
                  << " cy=" << (b.y + b.height / 2)
                  << " x=" << b.x << " y=" << b.y
                  << " w=" << b.width << " h=" << b.height
                  << " vis=" << (w->visible() ? 1 : 0) << '\n';
    };

    if (key == "starpalace") {
        for (int i = 0; i < 4; ++i) {
            emit_item("palace_outer_" + std::to_string(i),
                window.find_widget("tab_" + std::to_string(i)));
        }
        for (int i = 0; i < 4; ++i) {
            const int inner_size = i < static_cast<int>(rt.inner_groups.size())
                && rt.inner_groups[i] != nullptr ? rt.inner_groups[i]->size() : 0;
            for (int j = 0; j < inner_size; ++j) {
                if (LocalRadioGroup* g = rt.inner_groups[i]) {
                    emit_item("palace_inner_" + std::to_string(i) + "_" + std::to_string(j),
                        g->member(j));
                }
            }
        }
    } else if (key == "task" && rt.main_group != nullptr) {
        for (int i = 0; i < rt.main_group->size(); ++i) {
            emit_item("task_tab_" + std::to_string(i), rt.main_group->member(i));
        }

    } else if (key == "shop") {
        emit_item("shop_top_0", window.find_widget("ib_main_gold"));
        emit_item("shop_top_1", window.find_widget("ib_main_vip"));
        emit_item("shop_top_2", window.find_widget("ib_main_bindyb"));
        for (std::size_t g = 0; g < rt.inner_groups.size(); ++g) {
            LocalRadioGroup* grp = rt.inner_groups[g];
            if (grp == nullptr) {
                continue;
            }
            for (int i = 0; i < grp->size(); ++i) {
                emit_item("shop_tab2_" + std::to_string(g) + "_" + std::to_string(i),
                    grp->member(i));
            }
        }
        for (std::size_t i = 0; i < rt.tab3_buttons.size(); ++i) {
            emit_item("shop_tab3_" + std::to_string(i), rt.tab3_buttons[i]);
        }
        emit_item("shop_whichpage", window.find_widget("ib_main_whichpage"));

    }
    if (key == "magicstar" || key == "xingpan") {
        const auto emit_f3 = [&](std::string_view label, const Widget* w) {
            if (w == nullptr) {
                return;
            }
            const LogicalRect b = w->hit_bounds();
            std::cout << "BatchFix3Item source=" << source << " key=" << key
                      << " label=" << label << " cx=" << (b.x + b.width / 2)
                      << " cy=" << (b.y + b.height / 2)
                      << " vis=" << (w->visible() ? 1 : 0) << std::endl;
        };
        if (key == "magicstar") {
            for (int i = 0; i < 4; ++i) {
                emit_f3("magicstar_tab_" + std::to_string(i),
                    window.find_widget("Tab" + std::to_string(i)));
            }
        } else {
            emit_f3("xingpan_tab_0", window.find_widget("btn_title_xingpan"));
            emit_f3("xingpan_tab_1", window.find_widget("btn_title_xingyuan"));
            emit_f3("xingpan_tab_2", window.find_widget("btn_title_TJ"));
        }
    }
    if (key == "dailytask" || key == "mail") {
        const auto emit_f4 = [&](std::string_view label, const Widget* w) {
            if (w == nullptr) {
                return;
            }
            const LogicalRect b = w->hit_bounds();
            std::cout << "BatchFix4Item source=" << source << " key=" << key
                      << " label=" << label << " cx=" << (b.x + b.width / 2)
                      << " cy=" << (b.y + b.height / 2)
                      << " vis=" << (w->visible() ? 1 : 0) << std::endl;
        };
        if (key == "dailytask") {
            emit_f4("dailytask_close", window.find_widget("give_close"));
            for (int i = 1; i <= 3; ++i) {
                emit_f4("dailytask_card_" + std::to_string(i - 1),
                    window.find_widget("task_card" + std::to_string(i)));
            }
        } else {
            emit_f4("mail_close", window.find_widget("mail_main_receive_close"));
            emit_f4("mail_receiveall", window.find_widget("mail_main_receive_receiveall"));
            emit_f4("mail_pageup", window.find_widget("mail_main_receive_pageup"));
        }
    }
    if (key == "stargod" || key == "starmoon") {
        const auto emit_f5 = [&](std::string_view label, const Widget* w) {
            if (w == nullptr) {
                return;
            }
            const LogicalRect b = w->hit_bounds();
            std::cout << "BatchFix5Item source=" << source << " key=" << key
                      << " label=" << label << " cx=" << (b.x + b.width / 2)
                      << " cy=" << (b.y + b.height / 2)
                      << " vis=" << (w->visible() ? 1 : 0) << std::endl;
        };
        if (key == "stargod") {
            const char* rnames[] = {"BtnTabUsed", "BtnTabList", "BtnTabPray",
                "BtnTabAdvent", "BtnTabGeneral"};
            for (int i = 0; i < 5; ++i) {
                emit_f5("stargod_right_" + std::to_string(i), window.find_widget(rnames[i]));
            }
            const char* tnames[] = {"tab_task", "tab_davids", "tab_achievement"};
            for (int i = 0; i < 3; ++i) {
                emit_f5("stargod_top_" + std::to_string(i), window.find_widget(tnames[i]));
            }
            emit_f5("stargod_close", window.find_widget("BtnClose"));
        } else {
            for (int i = 0; i < 3; ++i) {
                emit_f5("starmoon_tab_" + std::to_string(i), window.find_widget("tab_" + std::to_string(i)));
            }
            emit_f5("starmoon_close", window.find_widget("btn_close"));
        }
    }
    if (key == "friend") {
        const auto emit_f6 = [&](std::string_view label, const Widget* w) {
            if (w == nullptr) {
                return;
            }
            const LogicalRect b = w->hit_bounds();
            std::cout << "BatchFix6Item source=" << source << " key=" << key
                      << " label=" << label << " cx=" << (b.x + b.width / 2)
                      << " cy=" << (b.y + b.height / 2)
                      << " vis=" << (w->visible() ? 1 : 0) << std::endl;
        };
        emit_f6("friend_close", window.find_widget("Friend_sub_close"));
        emit_f6("friend_tab_bl", window.find_widget("Friend_sub_blacklist"));
        emit_f6("friend_tab_fr", window.find_widget("Friend_blacklist_friend"));
    }
}

void MainPanelHost::toggle_panel(std::string_view panel, std::string_view source) {
    ScpWindow* owner = nullptr;
    Widget* target = nullptr;
    for (const auto& window : windows_) {
        if (Widget* widget = window->find_widget(panel)) {
            owner = window.get();
            target = widget;
            break;
        }
    }
    const bool was_visible = target != nullptr && target->visible();
    if (target == nullptr) {
        if (source.empty()) {
            std::cerr << "SCP panel target missing: " << panel << '\n';
            return;
        }
        try {
            auto window = source == "emote.csv"
                ? load_emote_frame() : loader_(source);
            if (window == nullptr) {
                return;
            }
            owner = window.get();
            windows_.push_back(std::move(window));
            target = owner->find_widget(panel);
        } catch (const std::exception& error) {
            std::cerr << "SCP load failed file=" << source << ": " << error.what() << '\n';
            return;
        }
    }
    if (target == nullptr) {
        std::cerr << "SCP panel target missing: file=" << source
                  << " control=" << panel << '\n';
        return;
    }
    if (!was_visible) {
        // Popups open above HUD/toolbar and above previously opened popups:
        // put the owning ScpWindow at the end of windows_ (painted last and
        // hit tested first in handle_scp_event's reverse order).
        const auto found = std::find_if(windows_.begin(), windows_.end(),
            [&](const std::unique_ptr<ScpWindow>& w) { return w.get() == owner; });
        if (found != windows_.end() && found + 1 != windows_.end()) {
            std::rotate(found, found + 1, windows_.end());
        }
    }
    owner->set_widget_subtree_visible(panel, !was_visible);
}

void MainPanelHost::close_panel(std::string_view panel) {
    for (const auto& window : windows_) {
        if (window->find_widget(panel) != nullptr) {
            window->set_widget_subtree_visible(panel, false);
            return;
        }
    }
}

void MainPanelHost::toggle_shortcut(std::string_view panel, std::string_view source,
    std::string_view show_arrow, std::string_view hide_arrow) {
    toggle_panel(panel, source);
    synchronize_arrows(panel, show_arrow, hide_arrow);
}

void MainPanelHost::synchronize_arrows(std::string_view panel,
    std::string_view show_arrow, std::string_view hide_arrow) {
    bool visible = false;
    for (const auto& window : windows_) {
        if (const Widget* target = window->find_widget(panel)) {
            visible = target->visible();
            break;
        }
    }
    for (const auto& window : windows_) {
        if (window->find_widget(show_arrow)) {
            window->set_widget_subtree_visible(show_arrow, !visible);
        }
        if (window->find_widget(hide_arrow)) {
            window->set_widget_subtree_visible(hide_arrow, visible);
        }
    }
}

std::unique_ptr<ScpWindow> MainPanelHost::load_emote_frame() {
    const EmoteConfig emote = load_emote_config(resources_);
    ScpDocument document;
    document.source_file = "emote.csv";
    ScpNode root;
    root.kind = "WINDOW";
    root.type = "WIN";
    root.source_file = document.source_file;
    // FSFaceWnd applies this additional native 800-wide-client offset to the
    // CSV's base RECT (0x46C5A0). This is a configuration-driven frame, not an
    // invented SCP and not an IMGLIST implementation: no emote items are made.
    root.properties = {
        {"NAME", "\"chat_face\""},
        {"RECT", std::to_string(emote.frame.x + 160) + ','
            + std::to_string(emote.frame.y + 120) + ','
            + std::to_string(emote.frame.width) + ','
            + std::to_string(emote.frame.height)},
        {"HIDE", "1"},
        {"BMP", '"' + emote.background + '"'},
        {"NATIVE_LIST_RECT", std::to_string(emote.list.x) + ','
            + std::to_string(emote.list.y) + ',' + std::to_string(emote.list.width)
            + ',' + std::to_string(emote.list.height)},
        {"NATIVE_ITEM_SIZE", std::to_string(emote.item_width) + ','
            + std::to_string(emote.item_height)},
        {"NATIVE_FRAME_MS", std::to_string(emote.frame_ms)},
    };
    document.windows.push_back(std::move(root));
    return std::make_unique<ScpWindow>(std::move(document), resources_, messages_);
}

} // namespace dhsh
