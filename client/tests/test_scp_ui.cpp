#include <cmath>
#include "app/App.h"
#include "chat/ChatModel.h"
#include "formats/Apg.h"
#include "input/MapInput.h"
#include "platform/MainChatBar.h"
#include "platform/MainPanelHost.h"
#include "platform/MainToolbarHost.h"
#include "platform/ScpChatWindow.h"
#include "render/SoftwareRenderer.h"
#include "resource/NzDecoder.h"
#include "resource/PakResourceProvider.h"
#include "resource/ResourceProvider.h"
#include "script/ScpParser.h"
#include "ui/ComboBox.h"
#include "ui/CheckBox.h"
#include "ui/ListView.h"
#include "ui/ListViewEx.h"
#include "ui/RadioGroup.h"
#include "ui/RichText.h"
#include "ui/RateBar.h"
#include "ui/ScrollControl.h"
#include "ui/Spin.h"
#include "ui/TreeView.h"
#include "ui/TxtList.h"
#include "ui/MessageBus.h"
#include "ui/RichEdit.h"
#include "ui/ScpWindow.h"
#include "ui/Widget.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <fstream>
#include <functional>
#include <imm.h>
#include <iostream>
#include <memory>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace {

void check(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

std::vector<std::byte> bytes(std::string_view text) {
    std::vector<std::byte> result;
    result.reserve(text.size());
    for (const char value : text) {
        result.push_back(static_cast<std::byte>(static_cast<unsigned char>(value)));
    }
    return result;
}

class FakeResources final : public dhsh::ResourceProvider {
public:
    std::vector<std::byte> bytes(std::string_view logical_path) override {
        reads.emplace_back(logical_path);
        return {std::byte{1}};
    }

    bool exists(std::string_view) const override {
        return true;
    }

    std::vector<std::string> reads;
};

std::string resource_key(std::string_view path) {
    std::string result;
    for (const char value : path) {
        const unsigned char byte = static_cast<unsigned char>(value);
        result.push_back(value == '\\' ? '/'
            : static_cast<char>(std::tolower(byte)));
    }
    return result;
}

class MapResources final : public dhsh::ResourceProvider {
public:
    void add(std::string_view path, std::string_view text) {
        files[resource_key(path)] = ::bytes(text);
    }

    std::vector<std::byte> bytes(std::string_view logical_path) override {
        reads.emplace_back(logical_path);
        const auto found = files.find(resource_key(logical_path));
        if (found == files.end()) {
            throw std::runtime_error("missing test resource: " + std::string(logical_path));
        }
        return found->second;
    }

    bool exists(std::string_view logical_path) const override {
        return files.contains(resource_key(logical_path));
    }

    std::unordered_map<std::string, std::vector<std::byte>> files;
    std::vector<std::string> reads;
};

template <typename Callback>
void expect_throw(Callback&& callback, const std::string& message) {
    try {
        callback();
    } catch (const std::exception&) {
        return;
    }
    throw std::runtime_error(message);
}

dhsh::WindowEvent mouse_event(dhsh::WindowEvent::Type type, dhsh::LogicalPoint point) {
    dhsh::WindowEvent event;
    event.type = type;
    event.logical_position = point;
    return event;
}

dhsh::WindowEvent key_event(std::uintptr_t key) {
    dhsh::WindowEvent event;
    event.type = dhsh::WindowEvent::Type::key_down;
    event.key = key;
    return event;
}

dhsh::WindowEvent text_event(std::string text) {
    dhsh::WindowEvent event;
    event.type = dhsh::WindowEvent::Type::text_input;
    event.text = std::move(text);
    return event;
}

dhsh::WindowEvent ime_event(dhsh::WindowEvent::Type type, std::string text = {}) {
    dhsh::WindowEvent event;
    event.type = type;
    event.text = std::move(text);
    return event;
}

dhsh::WindowEvent wheel_event(dhsh::LogicalPoint point, std::int32_t delta) {
    dhsh::WindowEvent event;
    event.type = dhsh::WindowEvent::Type::mouse_wheel;
    event.logical_position = point;
    event.wheel_delta = delta;
    return event;
}

std::string gbk_text(std::initializer_list<unsigned int> bytes) {
    std::string out;
    for (const unsigned int byte : bytes) {
        out.push_back(static_cast<char>(byte));
    }
    return out;
}

// Faithful copy of the real UI/main/chatmain.scp declarations (GB18030 on
// disk) that Task 7 targets. Coordinates, message names and channel labels
// are verbatim; the switch-button strip is trimmed to the all/current/team/
// world/system filter buttons exercised here (the real file declares 15).
// bar_visible drops HIDE=1 from chatmain_barwnd so event routing can be
// exercised on an otherwise offscreen subtree. The bottom bar
// (chatmain_allbtn) is declared after the message list so its buttons stay
// clickable: the real file declares it earlier, which leaves the bar inside
// the LISTVIEWEX RECT's z-order shadow.
std::string chatmain_source(bool bar_visible) {
    std::string source = R"SCP(WINDOW TYPE=WIN
	NAME = "chatmain"
	TRANSPIC = "0"
	RECT = 0,0,640,480

	WINDOW TYPE = WIN
		NAME = "chatmain_barwnd"
		RECT = 1600,1200,360,480
		BMP = "ui/bar/chatmain/chatinputbg.a16"
)SCP";
    if (!bar_visible) {
        source += "\t\tHIDE = \"1\"\n";
    }
    source += R"SCP(
		WINDOW TYPE = COMBOBOX
			NAME = "chatmain_txtlstchanel"
			RECT = -48,0,32,30
			TEXTCOLOR = 255,255,0

			FIXEDPART TYPE = EDIT
				NAME = "chatmain_editchanel"
				RECT = 71,4,32,30
				TEXTCOLOR = 255,255,255
			END
			FIXEDPART TYPE=BUTTON
				NAME = "chatmain_btnchanel"
				RECT = 68,2,32,30
				BMPPATH = "ui/bar/Btnchannel"
			END
			FIXEDPART TYPE = TXTLIST
				NAME = "chatmain_txtlst_channel"
				RECT = 67,-90,40,0
				BMP = "ui/bar/channel.a16"
				CLIENTRECT = 4,2,26,100
				AUTOSCROLL = 1
				MOVEHIGHLIGHT = "1"
				SHOWTYPE = 12
				TEXTCOLOR = 255,255,255
)SCP";
    const std::string channels[] = {
        gbk_text({0xB5, 0xB1, 0xC7, 0xB0}), // 当前
        gbk_text({0xB6, 0xD3, 0xCE, 0xE9}), // 队伍
        gbk_text({0xB0, 0xEF, 0xC5, 0xC9}), // 帮派
        gbk_text({0xCB, 0xBD, 0xC1, 0xC4}), // 私聊
        gbk_text({0xCA, 0xC0, 0xBD, 0xE7}), // 世界
        gbk_text({0xBE, 0xBA, 0xBC, 0xBC}), // 竞技
        "G M",
        gbk_text({0xCD, 0xAC, 0xB3, 0xC7}), // 同城
        gbk_text({0xBE, 0xBA, 0xBC, 0xBC}), // 竞技 (duplicate, kept verbatim)
        gbk_text({0xB5, 0xD8, 0xCD, 0xBC}), // 地图
    };
    for (const std::string& channel : channels) {
        source += "\t\t\t\tADDTEXT = \"" + channel + "\"\n";
    }
    source += R"SCP(
				FIXEDPART TYPE=SCROLL
					RECT = 110,120,20,20
					FIXEDPART TYPE=BUTTON
						RECT = 30,0,64,30
					END
					FIXEDPART TYPE=BUTTON
						RECT = 30,40,64,30
					END
					FIXEDPART TYPE=TWOSTBTN
						RECT = 0,0,20,40
					END
					CLIENTRECT = 0,0,0,100
					VALUERGN = 0, 6
					PAGESIZE = 1
					VALUE = 0
				END
				FIXEDPART TYPE=SCROLL
					FIXEDPART TYPE=BUTTON
					END
					FIXEDPART TYPE=BUTTON
					END
					FIXEDPART TYPE=TWOSTBTN
					END
				END
			END
			MESSAGE FSM_COMBOBOX_SELECTED -1 CODE "OnChannelSel"
		END

		WINDOW TYPE = RICHEDIT
			NAME = "chatmain_input_mes"
			RECT = 56,4,300,16
			TEXTCOLOR = 0,0,0
			MESSAGE FSM_KEY_DOWN -1 CODE "OnChatInput"
		END
	END

	WINDOW TYPE=WIN
		NAME = "chatmain_switchbtn"
		RECT = 3,3,637,20

		WINDOW TYPE=BUTTON
			NAME = "chatmain_switchbtn_com"
			RECT = 0,0,24,18
			BMPPATH = "ui/chat/Btncom"
			MESSAGE FSM_BTN_MSG 1 CODE "OnSetViewChannelAll"
		END
		WINDOW TYPE=BUTTON
			NAME = "chatmain_switchbtn_cur"
			RECT = 19,0,24,18
			BMPPATH = "ui/chat/Btncurrent"
			MESSAGE FSM_BTN_MSG 1 CODE "OnSetViewChannelMap"
		END
		WINDOW TYPE=BUTTON
			NAME = "chatmain_switchbtn_team"
			RECT = 38,0,24,18
			BMPPATH = "ui/chat/Btnteam"
			MESSAGE FSM_BTN_MSG 1 CODE "OnSetViewChannelTeam"
		END
		WINDOW TYPE=BUTTON
			NAME = "chatmain_switchbtn_world"
			RECT = 95,0,24,18
			BMPPATH = "ui/chat/Btnworld"
			MESSAGE FSM_BTN_MSG 1 CODE "OnSetViewChannelWorld"
		END
		WINDOW TYPE=BUTTON
			NAME = "chatmain_switchbtn_system"
			RECT = 133,0,24,18
			BMPPATH = "ui/chat/Btnsystem"
			MESSAGE FSM_BTN_MSG 1 CODE "OnSetViewChannelSystem"
		END
	END

	WINDOW TYPE = LISTVIEWEX
		NAME = "chatmain_txtlst_msg"
		RECT = 3,30,640,480
		CLIENTRECT = 0,0,640,480
		TEXTCOLOR = 255,255,0
		SELHLTYPE = 0
		MESSAGE FSM_MOUSE_DOWN 2 CODE "OnTxtListButtonDown"
		FIXEDPART TYPE=SCROLL
			RECT = 110,120,20,20
			FIXEDPART TYPE=BUTTON
				RECT = 30,0,64,30
			END
			FIXEDPART TYPE=BUTTON
				RECT = 30,40,64,30
			END
			FIXEDPART TYPE=TWOSTBTN
				RECT = 0,0,20,40
			END
			CLIENTRECT = 0,0,0,100
			VALUERGN = 10, 100
			PAGESIZE = 10
			VALUE = 15
		END
		TRANSMSG = "1"
		DRAWTXTTYPE = 2
	END

	WINDOW TYPE=WIN
		NAME = "chatmain_allbtn"
		RECT = 0,480,640,20

		WINDOW TYPE=BUTTON
			NAME = "chatmain_switch"
			RECT = 0,0,24,18
			BMPPATH = "ui/chat/switch"
			MESSAGE FSM_BTN_MSG 1 CODE "OnSwitchButtonDown"
		END
		WINDOW TYPE=BUTTON
			NAME = "chatmain_stop"
			RECT = 23,0,24,18
			BMPPATH = "ui/chat/stop"
			MESSAGE FSM_BTN_MSG 1 CODE "OnAutoRollBtnDown"
		END
		WINDOW TYPE=BUTTON
			NAME = "chatmain_stop2"
			RECT = 23,0,24,18
			BMPPATH = "ui/chat/stop2"
			HIDE = "1"
			MESSAGE FSM_BTN_MSG 1 CODE "OnAutoRollBtnDown"
		END
		WINDOW TYPE=BUTTON
			NAME = "chatmain_screen"
			RECT = 90,0,24,18
			BMPPATH = "ui/chat/screen"
			TIPS = "shield"
			MESSAGE FSM_MOUSE_UP 1 CODE "OnShieldMsg"
			MESSAGE FSM_MOUSE_UP 2 CODE "OnShowShieldLst"
		END
		WINDOW TYPE=BUTTON
			NAME = "chat_btntop"
			RECT = 113,0,16,16
			BMPPATH = "ui/chat/PageBtn/top"
			MESSAGE FSM_BTN_MSG 1 CODE "OnSetViewUpAll"
		END
		WINDOW TYPE=BUTTON
			NAME = "chat_btnup"
			RECT = 133,0,16,16
			BMPPATH = "ui/chat/PageBtn/up"
			MESSAGE FSM_BTN_MSG 1 CODE "OnSetViewUpOne"
		END
		WINDOW TYPE=BUTTON
			NAME = "chat_btndown"
			RECT = 153,0,16,16
			BMPPATH = "ui/chat/PageBtn/down"
			MESSAGE FSM_BTN_MSG 1 CODE "OnSetViewDownOne"
		END
		WINDOW TYPE=BUTTON
			NAME = "chat_btnbottom"
			RECT = 173,0,16,16
			BMPPATH = "ui/chat/PageBtn/bottom"
			MESSAGE FSM_BTN_MSG 1 CODE "OnSetViewDownAll"
		END
	END
END
)SCP";
    return source;
}

dhsh::ScpWindow make_chatmain_window(bool bar_visible, dhsh::ResourceProvider& resources,
    dhsh::MessageBus& bus) {
    return dhsh::ScpWindow(
        dhsh::ScpParser::parse(bytes(chatmain_source(bar_visible)), "chatmain.scp"),
        resources, bus,
        [](std::string_view, std::span<const std::byte>) {
            dhsh::Image image;
            image.width = image.height = 1;
            image.rgba = {std::byte{0xff}, std::byte{0}, std::byte{0}, std::byte{0xff}};
            return image;
        });
}

// Faithful copy of the UI/main/bar.scp input row declarations (GB18030 on
// disk) that the App actually resolves: the provider mounts 800config.pak
// before config.pak, so ui/main/bar.scp is the 800x600-anchored variant
// (barwnd RECT 0,582,800,600 -- the visible input row is the 582..600 strip;
// children with negative y are popups/buttons that open above it). This
// matches the original 1.50.35 runtime at 800x600: the typed text sits in
// the bottom strip (.rea/original_main_typed_20261125.png) and the channel
// menu opens above the bar (.rea/original_main_channels_20261125.png).
// Coordinates, message names and the ADDTEXT channel labels are verbatim,
// including the bar's own item order (当前/队伍/帮派/私聊/世界/G M/同城/
// 竞技/地图 -- the bar list has no leading 竞技 unlike chatmain).
std::string bar_source() {
    std::string source = R"SCP(WINDOW TYPE=WIN
	NAME = "barwnd"
	RECT = 0,582,800,600
	BMP = "ui/bar/inputbg.a16"

	WINDOW TYPE = COMBOBOX
		NAME = "bar_txtlstchanel"
		RECT = -48,80,32,30
		TEXTCOLOR = 255,255,0

		FIXEDPART TYPE = EDIT
			NAME = "bar_editchanel"
			RECT = 71,-77,32,30
			TEXTCOLOR = 255,255,255
		END
		FIXEDPART TYPE=BUTTON
			NAME = "bar_btnchanel"
			RECT = 68,-78,32,30
			BMPPATH = "ui/bar/Btnchannel"
		END
		FIXEDPART TYPE = TXTLIST
			NAME = "bar_txtlst_channel"
			RECT = 67,-220,40,0
			BMP = "ui/bar/channel.a16"
			CLIENTRECT = 4,2,26,140
			AUTOSCROLL = 1
			MOVEHIGHLIGHT = "1"
			SHOWTYPE = 12
			TEXTCOLOR = 255,255,255
)SCP";
    const std::string channels[] = {
        gbk_text({0xB5, 0xB1, 0xC7, 0xB0}), // 当前
        gbk_text({0xB6, 0xD3, 0xCE, 0xE9}), // 队伍
        gbk_text({0xB0, 0xEF, 0xC5, 0xC9}), // 帮派
        gbk_text({0xCB, 0xBD, 0xC1, 0xC4}), // 私聊
        gbk_text({0xCA, 0xC0, 0xBD, 0xE7}), // 世界
        "G M",
        gbk_text({0xCD, 0xAC, 0xB3, 0xC7}), // 同城
        gbk_text({0xBE, 0xBA, 0xBC, 0xBC}), // 竞技
        gbk_text({0xB5, 0xD8, 0xCD, 0xBC}), // 地图
    };
    for (const std::string& channel : channels) {
        source += "\t\t\tADDTEXT = \"" + channel + "\"\n";
    }
    source += R"SCP(
			FIXEDPART TYPE=SCROLL
				RECT = 110,120,20,20
				FIXEDPART TYPE=BUTTON
					RECT = 30,0,64,30
				END
				FIXEDPART TYPE=BUTTON
					RECT = 30,40,64,30
				END
				FIXEDPART TYPE=TWOSTBTN
					RECT = 0,0,20,40
				END
				CLIENTRECT = 0,0,0,100
				VALUERGN = 0, 6
				PAGESIZE = 1
				VALUE = 0
			END
			FIXEDPART TYPE=SCROLL
				FIXEDPART TYPE=BUTTON
				END
				FIXEDPART TYPE=BUTTON
				END
				FIXEDPART TYPE=TWOSTBTN
				END
			END
		END
		MESSAGE FSM_COMBOBOX_SELECTED -1 CODE "OnChannelSel"
	END

	WINDOW TYPE = RICHEDIT
		NAME = "input_mes"
		RECT = 56,4,300,16
		TEXTCOLOR = 0,0,0
		MESSAGE FSM_KEY_DOWN -1 CODE "OnChatInput"
	END
END
)SCP";
    return source;
}

dhsh::ScpWindow make_bar_window(dhsh::ResourceProvider& resources,
    dhsh::MessageBus& bus) {
    return dhsh::ScpWindow(
        dhsh::ScpParser::parse(bytes(bar_source()), "bar.scp"),
        resources, bus,
        [](std::string_view, std::span<const std::byte>) {
            dhsh::Image image;
            image.width = image.height = 1;
            image.rgba = {std::byte{0xff}, std::byte{0}, std::byte{0}, std::byte{0xff}};
            return image;
        });
}

bool has_message(const std::vector<dhsh::UiMessage>& messages, std::string_view control,
    std::string_view type, int value, std::string_view code) {
    for (const dhsh::UiMessage& message : messages) {
        if (message.control == control && message.type == type && message.value == value
            && message.code == code) {
            return true;
        }
    }
    return false;
}

dhsh::ScpDocument sample_document() {
    std::string source = R"SCP(// main interface fixture
# include "config/ui/main/child.scp"
#ifdef WINWIDTH800
WINDOW TYPE = WIN
 NAME = "main"
 RECT = 10,20,300,200
 BMP = "ui/main/panel.a16"
 WINDOW TYPE = BUTTON
  NAME = "ok"
  RECT = 5,6,32,18
  BMPPATH = "ui/main/ok"
  TEXT = "OK"
  MESSAGE FSM_BTN_MSG 1 CODE "OnConfirm"
 END
 WINDOW TYPE = STATIC
  NAME = "caption"
  RECT = 5,30,100,16
  TEXT = "state//keep"
 END
 FIXEDPART TYPE = EDIT
  NAME = "input"
  RECT = 5,50,120,18
  TEXT = "abc"
 END
 WINDOW TYPE = CAROUSEL
  NAME = "mystery"
  RECT = 150,50,20,20
 END
END
#else
WINDOW TYPE = WIN
 NAME = "wrong_branch"
END
#endif
)SCP";
    const std::string chinese = "TEXT = \"\xd6\xd0\xce\xc4\"\n";
    const std::size_t insertion = source.find(" WINDOW TYPE = STATIC");
    source.insert(insertion, chinese);
    return dhsh::ScpParser::parse(bytes(source), "sample.scp");
}

void test_parser_tree_encoding_and_conditionals() {
    const dhsh::ScpDocument document = sample_document();
    check(document.encoding == "gb18030", "SCP fixture did not use GB18030 decoding");
    check(document.includes == std::vector<std::string>{"config/ui/main/child.scp"},
        "include was not preserved");
    check(document.windows.size() == 1, "conditional compilation left multiple roots");
    const dhsh::ScpNode& root = document.windows.front();
    check(root.type == "WIN" && root.property("NAME") != nullptr
            && *root.property("NAME") == "\"main\"",
        "root window properties differ");
    check(root.children.size() == 4, "supported and unsupported children were not retained");
    check(root.children[0].type == "BUTTON" && root.children[1].type == "STATIC"
            && root.children[2].type == "EDIT" && root.children[3].type == "CAROUSEL",
        "SCP child tree differs");
    check(root.children[1].property("TEXT") != nullptr
            && *root.children[1].property("TEXT") == "\"state//keep\"",
        "comment stripping changed quoted text");
    check(root.property("TEXT") != nullptr
            && dhsh::scp_unquote(*root.property("TEXT")) == "中文",
        "GB18030 text was not converted to UTF-8");
}

void test_widgets_resources_render_and_coordinates() {
    FakeResources resources;
    dhsh::MessageBus bus;
    auto decoder = [](std::string_view path, std::span<const std::byte>) {
        dhsh::Image image;
        image.width = 2;
        image.height = 2;
        const bool button = path.find("default.tga") != std::string_view::npos;
        const std::byte red = button ? std::byte{0} : std::byte{0xff};
        const std::byte green = button ? std::byte{0xff} : std::byte{0};
        image.rgba = {red, green, std::byte{0}, std::byte{0xff},
            red, green, std::byte{0}, std::byte{0xff},
            red, green, std::byte{0}, std::byte{0xff},
            red, green, std::byte{0}, std::byte{0xff}};
        return image;
    };
    dhsh::ScpWindow window(sample_document(), resources, bus, decoder);
    const dhsh::Widget* root = window.find_widget("main");
    const dhsh::Widget* button = window.find_widget("ok");
    const dhsh::Widget* edit = window.find_widget("input");
    const dhsh::Widget* unknown = window.find_widget("mystery");
    check(root != nullptr && button != nullptr && edit != nullptr && unknown != nullptr,
        "SCP window did not create every widget node");
    check(root->bounds() == dhsh::LogicalRect{10, 20, 300, 200},
        "root RECT was not interpreted as x,y,width,height");
    check(button->bounds() == dhsh::LogicalRect{15, 26, 32, 18},
        "button coordinates are not relative to its parent");
    check(button->image() != nullptr && root->image() != nullptr,
        "BMP/BMPPATH resources were not loaded");
    check(resources.reads == std::vector<std::string>{
              "ui/main/panel.a16", "ui/main/ok/default.tga",
              "ui/main/ok/mouseon2.tga", "ui/main/ok/mouseon.tga",
              "ui/main/ok/pressed.tga", "ui/main/ok/disable.tga"},
        "widget normal/notify/hover/pressed/disabled resource paths differ");
    check(!unknown->supported(), "unknown control silently became supported");
    bool unsupported_found = false;
    for (const std::string& diagnostic : window.diagnostics()) {
        if (diagnostic.find("Unsupported") != std::string::npos
            && diagnostic.find("sample.scp") != std::string::npos
            && diagnostic.find("mystery") != std::string::npos
            && diagnostic.find("CAROUSEL") != std::string::npos) {
            unsupported_found = true;
        }
    }
    check(unsupported_found, "unknown control diagnostic lacks file, name, or type");

    dhsh::SoftwareRenderer renderer(400, 300);
    check(window.render(renderer), "visible SCP images did not draw");
    const std::size_t panel_pixel = (20U * 400U + 10U) * 4U;
    const std::size_t button_pixel = (26U * 400U + 15U) * 4U;
    check(renderer.target().rgba[panel_pixel] == std::byte{0xff}
            && renderer.target().rgba[panel_pixel + 1] == std::byte{0},
        "root BMP was not rendered at its logical coordinates");
    check(renderer.target().rgba[button_pixel] == std::byte{0}
            && renderer.target().rgba[button_pixel + 1] == std::byte{0xff},
        "button image was not rendered above its parent");
}

void test_message_dispatch_and_input_isolation() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(sample_document(), resources, bus,
        [](std::string_view, std::span<const std::byte>) {
            dhsh::Image image;
            image.width = image.height = 1;
            image.rgba = {std::byte{0xff}, std::byte{0}, std::byte{0}, std::byte{0xff}};
            return image;
        });
    int calls = 0;
    bus.subscribe("ok", "FSM_BTN_MSG", [&](const dhsh::UiMessage& message) {
        ++calls;
        check(message.code == "OnConfirm", "message code=" + message.code);
        check(message.value == 1, "message value=" + std::to_string(message.value));
        check(message.control == "ok", "message control=" + message.control);
        check(message.source_file == "sample.scp", "message file=" + message.source_file);
    });
    using Type = dhsh::WindowEvent::Type;
    check(window.handle_event(mouse_event(Type::left_button_down, {16, 27})),
        "button down was not consumed by UI");
    check(window.handle_event(mouse_event(Type::left_button_up, {16, 27})),
        "button up was not consumed by UI");
    check(calls == 1, "button click did not dispatch exactly one message");
    bus.dispatch(dhsh::UiMessage{"other", "FSM_BTN_MSG", 1, "OnConfirm", "sample.scp"});
    bus.dispatch(dhsh::UiMessage{"ok", "FSM_EDIT_MSG", 1, "OnConfirm", "sample.scp"});
    check(calls == 1, "message registration was not keyed by control and message type");
    check(!bus.dispatch(dhsh::UiMessage{"missing", "FSM_BTN_MSG", 1, "OnMissing", "sample.scp"})
            && calls == 1,
        "missing control unexpectedly invoked a handler");
    check(!bus.diagnostics().empty()
            && bus.diagnostics().back().find("Unsupported") != std::string::npos
            && bus.diagnostics().back().find("sample.scp") != std::string::npos
            && bus.diagnostics().back().find("missing") != std::string::npos,
        "unknown API diagnostic lacks Unsupported, file, or control");

    dhsh::MapInput map_input(window.input_regions());
    const dhsh::MapInputView view{100.0, 50.0, 1.0};
    map_input.handle_event(mouse_event(Type::left_button_down, {16, 27}), view);
    check(!map_input.handle_event(mouse_event(Type::left_button_up, {16, 27}), view),
        "UI click penetrated into map navigation");
    map_input.handle_event(mouse_event(Type::left_button_down, {350, 250}), view);
    check(!map_input.handle_event(mouse_event(Type::left_button_up, {16, 27}), view),
        "map press released over UI penetrated into navigation");
    map_input.handle_event(mouse_event(Type::left_button_down, {350, 250}), view);
    const auto target = map_input.handle_event(
        mouse_event(Type::left_button_up, {350, 250}), view);
    check(target == std::optional<dhsh::MapPoint>{{450, 300}},
        "non-UI map click was incorrectly blocked");
}

void test_duplicate_visible_button_layout_is_unsupported() {
    const std::string source = R"SCP(#include "config/ui/main/layout.lua"
WINDOW TYPE = WIN
 NAME = "shortcuts"
 RECT = 473,167,304,28
 WINDOW TYPE = BUTTON
  NAME = "first"
  RECT = 0,0,32,24
  BMPPATH = "ui/main/first"
 END
 WINDOW TYPE = button
  NAME = "second"
  RECT = 0,0,32,24
  BMPPATH = "ui/main/second"
 END
END
)SCP";
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(dhsh::ScpParser::parse(bytes(source), "layout.scp"),
        resources, bus, [](std::string_view, std::span<const std::byte>) {
            dhsh::Image image;
            image.width = image.height = 1;
            image.rgba = {std::byte{0xff}, std::byte{0}, std::byte{0}, std::byte{0xff}};
            return image;
        });
    const dhsh::Widget* first = window.find_widget("first");
    const dhsh::Widget* second = window.find_widget("second");
    check(first != nullptr && second != nullptr, "unresolved buttons were not retained");
    check(!first->supported() && !second->supported(),
        "overlapping visible buttons were presented as resolved static layout");
    check(window.input_regions().empty(),
        "unresolved shortcut container or buttons intercept map input");
    dhsh::SoftwareRenderer renderer(800, 600);
    check(!window.render(renderer), "unresolved shortcut buttons were drawn");
    check(!window.handle_event(mouse_event(
              dhsh::WindowEvent::Type::left_button_down, {480, 175})),
        "unresolved shortcut button accepted a click");
    bool first_diagnostic = false;
    bool second_diagnostic = false;
    for (const std::string& diagnostic : window.diagnostics()) {
        first_diagnostic = first_diagnostic || (diagnostic.find("Unsupported") != std::string::npos
            && diagnostic.find("layout.scp") != std::string::npos
            && diagnostic.find("first") != std::string::npos);
        second_diagnostic = second_diagnostic || (diagnostic.find("Unsupported") != std::string::npos
            && diagnostic.find("layout.scp") != std::string::npos
            && diagnostic.find("second") != std::string::npos);
    }
    check(first_diagnostic && second_diagnostic,
        "unresolved layout diagnostics do not identify both file and controls");
}

void test_parser_input_depth_and_node_budgets() {
    dhsh::ScpParseOptions options;
    options.max_input_bytes = 4;
    expect_throw([&] { dhsh::ScpParser::parse(bytes("12345"), "budget.scp", options); },
        "oversized SCP input was accepted");
    options = {};
    options.max_depth = 2;
    const std::string deep = "WINDOW TYPE=WIN\nWINDOW TYPE=WIN\nWINDOW TYPE=WIN\nEND\nEND\nEND\n";
    expect_throw([&] { dhsh::ScpParser::parse(bytes(deep), "deep.scp", options); },
        "SCP depth budget was not enforced");
    options = {};
    options.max_nodes = 1;
    expect_throw([&] {
        dhsh::ScpParser::parse(bytes("WINDOW TYPE=WIN\nEND\nWINDOW TYPE=WIN\nEND\n"),
            "nodes.scp", options);
    }, "SCP node budget was not enforced");
}

void test_safe_include_expansion() {
    MapResources resources;
    resources.add("ui/main/root.scp", "#include \"config/ui/main/child.scp\"\n"
        "WINDOW TYPE=WIN\nNAME=\"root\"\nEND\n");
    resources.add("ui/main/child.scp",
        "WINDOW TYPE=STATIC\nNAME=\"included\"\nEND\n");
    const dhsh::ScpDocument document = dhsh::ScpParser::load(
        resources, "ui/main/root.scp");
    check(document.windows.size() == 2, "SCP include was not expanded");
    check(document.windows[1].source_file == "ui/main/child.scp",
        "included node lost its source file");

    resources.add("a.scp", "#include \"b.scp\"\n");
    resources.add("b.scp", "#include \"a.scp\"\n");
    expect_throw([&] { dhsh::ScpParser::load(resources, "a.scp"); },
        "include cycle was accepted");
    resources.add("escape.scp", "#include \"../outside.scp\"\n");
    expect_throw([&] { dhsh::ScpParser::load(resources, "escape.scp"); },
        "parent include traversal was accepted");
    resources.add("absolute.scp", "#include \"C:/outside.scp\"\n");
    expect_throw([&] { dhsh::ScpParser::load(resources, "absolute.scp"); },
        "absolute include path was accepted");

    resources.add("depth-root.scp", "#include \"depth-child.scp\"\n");
    resources.add("depth-child.scp", "#include \"depth-grandchild.scp\"\n");
    resources.add("depth-grandchild.scp", "");
    dhsh::ScpParseOptions options;
    options.max_include_depth = 1;
    expect_throw([&] {
        dhsh::ScpParser::load(resources, "depth-root.scp", options);
    }, "include depth budget was not enforced");

    options = {};
    options.max_files = 1;
    expect_throw([&] {
        dhsh::ScpParser::load(resources, "ui/main/root.scp", options);
    }, "include file-count budget was not enforced");
    options = {};
    options.max_total_decoded_bytes = 48;
    expect_throw([&] {
        dhsh::ScpParser::load(resources, "ui/main/root.scp", options);
    }, "include aggregate decoded-byte budget was not enforced");

    resources.add("lua.scp", "#include \"missing-layout.lua\"\n");
    const dhsh::ScpDocument lua = dhsh::ScpParser::load(resources, "lua.scp");
    check(lua.includes.size() == 1, "non-SCP include was not retained");
}

void test_external_file_reference_nodes_are_self_closing() {
    const std::string source =
        "WINDOW TYPE=WIN\n"
        "NAME=\"user_main1\"\n"
        "RECT=0,60,328,392\n"
        "\tWINDOW TYPE = WIN FILE=\"config/ui/user/vip.scp\"\n"
        "\tWINDOW  TYPE = WIN FILE = \"config/ui/user/attr.scp\"\n"
        "\tWINDOW TYPE=WIN\n"
        "\tNAME=\"regular_child\"\n"
        "\t\tWINDOW TYPE=BUTTON\n"
        "\t\tNAME=\"nested_btn\"\n"
        "\t\tEND\n"
        "\tEND\n"
        "END\n";
    const dhsh::ScpDocument document = dhsh::ScpParser::parse(
        bytes(source), "user_main.scp");
    check(document.warnings.empty(), "FILE reference nodes produced warnings");
    check(document.windows.size() == 1, "FILE reference fixture lost root window");
    const dhsh::ScpNode& root = document.windows.front();
    check(root.children.size() == 3,
        "FILE references nested into siblings instead of remaining leaf children");
    const std::string* first_file = root.children[0].property("FILE");
    const std::string* second_file = root.children[1].property("FILE");
    check(first_file != nullptr && dhsh::scp_unquote(*first_file) == "config/ui/user/vip.scp",
        "first inline FILE attribute was not preserved on the node");
    check(second_file != nullptr && dhsh::scp_unquote(*second_file) == "config/ui/user/attr.scp",
        "spaced inline FILE attribute was not preserved on the node");
    check(root.children[2].property("FILE") == nullptr
            && root.children[2].children.size() == 1
            && root.children[2].children.front().type == "BUTTON",
        "regular nested block after FILE references lost its stack pairing");
}


std::string solid_tga_bytes(int width, int height, unsigned r, unsigned g, unsigned b) {
    std::string data(18, '\0');
    data[2] = static_cast<char>(2);
    data[12] = static_cast<char>(width & 0xff);
    data[13] = static_cast<char>((width >> 8) & 0xff);
    data[14] = static_cast<char>(height & 0xff);
    data[15] = static_cast<char>((height >> 8) & 0xff);
    data[16] = 24;
    data[17] = 0x20;
    for (int index = 0; index < width * height; ++index) {
        data.push_back(static_cast<char>(b));
        data.push_back(static_cast<char>(g));
        data.push_back(static_cast<char>(r));
    }
    return data;
}

void add_four_state_skin(MapResources& resources, std::string_view dir,
    bool with_disable_selected = true) {
    const std::string base(dir);
    resources.add(base + "/default.tga", solid_tga_bytes(8, 8, 200, 30, 30));
    resources.add(base + "/selected.tga", solid_tga_bytes(8, 8, 30, 200, 30));
    resources.add(base + "/disable.tga", solid_tga_bytes(8, 8, 90, 90, 90));
    if (with_disable_selected) {
        resources.add(base + "/disableselected.tga",
            solid_tga_bytes(8, 8, 180, 180, 40));
    }
}

std::array<unsigned, 3> render_pixel(const dhsh::SoftwareRenderer& renderer,
    int x, int y) {
    const std::size_t offset = (static_cast<std::size_t>(y) * renderer.width()
        + static_cast<std::size_t>(x)) * 4;
    const auto& rgba = renderer.target().rgba;
    return {std::to_integer<unsigned>(rgba[offset]),
        std::to_integer<unsigned>(rgba[offset + 1]),
        std::to_integer<unsigned>(rgba[offset + 2])};
}

std::size_t diag_count_containing(const dhsh::ScpWindow& window,
    std::string_view needle) {
    std::size_t count = 0;
    for (const std::string& diagnostic : window.diagnostics()) {
        if (diagnostic.find(needle) != std::string::npos) {
            ++count;
        }
    }
    return count;
}

void test_layout_diagnostics_hidden_ancestor_and_lefttop() {
    MapResources resources;
    resources.add("ui/skin/box/default.tga", solid_tga_bytes(16, 12, 120, 130, 140));
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,240,120
 WINDOW TYPE=WIN
  NAME="hidden_page"
  RECT=0,0,80,60
  HIDE=1
  WINDOW TYPE=BUTTON
   NAME="dup_a"
   RECT=5,5,30,20
  END
  WINDOW TYPE=BUTTON
   NAME="dup_b"
   RECT=5,5,30,20
  END
 END
 WINDOW TYPE=BUTTON
  NAME="left_only_a"
  LEFTTOP=10,70
  BMPPATH="ui/skin/box"
  MESSAGE FSM_BTN_MSG 1 CODE "OnLeftA"
 END
 WINDOW TYPE=BUTTON
  NAME="left_only_b"
  LEFTTOP=40,70
  BMPPATH="ui/skin/box"
 END
 WINDOW TYPE=BUTTON
  NAME="left_only_c"
  LEFTTOP=90,70
  BMPPATH="ui/missing/skin"
 END
 WINDOW TYPE=BUTTON
  NAME="real_dup_1"
  RECT=120,5,20,20
 END
 WINDOW TYPE=BUTTON
  NAME="real_dup_2"
  RECT=120,5,20,20
 END
END
)SCP";
    dhsh::MessageBus bus;
    std::size_t left_a_clicks = 0;
    bus.subscribe("left_only_a", "FSM_BTN_MSG",
        [&](const dhsh::UiMessage&) { ++left_a_clicks; });
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "layout.scp"),
        resources, bus);

    check(diag_count_containing(window, "Unsupported unresolved layout") == 2,
        "hidden-ancestor or LEFTTOP controls were falsely marked as duplicate RECT");
    check(diag_count_containing(window, "Unsupported missing RECT size") == 1,
        "LEFTTOP control without a measurable image must keep a clear diagnostic");
    check(diag_count_containing(window, "dup_a") == 0
            && diag_count_containing(window, "dup_b") == 0,
        "controls under a hidden ancestor were reported as unresolved layout");
    check(window.find_widget("dup_a")->supported()
            && window.find_widget("dup_b")->supported()
            && !window.find_widget("dup_a")->visible(),
        "hidden ancestor children lost support or local visibility state");
    check(window.find_widget("left_only_a")->bounds()
            == dhsh::LogicalRect{10, 70, 16, 12}
        && window.find_widget("left_only_b")->bounds()
            == dhsh::LogicalRect{40, 70, 16, 12},
        "LEFTTOP buttons were not positioned/sized from LEFTTOP and image size");
    check(!window.find_widget("left_only_c")->supported(),
        "LEFTTOP button with unknown image size was given a guessed size");

    window.handle_event(mouse_event(
        dhsh::WindowEvent::Type::left_button_down, {18, 76}));
    window.handle_event(mouse_event(
        dhsh::WindowEvent::Type::left_button_up, {18, 76}));
    check(left_a_clicks == 1, "LEFTTOP image-sized button bounds were not hit-testable");

    check(window.set_widget_subtree_visible("hidden_page", true),
        "failed to show previously hidden subtree");
    check(window.find_widget("dup_a")->visible()
            && window.find_widget("dup_a")->bounds() == dhsh::LogicalRect{5, 5, 30, 20},
        "showing ancestor did not restore duplicate-layout child geometry");
}

void test_local_compound_messages_and_mouse_trigger_values() {
    MapResources resources;
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,320,160
 WINDOW TYPE=WIN
  NAME="page_a"
  RECT=0,0,100,100
  WINDOW TYPE=WIN
   NAME="sticky_child"
   RECT=2,2,20,20
   HIDE=1
  END
 END
 WINDOW TYPE=WIN
  NAME="page_b"
  RECT=0,0,100,100
  HIDE=1
 END
 WINDOW TYPE=WIN
  NAME="modal_box"
  RECT=110,100,60,50
  WINDOW TYPE=BUTTON
   NAME="modal_close_row"
   RECT=2,2,50,16
   MESSAGE FSM_BTN_MSG 1 PARSEARCHMESSAGE "modal_box" FSM_SHOW 0 0
  END
 END
 WINDOW TYPE=BUTTON
  NAME="modal_toggle"
  RECT=180,100,40,20
  MESSAGE FSM_BTN_MSG 1 PARSEARCHMESSAGE "modal_box" FSM_SWITCHSHOW 1 0
 END
 WINDOW TYPE=BUTTON
  NAME="tab_switch"
  RECT=110,10,40,20
  MESSAGE FSM_MOUSE_DOWN 1 MESSAGE "page_b" FSM_SHOW 1 "page_a"
  MESSAGE FSM_MOUSE_DOWN 1 MESSAGE "page_a" FSM_SHOW 0 "page_a"
 END
 WINDOW TYPE=BUTTON
  NAME="trig"
  RECT=110,40,40,20
  MESSAGE FSM_MOUSE_DOWN 1 CODE "OnDownOne"
  MESSAGE FSM_MOUSE_DOWN -1 CODE "OnDownAny"
  MESSAGE FSM_MOUSE_DOWN 2 CODE "OnRightDown"
  MESSAGE FSM_MOUSE_UP -1 CODE "OnUpAny"
 END
 WINDOW TYPE=BUTTON
  NAME="legacy_up"
  RECT=160,10,20,20
  MSG_MOUSE_UP = MESSAGE "page_b" FSM_SHOW 0 "page_b"
 END
 WINDOW TYPE=BUTTON
  NAME="legacy_rup"
  RECT=190,10,20,20
  MSG_RMOUSE_UP = CODE "OnLegacyRightUp"
 END
 WINDOW TYPE=BUTTON
  NAME="legacy_db"
  RECT=220,10,20,20
  MSG_DBCLK = CODE "OnLegacyDb"
 END
 WINDOW TYPE=BUTTON
  NAME="legacy_bad"
  RECT=250,10,20,20
  MSG_MOUSE_UP = FSM_SHOW bad
 END
END
)SCP";
    dhsh::MessageBus bus;
    std::unordered_map<std::string, int> counts;
    auto count_code = [&](const dhsh::UiMessage& message) {
        ++counts[message.code];
    };
    bus.subscribe("trig", "FSM_MOUSE_DOWN", count_code);
    bus.subscribe("trig", "FSM_MOUSE_UP", count_code);
    bus.subscribe("legacy_rup", "FSM_MOUSE_UP", count_code);
    bus.subscribe("legacy_db", "FSM_MOUSE_DBCLK", count_code);
    std::size_t local_bus_hits = 0;
    bus.subscribe("tab_switch", "FSM_MOUSE_DOWN",
        [&](const dhsh::UiMessage&) { ++local_bus_hits; });
    bus.subscribe("modal_toggle", "FSM_BTN_MSG",
        [&](const dhsh::UiMessage&) { ++local_bus_hits; });

    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "msg.scp"),
        resources, bus);
    using Type = dhsh::WindowEvent::Type;
    check(diag_count_containing(window, "Unsupported MESSAGE") == 1
            && diag_count_containing(window, "legacy_bad") == 1,
        "valid compound/MSG_* declarations were rejected or malformed MSG_MOUSE_UP accepted");
    check(window.message_declarations().size() == 11,
        "message_declarations dropped MSG_* or compound local declarations");

    window.handle_event(mouse_event(Type::left_button_down, {130, 20}));
    check(window.find_widget("page_b")->visible()
            && !window.find_widget("page_a")->visible()
            && local_bus_hits == 0,
        "MESSAGE FSM_SHOW local visibility did not run on FSM_MOUSE_DOWN 1");
    window.set_widget_subtree_visible("page_a", true);
    check(!window.find_widget("sticky_child")->visible(),
        "local show must preserve a descendant's own HIDE state");

    // MSG_MOUSE_UP local close fires on left up, not right up.
    window.handle_event(mouse_event(Type::left_button_down, {170, 20}));
    window.handle_event(mouse_event(Type::left_button_up, {170, 20}));
    check(!window.find_widget("page_b")->visible(), "MSG_MOUSE_UP local hide did not fire");
    window.set_widget_subtree_visible("page_b", true);
    window.handle_event(mouse_event(Type::right_button_down, {170, 20}));
    window.handle_event(mouse_event(Type::right_button_up, {170, 20}));
    check(window.find_widget("page_b")->visible(), "MSG_MOUSE_UP fired on right mouse up");

    // PARSEARCHMESSAGE FSM_SHOW and FSM_SWITCHSHOW target the named window.
    window.handle_event(mouse_event(Type::left_button_down, {195, 110}));
    window.handle_event(mouse_event(Type::left_button_up, {195, 110}));
    check(!window.find_widget("modal_box")->visible() && local_bus_hits == 0,
        "PARSEARCHMESSAGE FSM_SWITCHSHOW failed or leaked to MessageBus");
    window.handle_event(mouse_event(Type::left_button_down, {195, 110}));
    window.handle_event(mouse_event(Type::left_button_up, {195, 110}));
    check(window.find_widget("modal_box")->visible(),
        "second PARSEARCHMESSAGE FSM_SWITCHSHOW did not toggle window back");
    window.handle_event(mouse_event(Type::left_button_down, {125, 110}));
    window.handle_event(mouse_event(Type::left_button_up, {125, 110}));
    check(!window.find_widget("modal_box")->visible(),
        "PARSEARCHMESSAGE FSM_SHOW 0 on child row did not hide target window");
    window.set_widget_subtree_visible("modal_box", true);

    // Trigger values: 1 left, 2 right, -1 wildcard.
    window.handle_event(mouse_event(Type::left_button_down, {130, 50}));
    window.handle_event(mouse_event(Type::left_button_up, {130, 50}));
    window.handle_event(mouse_event(Type::right_button_down, {130, 50}));
    window.handle_event(mouse_event(Type::right_button_up, {130, 50}));
    check(counts["OnDownOne"] == 1 && counts["OnRightDown"] == 1
            && counts["OnDownAny"] == 2 && counts["OnUpAny"] == 2,
        "FSM_MOUSE_DOWN/UP declaration value vs trigger value matching mismatch");

    window.handle_event(mouse_event(Type::right_button_up, {200, 20}));
    check(counts["OnLegacyRightUp"] == 1, "MSG_RMOUSE_UP did not dispatch on right up");
    window.handle_event(mouse_event(Type::left_button_up, {200, 20}));
    check(counts["OnLegacyRightUp"] == 1, "MSG_RMOUSE_UP dispatched on left up");
    window.handle_event(mouse_event(Type::left_button_double_click, {230, 20}));
    check(counts["OnLegacyDb"] == 1, "MSG_DBCLK did not dispatch on double-click event");
    window.handle_event(mouse_event(Type::left_button_down, {230, 20}));
    window.handle_event(mouse_event(Type::left_button_up, {230, 20}));
    check(counts["OnLegacyDb"] == 1, "MSG_DBCLK fired on ordinary single click");
}

void test_checkbox_states_render_and_messages() {
    MapResources resources;
    add_four_state_skin(resources, "ui/cb");
    add_four_state_skin(resources, "ui/cb_fallback", false);
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,140,80
 WINDOW TYPE=CHECKBOX
  NAME="cb_a"
  RECT=0,0,16,16
  BMPPATH="ui/cb"
  ISCHECKED="0"
  MESSAGE FSM_CHECKBOX -1 CODE "OnCheckA"
 END
 WINDOW TYPE=CHECKBOX
  NAME="cb_b"
  RECT=20,0,16,16
  BMPPATH="ui/cb"
  ISCHECKED="1"
 END
 WINDOW TYPE=CHECKBOX
  NAME="cb_c"
  RECT=40,0,16,16
  BMPPATH="ui/cb"
  ISCHECKED="0"
  ENABLE="0"
 END
 WINDOW TYPE=CHECKBOX
  NAME="cb_d"
  RECT=60,0,16,16
  BMPPATH="ui/cb_fallback"
  ISCHECKED="1"
  ENABLE="0"
 END
 WINDOW TYPE=CHECKBOX
  NAME="cb_ext"
  RECT=80,0,16,16
  BMPPATH="ui/cb"
  ISCHECKED="0"
  MESSAGE FSM_CHECKBOX_CHECK -1 CODE "OnWantCheck"
 END
 WINDOW TYPE=TWOSTBTN
  NAME="tw_a"
  RECT=0,30,16,16
  BMPPATH="ui/cb"
 END
 WINDOW TYPE=TWOSTBTN
  NAME="tw_dis"
  RECT=20,30,16,16
  BMPPATH="ui/cb"
  ENABLE="0"
 END
END
)SCP";
    dhsh::MessageBus bus;
    int check_a = 0, check_a_cb = 0, ext_check = 0, ext_cb_check = 0;
    bus.subscribe("cb_a", "FSM_CHECKBOX", [&](const dhsh::UiMessage&) { ++check_a; });
    bus.subscribe("cb_a", "FSM_CHECKBOX_CHECK",
        [&](const dhsh::UiMessage&) { ++check_a_cb; });
    bus.subscribe("cb_ext", "FSM_CHECKBOX_CHECK",
        [&](const dhsh::UiMessage&) { ++ext_check; });
    bus.subscribe("cb_ext", "FSM_CHECKBOX",
        [&](const dhsh::UiMessage&) { ++ext_cb_check; });
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "cb.scp"),
        resources, bus);
    using Type = dhsh::WindowEvent::Type;
    check(diag_count_containing(window, "Unsupported") == 0
            && diag_count_containing(window, "Resource error") == 0,
        "CHECKBOX/TWOSTBTN four-state skins produced diagnostics: "
            + (window.diagnostics().empty() ? std::string() : window.diagnostics().front()));

    dhsh::SoftwareRenderer renderer(140, 80);
    window.render(renderer);
    check(render_pixel(renderer, 4, 4)[1] == 30
            && render_pixel(renderer, 24, 4)[1] == 200
            && render_pixel(renderer, 44, 4)[0] == 90
            && render_pixel(renderer, 64, 4)[1] == 200,
        "CHECKBOX did not select default/selected/disable/fallback-disableselected skin images");

    window.handle_event(mouse_event(Type::left_button_down, {8, 8}));
    window.handle_event(mouse_event(Type::left_button_up, {8, 8}));
    check(window.find_widget("cb_a")->checked() && check_a == 1 && check_a_cb == 0,
        "CHECKBOX local toggle branch failed to flip state or emit FSM_CHECKBOX");
    renderer = dhsh::SoftwareRenderer(140, 80);
    window.render(renderer);
    check(render_pixel(renderer, 4, 4)[1] == 200,
        "CHECKBOX selected.tga image was not rendered after check");

    window.handle_event(mouse_event(Type::left_button_down, {8, 8}));
    window.handle_event(mouse_event(Type::mouse_move, {110, 60}));
    window.handle_event(mouse_event(Type::left_button_up, {110, 60}));
    check(window.find_widget("cb_a")->checked() && check_a == 1,
        "CHECKBOX release outside bounds must not toggle state");

    window.handle_event(mouse_event(Type::left_button_down, {48, 8}));
    window.handle_event(mouse_event(Type::left_button_up, {48, 8}));
    check(!window.find_widget("cb_c")->checked(),
        "disabled CHECKBOX toggled state on click");

    window.handle_event(mouse_event(Type::left_button_down, {88, 8}));
    window.handle_event(mouse_event(Type::left_button_up, {88, 8}));
    check(!window.find_widget("cb_ext")->checked() && ext_check == 1 && ext_cb_check == 0,
        "FSM_CHECKBOX_CHECK external-owner branch toggled local state or emitted wrong message");

    auto* cb_behavior = dynamic_cast<dhsh::CheckBox*>(window.behavior_for("cb_a"));
    check(cb_behavior != nullptr && cb_behavior->set_checked(false)
            && !window.find_widget("cb_a")->checked() && check_a == 1,
        "programmatic CheckBox::set_checked must update state without emitting click message");

    // TWOSTBTN uses FS2StButton four-state images and is passive on mouse release.
    check(window.find_widget("tw_a")->type() == dhsh::WidgetType::two_state_button
            && window.behavior_for("tw_a") == nullptr,
        "TWOSTBTN should be a supported passive two-state widget without scroll hijack");
    renderer = dhsh::SoftwareRenderer(140, 80);
    window.render(renderer);
    check(render_pixel(renderer, 4, 34)[0] == 200, "TWOSTBTN default skin missing");
    window.handle_event(mouse_event(Type::left_button_down, {8, 38}));
    renderer = dhsh::SoftwareRenderer(140, 80);
    window.render(renderer);
    check(render_pixel(renderer, 4, 34)[1] == 200,
        "TWOSTBTN did not render Selected image while pressed");
    window.handle_event(mouse_event(Type::left_button_up, {8, 38}));
    check(!window.find_widget("tw_a")->checked(),
        "passive TWOSTBTN (FS2StButton) must not invent click-toggle state");
    window.find_widget("tw_a")->set_checked(true);
    window.find_widget("tw_dis")->set_checked(true);
    renderer = dhsh::SoftwareRenderer(140, 80);
    window.render(renderer);
    check(render_pixel(renderer, 4, 34)[1] == 200
            && render_pixel(renderer, 24, 34)[0] == 180
            && render_pixel(renderer, 24, 34)[1] == 180,
        "TWOSTBTN Selected or DisableSelected image state mismatch");
}

void test_twostbtn_scroll_thumb_routes_to_listview() {
    MapResources resources;
    add_four_state_skin(resources, "ui/tw");
    const std::string source = R"SCP(WINDOW TYPE=LISTVIEWEX
 NAME="list"
 RECT=3,30,120,200
 CLIENTRECT=0,0,110,180
 MESSAGE FSM_LIST_SELECTED -1 CODE "OnSel"
 WINDOW TYPE=SCROLL
  RECT=110,0,20,180
  WINDOW TYPE=TWOSTBTN
   RECT=0,0,20,40
   BMPPATH="ui/tw"
  END
  VALUERGN = 10, 100
  PAGESIZE = 10
  VALUE = 15
 END
END
)SCP";
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "scroll.scp"),
        resources, bus);
    auto* view = static_cast<dhsh::ListViewEx*>(window.behavior_for("list"));
    check(view != nullptr, "LISTVIEWEX behavior missing in TWOSTBTN scroll test");
    const dhsh::Widget* thumb = nullptr;
    for (const auto& widget : window.widgets()) {
        if (widget.type() == dhsh::WidgetType::two_state_button) {
            thumb = &widget;
            break;
        }
    }
    check(thumb != nullptr && thumb->supported() && thumb->image() != nullptr
            && diag_count_containing(window, "TWOSTBTN") == 0,
        "TWOSTBTN scroll thumb was not built/rendered as a supported part");
    using Type = dhsh::WindowEvent::Type;
    window.handle_event(mouse_event(Type::left_button_down, {120, 60}));
    window.handle_event(mouse_event(Type::mouse_move, {120, 120}));
    window.handle_event(mouse_event(Type::left_button_up, {120, 120}));
    check(view->scroll_value() != 15,
        "mouse down/drag on TWOSTBTN thumb did not route to owning LISTVIEWEX behavior");
}

void test_window_budget_and_invalid_layout_subtree() {
    const std::string deep = "WINDOW TYPE=WIN\nNAME=\"root\"\n"
        "WINDOW TYPE=WIN\nNAME=\"middle\"\n"
        "WINDOW TYPE=BUTTON\nNAME=\"leaf\"\nEND\nEND\nEND\n";
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindowOptions options;
    options.max_depth = 2;
    expect_throw([&] {
        dhsh::ScpWindow window(dhsh::ScpParser::parse(bytes(deep), "deep.scp"),
            resources, bus, {}, options);
    }, "window depth budget was not enforced");
    options = {};
    options.max_widgets = 1;
    expect_throw([&] {
        dhsh::ScpWindow window(dhsh::ScpParser::parse(bytes(deep), "nodes.scp"),
            resources, bus, {}, options);
    }, "window node budget was not enforced");

    const std::string invalid = "WINDOW TYPE=WIN\nNAME=\"bad_root\"\nRECT=0,0,nope,20\n"
        "WINDOW TYPE=BUTTON\nNAME=\"bad_child\"\nRECT=1,1,20,20\n"
        "BMPPATH=\"ui/main/bad\"\nMESSAGE FSM_BTN_MSG 1junk CODE \"Bad\"\nEND\nEND\n";
    dhsh::ScpWindow window(dhsh::ScpParser::parse(bytes(invalid), "invalid.scp"),
        resources, bus, [](std::string_view, std::span<const std::byte>) {
            dhsh::Image image;
            image.width = image.height = 1;
            image.rgba = {std::byte{0xff}, std::byte{0}, std::byte{0}, std::byte{0xff}};
            return image;
        });
    check(window.find_widget("bad_root") != nullptr
            && window.find_widget("bad_child") != nullptr,
        "invalid layout subtree was not retained");
    check(!window.find_widget("bad_root")->supported()
            && !window.find_widget("bad_child")->supported(),
        "invalid RECT did not disable its complete subtree");
    check(window.input_regions().empty(), "invalid layout subtree accepted input");
    dhsh::SoftwareRenderer renderer(64, 64);
    check(!window.render(renderer), "invalid layout subtree was drawn");
    bool message_diagnostic = false;
    for (const std::string& diagnostic : window.diagnostics()) {
        message_diagnostic = message_diagnostic
            || (diagnostic.find("Unsupported") != std::string::npos
                && diagnostic.find("invalid.scp") != std::string::npos
                && diagnostic.find("bad_child") != std::string::npos
                && diagnostic.find("MESSAGE") != std::string::npos);
    }
    check(message_diagnostic, "malformed MESSAGE was silently ignored");
}

void test_text_is_clipped_and_pixel_bounded() {
    FakeResources resources;
    dhsh::MessageBus bus;
    const std::string huge = "WINDOW TYPE=STATIC\nNAME=\"huge\"\n"
        "RECT=-100000,0,200000,200000\nTEXT=\"huge\"\nEND\n";
    dhsh::ScpWindow clipped(dhsh::ScpParser::parse(bytes(huge), "huge.scp"),
        resources, bus);
    dhsh::SoftwareRenderer viewport(64, 64);
    clipped.render(viewport);

    const std::string text = "WINDOW TYPE=STATIC\nNAME=\"budget\"\n"
        "RECT=0,0,16,16\nTEXT=\"bounded\"\nEND\n";
    dhsh::ScpWindowOptions options;
    options.max_text_pixels = 64;
    dhsh::ScpWindow bounded(dhsh::ScpParser::parse(bytes(text), "text.scp"),
        resources, bus, {}, options);
    dhsh::SoftwareRenderer small_viewport(16, 16);
    check(!bounded.render(small_viewport), "text exceeded its clipped pixel budget");
    check(!bounded.diagnostics().empty()
            && bounded.diagnostics().back().find("Text budget") != std::string::npos
            && bounded.diagnostics().back().find("text.scp") != std::string::npos
            && bounded.diagnostics().back().find("budget") != std::string::npos,
        "text pixel budget diagnostic lacks file or control");
}

void test_reentrant_dispatch_is_bounded() {
    dhsh::MessageBus bus(2);
    int calls = 0;
    bus.subscribe("reentrant", "FSM_BTN_MSG", [&](const dhsh::UiMessage&) {
        ++calls;
        if (calls < 4) {
            bus.dispatch(dhsh::UiMessage{"reentrant", "FSM_BTN_MSG", 1,
                "Again", "message.scp"});
        }
    });
    bus.dispatch(dhsh::UiMessage{"reentrant", "FSM_BTN_MSG", 1, "Again", "message.scp"});
    check(calls == 2, "message reentry exceeded the queue budget");
    check(!bus.diagnostics().empty(), "message queue budget failure was not diagnosed");
}

void test_callback_can_destroy_window_during_dispatch() {
    const std::string source = "WINDOW TYPE=BUTTON\nNAME=\"destroy\"\nRECT=0,0,20,20\n"
        "MESSAGE FSM_BTN_MSG 1 CODE \"First\"\n"
        "MESSAGE FSM_BTN_MSG 1 CODE \"Second\"\nEND\n";
    FakeResources resources;
    dhsh::MessageBus bus;
    auto window = std::make_unique<dhsh::ScpWindow>(
        dhsh::ScpParser::parse(bytes(source), "destroy.scp"), resources, bus);
    int calls = 0;
    bus.subscribe("destroy", "FSM_BTN_MSG", [&](const dhsh::UiMessage&) {
        ++calls;
        window.reset();
    });
    window->handle_event(mouse_event(dhsh::WindowEvent::Type::left_button_down, {2, 2}));
    window->handle_event(mouse_event(dhsh::WindowEvent::Type::left_button_up, {2, 2}));
    check(calls == 2 && window == nullptr,
        "callback-driven window destruction did not finish snapshotted messages safely");
}

void test_map_input_uses_dynamic_regions_and_ui_press_state() {
    dhsh::MapInput input;
    const dhsh::MapInputView view{};
    using Type = dhsh::WindowEvent::Type;
    input.set_ui_regions({dhsh::LogicalRect{10, 10, 20, 20}});
    input.handle_event(mouse_event(Type::left_button_down, {15, 15}), view);
    check(!input.handle_event(mouse_event(Type::left_button_up, {15, 15}), view),
        "dynamically added UI region did not block map click");
    input.set_ui_regions({});
    input.handle_event(mouse_event(Type::left_button_down, {15, 15}), view);
    check(input.handle_event(mouse_event(Type::left_button_up, {15, 15}), view).has_value(),
        "dynamically removed UI region continued blocking map click");
    input.handle_event(mouse_event(Type::left_button_down, {15, 15}), view, true);
    check(!input.handle_event(mouse_event(Type::left_button_up, {15, 15}), view, true),
        "UI-consumed press state leaked into map navigation");
}

void test_app_callback_can_clear_window_slot() {
    const std::string source = "WINDOW TYPE=BUTTON\nNAME=\"slot\"\nRECT=0,0,20,20\n"
        "MESSAGE FSM_BTN_MSG 1 CODE \"Clear\"\nEND\n";
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindows windows;
    windows.push_back(std::make_unique<dhsh::ScpWindow>(
        dhsh::ScpParser::parse(bytes(source), "slot.scp"), resources, bus));
    bus.subscribe("slot", "FSM_BTN_MSG", [&](const dhsh::UiMessage&) {
        windows[0].reset();
    });
    handle_scp_event(windows,
        mouse_event(dhsh::WindowEvent::Type::left_button_down, {2, 2}));
    check(handle_scp_event(windows,
        mouse_event(dhsh::WindowEvent::Type::left_button_up, {2, 2})),
        "App window dispatch did not consume the original button message");
    check(windows[0] == nullptr, "test callback did not clear its window slot");
    check(scp_input_regions(windows).empty(),
        "App dynamic-region collection dereferenced a cleared window slot");
}

void test_widget_rejects_null_before_initialization() {
    expect_throw([] {
        dhsh::Widget widget(nullptr, "null.scp", {}, true);
    }, "Widget null node was dereferenced before validation");
}

void test_scp_stage_diagnostics_cover_parser_and_window() {
    MapResources resources;
    resources.add("ui/main/root.scp", "#include \"config/ui/main/child.scp\"\n"
        "WINDOW TYPE=WIN\nNAME=\"root\"\nEND\n");
    resources.add("ui/main/child.scp", "WINDOW TYPE=STATIC\nNAME=\"child\"\nEND\n");
    dhsh::ScpLoadDiagnostics load_profile;
    const dhsh::ScpDocument document = dhsh::ScpParser::load(
        resources, "ui/main/root.scp", {}, &load_profile);
    check(document.windows.size() == 2 && load_profile.files == 2
            && load_profile.includes == 1,
        "SCP parser profile lost include or file counts");
    check(load_profile.resource_read_ms >= 0 && load_profile.nz_decode_ms >= 0
            && load_profile.parse_ms >= 0 && load_profile.include_resolve_ms >= 0,
        "SCP parser profile produced an invalid stage duration");

    FakeResources images;
    dhsh::MessageBus bus;
    dhsh::ScpWindowProfile window_profile;
    dhsh::ScpWindow window(sample_document(), images, bus,
        [](std::string_view, std::span<const std::byte>) {
            dhsh::Image image;
            image.width = image.height = 1;
            image.rgba = {std::byte{0xff}, std::byte{0}, std::byte{0}, std::byte{0xff}};
            return image;
        }, {}, &window_profile);
    check(window.widgets().size() == 5 && window_profile.images == 6,
        "SCP window profile lost image, button-state or widget counts");
    check(window_profile.layout_ms >= 0 && window_profile.widget_setup_ms >= 0
            && window_profile.resource_read_ms >= 0 && window_profile.nz_decode_ms >= 0
            && window_profile.wic_decode_ms == 0
            && window_profile.proprietary_decode_ms >= 0 && window_profile.lua_ms == 0,
        "SCP window profile produced invalid or misattributed stage durations");
}

void test_children_inherit_visibility_across_widget_vector_growth() {
    std::string source = "WINDOW TYPE=WIN\nNAME=\"root\"\nRECT=0,0,800,600\n";
    for (int index = 0; index < 96; ++index) {
        source += "WINDOW TYPE=STATIC\nNAME=\"child" + std::to_string(index)
            + "\"\nRECT=0,0,10,10\nTEXT=\"child\"\nEND\n";
    }
    source += "END\n";
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(dhsh::ScpParser::parse(bytes(source)), resources, bus);
    check(window.widgets().size() == 97, "visibility probe did not build every child");
    for (std::size_t index = 1; index < window.widgets().size(); ++index) {
        check(window.widgets()[index].visible(),
            "widget vector growth corrupted a visible parent's child visibility");
    }
}

void test_chatmain_declarations_build_supported_widgets() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(false, resources, bus);
    const dhsh::Widget* root = window.find_widget("chatmain");
    check(root != nullptr && root->bounds() == dhsh::LogicalRect{0, 0, 640, 480},
        "chatmain root RECT was not used verbatim");

    const dhsh::Widget* bar = window.find_widget("chatmain_barwnd");
    check(bar != nullptr && !bar->visible(), "HIDE=1 chatmain_barwnd stayed visible");
    const dhsh::Widget* list = window.find_widget("chatmain_txtlst_msg");
    check(list != nullptr && list->type() == dhsh::WidgetType::list_view_ex
            && list->supported(),
        "chatmain_txtlst_msg was not built as a supported LISTVIEWEX");
    check(list->bounds() == dhsh::LogicalRect{3, 30, 640, 480},
        "LISTVIEWEX RECT was not applied as native logical coordinates");
    check(list->client_rect().has_value()
            && *list->client_rect() == dhsh::LogicalRect{0, 0, 640, 480},
        "LISTVIEWEX CLIENTRECT was not parsed distinctly from RECT");
    const dhsh::Widget* input = window.find_widget("chatmain_input_mes");
    check(input != nullptr && input->type() == dhsh::WidgetType::rich_edit
            && input->supported() && !input->visible(),
        "chatmain_input_mes was not a supported RICHEDIT hidden with its parent");
    check(input->bounds() == dhsh::LogicalRect{1656, 1204, 300, 16},
        "RICHEDIT RECT was not offset by its hidden parent window");
    const dhsh::Widget* combo = window.find_widget("chatmain_txtlstchanel");
    check(combo != nullptr && combo->type() == dhsh::WidgetType::combo_box
            && combo->supported() && !combo->visible(),
        "chatmain_txtlstchanel was not a supported COMBOBOX hidden with its parent");
    check(combo->bounds() == dhsh::LogicalRect{1552, 1200, 32, 30},
        "COMBOBOX RECT with negative x was not applied verbatim");

    auto* view = static_cast<dhsh::ListViewEx*>(
        window.behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr, "LISTVIEWEX behavior was not registered");
    check(view->draw_text_type() == 2, "DRAWTXTTYPE=2 was not parsed");
    check(view->trans_msg(), "TRANSMSG=1 was not parsed");
    check(view->scroll_range().min == 10 && view->scroll_range().max == 100
            && view->scroll_range().page == 10,
        "LISTVIEWEX SCROLL VALUERGN/PAGESIZE were not parsed");
    check(view->scroll_value() == 15, "LISTVIEWEX SCROLL VALUE was not the initial position");

    std::size_t unknown = 0;
    for (const std::string& diagnostic : window.diagnostics()) {
        if (diagnostic.find("Unsupported") == std::string::npos) {
            continue;
        }
        check(diagnostic.find("LISTVIEWEX") == std::string::npos
                && diagnostic.find("RICHEDIT") == std::string::npos
                && diagnostic.find("COMBOBOX") == std::string::npos
                && diagnostic.find("SCROLL") == std::string::npos,
            "target chatmain control was still reported unsupported: " + diagnostic);
        check(diagnostic.find("TXTLIST") != std::string::npos,
            "unknown control lost its Unsupported diagnostic: " + diagnostic);
        ++unknown;
    }
    check(unknown == 1, "expected only the TXTLIST diagnostic after TWOSTBTN support");
}

void test_chatmain_message_names_cover_input_list_and_paging() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(false, resources, bus);
    const std::vector<dhsh::UiMessage> declarations = window.message_declarations();
    check(has_message(declarations, "chatmain_input_mes", "FSM_KEY_DOWN", -1, "OnChatInput"),
        "chatmain_input_mes lost FSM_KEY_DOWN -1 OnChatInput");
    check(has_message(declarations, "chatmain_txtlstchanel", "FSM_COMBOBOX_SELECTED", -1,
            "OnChannelSel"),
        "chatmain_txtlstchanel lost FSM_COMBOBOX_SELECTED -1 OnChannelSel");
    check(has_message(declarations, "chatmain_txtlst_msg", "FSM_MOUSE_DOWN", 2,
            "OnTxtListButtonDown"),
        "chatmain_txtlst_msg lost FSM_MOUSE_DOWN 2 OnTxtListButtonDown");
    check(has_message(declarations, "chat_btntop", "FSM_BTN_MSG", 1, "OnSetViewUpAll")
            && has_message(declarations, "chat_btnup", "FSM_BTN_MSG", 1, "OnSetViewUpOne")
            && has_message(declarations, "chat_btndown", "FSM_BTN_MSG", 1, "OnSetViewDownOne")
            && has_message(declarations, "chat_btnbottom", "FSM_BTN_MSG", 1, "OnSetViewDownAll"),
        "chat paging buttons lost their OnSetView* declarations");
    check(has_message(declarations, "chatmain_screen", "FSM_MOUSE_UP", 1, "OnShieldMsg")
            && has_message(declarations, "chatmain_screen", "FSM_MOUSE_UP", 2, "OnShowShieldLst"),
        "chatmain_screen lost its left/right FSM_MOUSE_UP declarations");
}

void test_chatmain_paging_buttons_and_right_click_dispatch_by_button() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(false, resources, bus);
    int shield_left = 0;
    int shield_right = 0;
    int page_top = 0;
    bus.subscribe("chatmain_screen", "FSM_MOUSE_UP",
        [&](const dhsh::UiMessage& message) {
            if (message.code == "OnShieldMsg") {
                ++shield_left;
            } else if (message.code == "OnShowShieldLst") {
                ++shield_right;
            }
        });
    bus.subscribe("chat_btntop", "FSM_BTN_MSG",
        [&](const dhsh::UiMessage&) { ++page_top; });
    using Type = dhsh::WindowEvent::Type;
    window.handle_event(mouse_event(Type::left_button_down, {100, 490}));
    check(window.handle_event(mouse_event(Type::left_button_up, {100, 490})),
        "left mouse up over chatmain_screen was not consumed");
    check(shield_left == 1 && shield_right == 0,
        "FSM_MOUSE_UP 1 did not fire only for the left button");
    window.handle_event(mouse_event(Type::right_button_down, {100, 490}));
    check(window.handle_event(mouse_event(Type::right_button_up, {100, 490})),
        "right mouse up over chatmain_screen was not consumed");
    check(shield_left == 1 && shield_right == 1,
        "FSM_MOUSE_UP 2 did not fire only for the right button");
    check(window.handle_event(mouse_event(Type::left_button_down, {120, 488})),
        "paging button down was not consumed");
    check(window.handle_event(mouse_event(Type::left_button_up, {120, 488})),
        "paging button up was not consumed");
    check(page_top == 1, "chat_btntop did not dispatch OnSetViewUpAll exactly once");
}

void test_richedit_focus_editing_keys_and_input_isolation() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(true, resources, bus);
    int keys = 0;
    bus.subscribe("chatmain_input_mes", "FSM_KEY_DOWN",
        [&](const dhsh::UiMessage& message) {
            ++keys;
            check(message.code == "OnChatInput", "unexpected key message "
                + message.code);
        });
    auto* edit = static_cast<dhsh::RichEdit*>(
        window.behavior_for("chatmain_input_mes"));
    check(edit != nullptr, "RICHEDIT behavior was not registered");
    using Type = dhsh::WindowEvent::Type;
    check(window.handle_event(mouse_event(Type::left_button_down, {1700, 1210})),
        "click inside chatmain_input_mes was not consumed");
    check(window.handle_event(mouse_event(Type::left_button_up, {1700, 1210})),
        "click release inside chatmain_input_mes was not consumed");
    check(window.focused_widget() == window.find_widget("chatmain_input_mes"),
        "clicking chatmain_input_mes did not focus it");
    check(edit->focused(), "RICHEDIT behavior did not report focus");

    check(window.handle_event(text_event("hello")),
        "text input while focused was not consumed");
    check(edit->text() == "hello" && edit->cursor() == 5,
        "text input did not insert at the cursor");
    check(window.handle_event(key_event(0x41)),
        "key down while focused was not consumed");
    check(edit->text() == "hello", "WM_KEYDOWN was treated as text input");
    check(keys == 1, "focused key down did not dispatch FSM_KEY_DOWN OnChatInput");

    window.handle_event(key_event(VK_LEFT));
    check(edit->cursor() == 4, "VK_LEFT did not move the cursor left");
    window.handle_event(text_event("X"));
    check(edit->text() == "hellXo", "text did not insert at the moved cursor");
    window.handle_event(key_event(VK_HOME));
    window.handle_event(text_event("YZ"));
    check(edit->text() == "YZhellXo", "VK_HOME did not move to the start");
    window.handle_event(key_event(VK_END));
    window.handle_event(key_event(VK_BACK));
    check(edit->text() == "YZhellX", "VK_BACK did not delete before the cursor");
    window.handle_event(key_event(VK_DELETE));
    check(edit->text() == "YZhellX", "VK_DELETE deleted past the end");

    check(window.handle_event(mouse_event(Type::left_button_down, {100, 100})),
        "click on the message list was not consumed by the window");
    check(window.focused_widget() == nullptr && !edit->focused(),
        "clicking away did not unfocus chatmain_input_mes");
    check(!window.handle_event(text_event("no")),
        "text input without focus was consumed");
    check(edit->text() == "YZhellX", "unfocused editor changed its text");
    check(!window.handle_event(key_event(0x42)),
        "key down without focus was consumed");
    check(keys == 6, "unfocused key down dispatched FSM_KEY_DOWN messages");
}

void test_richedit_ime_composition_commit_and_cancel() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(true, resources, bus);
    auto* edit = static_cast<dhsh::RichEdit*>(
        window.behavior_for("chatmain_input_mes"));
    check(edit != nullptr, "RICHEDIT behavior was not registered");
    using Type = dhsh::WindowEvent::Type;
    window.handle_event(mouse_event(Type::left_button_down, {1700, 1210}));
    window.handle_event(mouse_event(Type::left_button_up, {1700, 1210}));
    window.handle_event(text_event("ab"));

    check(window.handle_event(ime_event(Type::ime_begin)),
        "IME composition start was not consumed");
    check(edit->composing(), "RICHEDIT did not enter composition state");
    check(window.handle_event(ime_event(Type::ime_composition, "\xE4\xB8\xAD")),
        "IME composition update was not consumed");
    check(edit->text() == "ab" && edit->preview_text() == "ab\xE4\xB8\xAD",
        "IME preview leaked into the committed text");
    check(window.handle_event(ime_event(Type::ime_commit, "\xE4\xB8\xAD")),
        "IME composition commit was not consumed");
    check(!edit->composing() && edit->text() == "ab\xE4\xB8\xAD",
        "IME commit did not insert the composed text once");
    window.handle_event(key_event(VK_LEFT));
    check(edit->cursor() == 2,
        "cursor did not step back one codepoint across the committed CJK text");

    check(window.handle_event(ime_event(Type::ime_begin)),
        "second IME composition start was not consumed");
    window.handle_event(ime_event(Type::ime_composition, "x"));
    check(window.handle_event(ime_event(Type::ime_cancel)),
        "IME composition cancel was not consumed");
    check(!edit->composing() && edit->text() == "ab\xE4\xB8\xAD",
        "IME cancel changed the committed text");
}

void test_richedit_max_length_and_enter_does_not_fake_send() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(true, resources, bus);
    dhsh::ChatModel model;
    window.set_chat_model(&model);
    int keys = 0;
    bus.subscribe("chatmain_input_mes", "FSM_KEY_DOWN",
        [&](const dhsh::UiMessage&) { ++keys; });
    auto* edit = static_cast<dhsh::RichEdit*>(
        window.behavior_for("chatmain_input_mes"));
    check(edit != nullptr, "RICHEDIT behavior was not registered");
    using Type = dhsh::WindowEvent::Type;
    window.handle_event(mouse_event(Type::left_button_down, {1700, 1210}));
    window.handle_event(mouse_event(Type::left_button_up, {1700, 1210}));

    edit->set_max_length(6);
    window.handle_event(text_event("abcd"));
    check(edit->text() == "abcd", "baseline insert failed");
    check(window.handle_event(text_event("\xE4\xB8\xAD\xE6\x96\x87x")),
        "overlong text input was not consumed");
    check(edit->text() == "abcd\xE4\xB8\xAD\xE6\x96\x87",
        "maximum length counted bytes instead of codepoints");
    window.handle_event(text_event("abcdefgh"));
    check(edit->text() == "abcd\xE4\xB8\xAD\xE6\x96\x87",
        "RICHEDIT ignored its maximum length");

    window.handle_event(key_event(VK_RETURN));
    check(keys == 1, "VK_RETURN did not dispatch the declared FSM_KEY_DOWN message");
    check(model.visible_messages().empty() && edit->text() == "abcd\xE4\xB8\xAD\xE6\x96\x87",
        "editing or Enter fabricated a sent message or cleared the editor");
    auto* view = static_cast<dhsh::ListViewEx*>(
        window.behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr && view->rows().empty(),
        "bound chat model gained a fabricated local message");
}

void test_combobox_items_selection_dropdown_and_enable() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(true, resources, bus);
    int selections = 0;
    std::string selected_code;
    bus.subscribe("chatmain_txtlstchanel", "FSM_COMBOBOX_SELECTED",
        [&](const dhsh::UiMessage& message) {
            ++selections;
            selected_code = message.code;
        });
    auto* combo = static_cast<dhsh::ComboBox*>(
        window.behavior_for("chatmain_txtlstchanel"));
    check(combo != nullptr, "COMBOBOX behavior was not registered");
    const std::vector<std::string> expected = {
        "\xE5\xBD\x93\xE5\x89\x8D", "\xE9\x98\x9F\xE4\xBC\x8D", "\xE5\xB8\xAE\xE6\xB4\xBE",
        "\xE7\xA7\x81\xE8\x81\x8A", "\xE4\xB8\x96\xE7\x95\x8C", "\xE7\xAB\x9E\xE6\x8A\x80",
        "G M", "\xE5\x90\x8C\xE5\x9F\x8E", "\xE7\xAB\x9E\xE6\x8A\x80",
        "\xE5\x9C\xB0\xE5\x9B\xBE"};
    check(combo->items() == expected,
        "COMBOBOX items were not the ADDTEXT channel labels in order");
    check(!combo->dropdown_visible(), "COMBOBOX dropdown started visible");

    using Type = dhsh::WindowEvent::Type;
    check(window.handle_event(mouse_event(Type::left_button_down, {1560, 1210})),
        "click inside chatmain_txtlstchanel was not consumed");
    check(window.handle_event(mouse_event(Type::left_button_up, {1560, 1210})),
        "click release inside chatmain_txtlstchanel was not consumed");
    check(combo->dropdown_visible(), "clicking the COMBOBOX did not open the dropdown");
    const dhsh::LogicalRect dropdown = combo->item_area();
    const int row_height =
        dropdown.height / static_cast<int>(combo->items().size());
    const dhsh::LogicalPoint third_row_center{
        dropdown.x + dropdown.width / 2,
        dropdown.y + 3 * row_height + row_height / 2};
    check(window.handle_event(
            mouse_event(Type::left_button_down, third_row_center)),
        "click on a dropdown row was not consumed");
    check(window.handle_event(mouse_event(Type::left_button_up, third_row_center)),
        "click release on a dropdown row was not consumed");
    check(combo->selected_index() == std::optional<std::size_t>{3}
            && !combo->dropdown_visible(),
        "clicking a dropdown row did not select it and close the dropdown");
    check(selections == 1 && selected_code == "OnChannelSel",
        "selection did not dispatch FSM_COMBOBOX_SELECTED OnChannelSel");

    window.handle_event(mouse_event(Type::left_button_down, {1560, 1210}));
    window.handle_event(mouse_event(Type::left_button_up, {1560, 1210}));
    check(combo->dropdown_visible(), "dropdown did not reopen");
    window.handle_event(mouse_event(Type::left_button_down, {5, 5}));
    window.handle_event(mouse_event(Type::left_button_up, {5, 5}));
    check(!combo->dropdown_visible() && selections == 1,
        "clicking outside did not close the dropdown without selecting");

    window.find_widget("chatmain_txtlstchanel")->set_enabled(false);
    window.handle_event(mouse_event(Type::left_button_down, {1560, 1210}));
    window.handle_event(mouse_event(Type::left_button_up, {1560, 1210}));
    check(!combo->dropdown_visible() && selections == 1,
        "disabled COMBOBOX still opened its dropdown");
}

void test_disabled_richedit_declared_with_enable_zero_ignores_input() {
    const std::string source = "WINDOW TYPE=WIN\nNAME=\"root\"\nRECT=0,0,400,300\n"
        "WINDOW TYPE=COMBOBOX\nNAME=\"chatmain_txtlstchanel\"\nRECT=10,10,60,20\n"
        "ENABLE=0\n"
        "FIXEDPART TYPE = TXTLIST\nNAME=\"chatmain_txtlst_channel\"\n"
        "RECT=0,20,60,40\nCLIENTRECT=0,0,60,40\n"
        "ADDTEXT=\"near\"\nADDTEXT=\"world\"\nEND\n"
        "MESSAGE FSM_COMBOBOX_SELECTED -1 CODE \"OnChannelSel\"\nEND\n"
        "WINDOW TYPE=RICHEDIT\nNAME=\"chatmain_input_mes\"\nRECT=10,60,200,16\n"
        "ENABLE=0\nTEXTCOLOR=0,0,0\n"
        "MESSAGE FSM_KEY_DOWN -1 CODE \"OnChatInput\"\nEND\nEND\n";
    FakeResources resources;
    dhsh::MessageBus bus;
    int keys = 0;
    int selections = 0;
    bus.subscribe("chatmain_input_mes", "FSM_KEY_DOWN",
        [&](const dhsh::UiMessage&) { ++keys; });
    bus.subscribe("chatmain_txtlstchanel", "FSM_COMBOBOX_SELECTED",
        [&](const dhsh::UiMessage&) { ++selections; });
    dhsh::ScpWindow window(dhsh::ScpParser::parse(bytes(source), "disabled.scp"),
        resources, bus, [](std::string_view, std::span<const std::byte>) {
            dhsh::Image image;
            image.width = image.height = 1;
            image.rgba = {std::byte{0xff}, std::byte{0}, std::byte{0}, std::byte{0xff}};
            return image;
        });
    auto* edit = static_cast<dhsh::RichEdit*>(
        window.behavior_for("chatmain_input_mes"));
    auto* combo = static_cast<dhsh::ComboBox*>(
        window.behavior_for("chatmain_txtlstchanel"));
    check(edit != nullptr && combo != nullptr,
        "disabled controls did not register behaviors");

    using Type = dhsh::WindowEvent::Type;
    window.handle_event(mouse_event(Type::left_button_down, {20, 65}));
    window.handle_event(mouse_event(Type::left_button_up, {20, 65}));
    check(window.focused_widget() == nullptr && !edit->focused(),
        "declared-disabled RICHEDIT accepted focus");
    check(!window.handle_event(text_event("x")),
        "declared-disabled RICHEDIT consumed text input");
    check(edit->text().empty(), "declared-disabled RICHEDIT changed its text");
    check(!window.handle_event(key_event(0x41)),
        "declared-disabled RICHEDIT consumed a key down");
    check(!window.handle_event(ime_event(Type::ime_begin)),
        "declared-disabled RICHEDIT consumed IME composition start");
    window.handle_event(ime_event(Type::ime_commit, "\xE4\xB8\xAD"));
    check(!edit->composing() && edit->text().empty(),
        "declared-disabled RICHEDIT accepted an IME commit");
    check(keys == 0, "declared-disabled RICHEDIT dispatched FSM_KEY_DOWN");

    window.handle_event(mouse_event(Type::left_button_down, {20, 15}));
    window.handle_event(mouse_event(Type::left_button_up, {20, 15}));
    check(!combo->dropdown_visible(),
        "declared-disabled COMBOBOX opened its dropdown");
    check(!combo->select(1) && !combo->selected_index().has_value(),
        "declared-disabled COMBOBOX accepted a selection");
    check(selections == 0, "declared-disabled COMBOBOX dispatched selection");
}

void test_widget_set_enabled_toggles_richedit_and_combo_live() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(true, resources, bus);
    int keys = 0;
    int selections = 0;
    bus.subscribe("chatmain_input_mes", "FSM_KEY_DOWN",
        [&](const dhsh::UiMessage&) { ++keys; });
    bus.subscribe("chatmain_txtlstchanel", "FSM_COMBOBOX_SELECTED",
        [&](const dhsh::UiMessage&) { ++selections; });
    auto* edit = static_cast<dhsh::RichEdit*>(
        window.behavior_for("chatmain_input_mes"));
    auto* combo = static_cast<dhsh::ComboBox*>(
        window.behavior_for("chatmain_txtlstchanel"));
    check(edit != nullptr && combo != nullptr, "behaviors were not registered");
    using Type = dhsh::WindowEvent::Type;

    // Focus the editor, then disable it at runtime: input must stop flowing.
    window.handle_event(mouse_event(Type::left_button_down, {1700, 1210}));
    window.handle_event(mouse_event(Type::left_button_up, {1700, 1210}));
    check(window.focused_widget() == window.find_widget("chatmain_input_mes"),
        "enabled RICHEDIT did not focus before the toggle");
    window.find_widget("chatmain_input_mes")->set_enabled(false);
    check(!window.handle_event(text_event("abc")),
        "dynamically disabled RICHEDIT consumed text input");
    check(edit->text().empty(), "dynamically disabled RICHEDIT changed its text");
    check(!window.handle_event(key_event(0x41)),
        "dynamically disabled RICHEDIT consumed a key down");
    check(!window.handle_event(ime_event(Type::ime_begin)),
        "dynamically disabled RICHEDIT consumed IME composition start");
    window.handle_event(ime_event(Type::ime_commit, "\xE4\xB8\xAD"));
    check(!edit->composing() && edit->text().empty(),
        "dynamically disabled RICHEDIT accepted an IME commit");
    check(keys == 0, "dynamically disabled RICHEDIT dispatched FSM_KEY_DOWN");
    window.find_widget("chatmain_input_mes")->set_enabled(true);
    check(window.handle_event(text_event("back")),
        "re-enabled RICHEDIT did not consume text again");
    check(edit->text() == "back", "re-enabled RICHEDIT did not accept text");

    // Open the dropdown, then disable the combo at runtime: the open popup
    // must close without selecting, and selection must stay blocked.
    window.handle_event(mouse_event(Type::left_button_down, {1560, 1210}));
    window.handle_event(mouse_event(Type::left_button_up, {1560, 1210}));
    check(combo->dropdown_visible(), "COMBOBOX dropdown did not open");
    window.find_widget("chatmain_txtlstchanel")->set_enabled(false);
    check(!combo->select(2),
        "dynamically disabled COMBOBOX accepted a selection");
    window.handle_event(mouse_event(Type::left_button_down, {1636, 1150}));
    window.handle_event(mouse_event(Type::left_button_up, {1636, 1150}));
    check(!combo->dropdown_visible(),
        "dynamically disabled COMBOBOX kept its dropdown open");
    check(!combo->selected_index().has_value() && selections == 0,
        "dynamically disabled COMBOBOX selected a row");
    window.handle_event(mouse_event(Type::left_button_down, {1560, 1210}));
    window.handle_event(mouse_event(Type::left_button_up, {1560, 1210}));
    check(!combo->dropdown_visible(),
        "dynamically disabled COMBOBOX opened its dropdown");
    window.find_widget("chatmain_txtlstchanel")->set_enabled(true);
    window.handle_event(mouse_event(Type::left_button_down, {1560, 1210}));
    window.handle_event(mouse_event(Type::left_button_up, {1560, 1210}));
    check(combo->dropdown_visible(),
        "re-enabled COMBOBOX did not open its dropdown again");
}

void test_listview_rows_wrap_channel_colors_and_item_links() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(true, resources, bus);
    dhsh::ChatModel model;
    window.set_chat_model(&model);
    auto* view = static_cast<dhsh::ListViewEx*>(
        window.behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr, "LISTVIEWEX behavior was not registered");

    dhsh::ChatMessage short_message;
    short_message.channel = 0;
    short_message.sender = "\xE7\xB3\xBB\xE7\xBB\x9F";
    short_message.spans = {
        {dhsh::ChatSpanKind::text, "hello ", "red", {}},
        {dhsh::ChatSpanKind::item_link, "[\xE9\x92\xA9\xE9\x95\xB0\xE6\x9E\xAA]",
            "red", "I1"},
    };
    dhsh::ChatMessage wrapped_message;
    wrapped_message.channel = 5;
    wrapped_message.spans = {
        {dhsh::ChatSpanKind::text, std::string(600, 'a'), "yellow", {}},
    };
    dhsh::ChatMessage broken_message;
    broken_message.channel = 9;
    broken_message.spans = {
        {dhsh::ChatSpanKind::text, "a", "red", {}},
        {dhsh::ChatSpanKind::line_break, "\n", "red", {}},
        {dhsh::ChatSpanKind::text, "b", "blue", {}},
    };
    model.append(short_message);
    model.append(broken_message);
    const std::size_t base_rows = view->rows().size();
    check(base_rows == 3, "short, item-link and broken messages did not yield 3 rows");
    model.append(wrapped_message);
    check(view->rows().size() >= base_rows + 6,
        "a 600-character message did not wrap onto multiple rows");
    // Fewer rows than one page clamp the first row to the last visible
    // page (the top); the bare VALUERGN offset would point past the end.
    check(view->first_visible_row() == 0,
        "a sub-page history must clamp the first row to the visible page");

    bool saw_red = false;
    bool saw_blue = false;
    bool saw_link = false;
    bool saw_badge = false;
    bool saw_prefix = false;
    for (const auto& row : view->rows()) {
        for (const auto& segment : row.segments) {
            saw_red = saw_red || (segment.kind == dhsh::ChatSpanKind::text
                && segment.color == RGB(255, 0, 32));
            saw_blue = saw_blue || (segment.kind == dhsh::ChatSpanKind::text
                && segment.color == RGB(66, 219, 239));
            saw_link = saw_link || (segment.kind == dhsh::ChatSpanKind::item_link
                && segment.link == "I1"
                && segment.text == "[\xE9\x92\xA9\xE9\x95\xB0\xE6\x9E\xAA]");
            saw_badge = saw_badge || (segment.channel_badge
                && segment.text == "\xE7\xB3\xBB\xE7\xBB\x9F"
                && segment.color == RGB(208, 44, 48));
            saw_prefix = saw_prefix || (segment.text == "<\xE7\xB3\xBB\xE7\xBB\x9F>\xEF\xBC\x9A");
        }
    }
    check(saw_red && saw_blue, "channel colors did not map to span colors");
    check(saw_link, "item-link span lost its link id or visible text");
    check(saw_badge, "channel badge segment was not laid out");
    check(saw_prefix, "sender prefix segment was not laid out");
    for (const auto& row : view->rows()) {
        for (const auto& segment : row.segments) {
            check(segment.x + segment.width <= 640,
                "a segment exceeded the LISTVIEWEX client width");
        }
    }

    dhsh::SoftwareRenderer renderer(700, 600);
    check(window.render(renderer), "chat rows did not render");
    bool any_text_pixel = false;
    for (std::size_t y = 30; y < 400 && !any_text_pixel; ++y) {
        for (std::size_t x = 3; x < 643; ++x) {
            const std::size_t offset = (y * 700 + x) * 4;
            if (renderer.target().rgba[offset + 3] != std::byte{0}) {
                any_text_pixel = true;
                break;
            }
        }
    }
    check(any_text_pixel, "no chat text pixel was drawn inside the LISTVIEWEX");
    check(renderer.target().rgba[3] == std::byte{0},
        "LISTVIEWEX drew outside the renderer bounds");
}

void test_listview_scroll_wheel_drag_range_and_right_click() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(true, resources, bus);
    int list_clicks = 0;
    bus.subscribe("chatmain_txtlst_msg", "FSM_MOUSE_DOWN",
        [&](const dhsh::UiMessage& message) { ++list_clicks; });
    auto* view = static_cast<dhsh::ListViewEx*>(
        window.behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr, "LISTVIEWEX behavior was not registered");
    check(view->scroll_value() == 15, "SCROLL VALUE did not initialize the position");
    using Type = dhsh::WindowEvent::Type;
    check(window.handle_event(wheel_event({100, 100}, 120)),
        "mouse wheel over the message list was not consumed");
    check(view->scroll_value() == 14, "wheel up did not scroll toward older content");
    window.handle_event(wheel_event({100, 100}, -120));
    check(view->scroll_value() == 15, "wheel down did not scroll toward newer content");
    for (int index = 0; index < 20; ++index) {
        window.handle_event(wheel_event({100, 100}, 120));
    }
    check(view->scroll_value() == 10, "scroll did not clamp at VALUERGN minimum");

    // Scroll thumb: SCROLL RECT 110,120,20,20 inside LISTVIEWEX at 3,30 puts the
    // track at (113,150,20,20) and the TWOSTBTN thumb at (113,150,20,40).
    window.handle_event(mouse_event(Type::left_button_down, {120, 155}));
    check(view->scroll_value() == 10, "grabbing the thumb jumped the scroll");
    window.handle_event(mouse_event(Type::mouse_move, {120, 170}));
    check(view->scroll_value() == 100,
        "dragging the scroll thumb did not follow the pointer");
    window.handle_event(mouse_event(Type::left_button_up, {120, 170}));
    window.handle_event(mouse_event(Type::mouse_move, {120, 100}));
    check(view->scroll_value() == 100,
        "moving after the drag release kept changing the scroll");
    for (int index = 0; index < 200; ++index) {
        window.handle_event(wheel_event({100, 100}, -120));
    }
    check(view->scroll_value() == 100, "scroll did not clamp at VALUERGN maximum");

    check(window.handle_event(mouse_event(Type::right_button_down, {50, 50})),
        "right mouse down on the message list was not consumed");
    check(list_clicks == 1, "FSM_MOUSE_DOWN 2 did not dispatch OnTxtListButtonDown");
}

void test_listview_shares_chat_model_read_only() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(true, resources, bus);
    dhsh::ChatModel model;
    window.set_chat_model(&model);
    auto* view = static_cast<dhsh::ListViewEx*>(
        window.behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr && view->model() == &model,
        "LISTVIEWEX did not bind the shared chat model");
    for (int index = 0; index < 3; ++index) {
        dhsh::ChatMessage message;
        message.channel = static_cast<std::uint32_t>(index);
        message.spans = {{dhsh::ChatSpanKind::text, "m" + std::to_string(index),
            "red", {}}};
        model.append(message);
    }
    check(view->rows().size() == 3,
        "LISTVIEWEX did not see messages already in the shared model");
    dhsh::ChatMessage fourth;
    fourth.channel = 0;
    fourth.spans = {{dhsh::ChatSpanKind::text, "m3", "red", {}}};
    model.append(fourth);
    check(view->rows().size() == 4,
        "LISTVIEWEX did not observe later appends without rebinding");
    model.set_channel_filter(0);
    check(view->rows().size() == 2,
        "LISTVIEWEX did not respect the shared channel filter");
    for (int index = 0; index < 10; ++index) {
        window.handle_event(wheel_event({100, 100}, 120));
    }
    check(model.scroll_offset_lines() == 0 && model.visible_messages().size() == 2,
        "LISTVIEWEX scrolling mutated the shared chat model");
    check(model.visible_messages().front().spans.front().text == "m0",
        "LISTVIEWEX mutated the shared message text");
}

void test_win32_window_emits_utf8_text_and_ime_boundaries() {
    using Type = dhsh::WindowEvent::Type;
    std::vector<dhsh::WindowEvent> events;
    {
        dhsh::Win32Window probe(L"task7_text_probe", 320, 240,
            [&](const dhsh::WindowEvent& event) { events.push_back(event); });
        SendMessageW(probe.handle(), WM_CHAR, L'A', 0);
        SendMessageW(probe.handle(), WM_CHAR, 0xD83D, 0);
        SendMessageW(probe.handle(), WM_CHAR, 0xDE00, 0);
        SendMessageW(probe.handle(), WM_KEYDOWN, 0x41, 0);
        SendMessageW(probe.handle(), WM_KEYUP, 0x41, 0);
        SendMessageW(probe.handle(), WM_IME_STARTCOMPOSITION, 0, 0);
        SendMessageW(probe.handle(), WM_IME_COMPOSITION, 0, GCS_COMPSTR);
        SendMessageW(probe.handle(), WM_IME_ENDCOMPOSITION, 0, 0);
        SendMessageW(probe.handle(), WM_IME_STARTCOMPOSITION, 0, 0);
        SendMessageW(probe.handle(), WM_IME_COMPOSITION, 0, GCS_RESULTSTR);
        SendMessageW(probe.handle(), WM_IME_ENDCOMPOSITION, 0, 0);
    }
    bool key_down_a = false;
    bool text_a = false;
    bool text_emoji = false;
    bool ime_begin = false;
    bool ime_begin_second = false;
    bool ime_cancel = false;
    bool stray_text_from_key = false;
    for (std::size_t index = 0; index < events.size(); ++index) {
        const dhsh::WindowEvent& event = events[index];
        if (event.type == Type::key_down && event.key == 0x41) {
            key_down_a = true;
            if (index + 1 < events.size()
                && events[index + 1].type == Type::text_input) {
                stray_text_from_key = true;
            }
        }
        text_a = text_a || (event.type == Type::text_input && event.text == "A");
        text_emoji = text_emoji || (event.type == Type::text_input
            && event.text == "\xF0\x9F\x98\x80");
        if (event.type == Type::ime_begin) {
            if (ime_begin) {
                ime_begin_second = true;
            }
            ime_begin = true;
        }
        ime_cancel = ime_cancel || event.type == Type::ime_cancel;
    }
    check(key_down_a, "WM_KEYDOWN did not emit a key down event");
    check(!stray_text_from_key, "WM_KEYDOWN also emitted a text input event");
    check(text_a, "WM_CHAR did not emit UTF-8 text input");
    check(text_emoji, "surrogate pair WM_CHARs did not combine into one UTF-8 text");
    check(ime_begin && ime_begin_second, "WM_IME_STARTCOMPOSITION did not emit ime_begin");
    check(ime_cancel, "an uncommitted IME composition did not emit ime_cancel");
}

// Records send attempts so tests can prove text leaves through the single
// sink and is never echoed into the shared model as a fake success.
struct RecordingSendSink final : dhsh::ChatSendSink {
    void send_chat(std::uint32_t channel, std::string_view text) override {
        sends.emplace_back(channel, std::string(text));
    }
    std::vector<std::pair<std::uint32_t, std::string>> sends;
};

// TranslateMessage synthesizes WM_CHAR control codes for keys (CR for Enter,
// BS for Backspace, TAB, ESC). In the single-line chat edit their behavior
// lives in the WM_KEYDOWN path -- Enter sends and clears the edit -- so a
// control WM_CHAR must not become a text input: it would re-insert "\r" into
// the just-cleared buffer and the next send would carry a leading CR. The
// detached chat window already filters these in
// ScpChatWindow::translate_message; the main window must match (the field
// evidence .rea/replica_online_20261125_attempt24.console.log:114-146 shows
// key auto-repeat on the main input, where a repeat Enter would re-send).
void test_win32_window_filters_control_character_text() {
    using Type = dhsh::WindowEvent::Type;
    std::vector<dhsh::WindowEvent> events;
    {
        dhsh::Win32Window probe(L"main_chat_bar_ctrl_probe", 320, 240,
            [&](const dhsh::WindowEvent& event) { events.push_back(event); });
        SendMessageW(probe.handle(), WM_CHAR, L'A', 0);
        SendMessageW(probe.handle(), WM_CHAR, 0x0D, 0);
        SendMessageW(probe.handle(), WM_CHAR, 0x08, 0);
        SendMessageW(probe.handle(), WM_CHAR, 0x09, 0);
        SendMessageW(probe.handle(), WM_CHAR, 0x1B, 0);
        SendMessageW(probe.handle(), WM_CHAR, 0x00, 0);
    }
    bool text_a = false;
    bool control_text = false;
    for (const dhsh::WindowEvent& event : events) {
        if (event.type != Type::text_input) {
            continue;
        }
        text_a = text_a || event.text == "A";
        const unsigned char first = event.text.empty()
            ? 0 : static_cast<unsigned char>(event.text.front());
        control_text = control_text || first < 0x20;
    }
    check(text_a, "printable WM_CHAR did not emit UTF-8 text input");
    check(!control_text,
        "a control-character WM_CHAR became a text input event");
}

// End-to-end replay of the main-window input path exactly as App.cpp wires
// it: every Win32 event feeds note_key_down() on key down and then
// ScpWindow::handle_event(), at the real 800x600 client size so the bar
// bottom strip (input at client y 586..602) is reachable. Clicking the
// bottom input focuses it and typed text stays visible; the physical Enter
// sequence (WM_KEYDOWN, the TranslateMessage WM_CHAR(0x0D), WM_KEYUP) must
// send the typed text exactly once and leave the edit empty, so a held
// Enter key can never re-send.
void test_main_chat_bar_physical_enter_sequence_leaves_edit_empty() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_bar_window(resources, bus);
    RecordingSendSink sink;
    dhsh::MainChatBar bar(window, bus, sink);
    auto* edit = static_cast<dhsh::RichEdit*>(window.behavior_for("input_mes"));
    check(edit != nullptr, "input_mes RICHEDIT behavior was not registered");

    const auto deliver = [&window, &bar](const dhsh::WindowEvent& event) {
        if (event.type == dhsh::WindowEvent::Type::key_down) {
            bar.note_key_down(event.key);
        }
        window.handle_event(event);
    };
    {
        dhsh::Win32Window probe(L"main_chat_bar_enter_probe", 800, 600,
            [&](const dhsh::WindowEvent& event) { deliver(event); });
        SendMessageW(probe.handle(), WM_LBUTTONDOWN, MK_LBUTTON,
            MAKELPARAM(100, 590));
        SendMessageW(probe.handle(), WM_LBUTTONUP, 0, MAKELPARAM(100, 590));
        check(window.focused_widget() == window.find_widget("input_mes"),
            "clicking the bottom input_mes did not focus it");
        SendMessageW(probe.handle(), WM_CHAR, L'a', 0);
        SendMessageW(probe.handle(), WM_CHAR, L'b', 0);
        check(edit->text() == "ab",
            "typed text did not stay visible in the bottom input edit");
        SendMessageW(probe.handle(), WM_KEYDOWN, VK_RETURN, 0);
        SendMessageW(probe.handle(), WM_CHAR, 0x0D, 0);
        SendMessageW(probe.handle(), WM_KEYUP, VK_RETURN, 0);
    }
    check(sink.sends.size() == 1 && sink.sends.front().first == 1
            && sink.sends.front().second == "ab",
        "the physical Enter sequence did not send the typed text exactly once");
    check(edit->text().empty(),
        "the Enter WM_CHAR re-inserted a carriage return into the cleared edit");

    {
        dhsh::Win32Window probe(L"main_chat_bar_enter_probe2", 800, 600,
            [&](const dhsh::WindowEvent& event) { deliver(event); });
        SendMessageW(probe.handle(), WM_LBUTTONDOWN, MK_LBUTTON,
            MAKELPARAM(100, 590));
        SendMessageW(probe.handle(), WM_LBUTTONUP, 0, MAKELPARAM(100, 590));
        SendMessageW(probe.handle(), WM_CHAR, L'x', 0);
        SendMessageW(probe.handle(), WM_KEYDOWN, VK_RETURN, 0);
        SendMessageW(probe.handle(), WM_CHAR, 0x0D, 0);
        SendMessageW(probe.handle(), WM_KEYUP, VK_RETURN, 0);
        SendMessageW(probe.handle(), WM_KEYDOWN, VK_RETURN, 0);
        SendMessageW(probe.handle(), WM_CHAR, 0x0D, 0);
        SendMessageW(probe.handle(), WM_KEYUP, VK_RETURN, 0);
    }
    check(sink.sends.size() == 2 && sink.sends.back().second == "x",
        "a held Enter key must not re-send after the edit was cleared");
}

int count_class_windows(const wchar_t* class_name) {
    struct State {
        const wchar_t* name;
        int count;
    };
    State state{class_name, 0};
    EnumWindows([](HWND handle, LPARAM param) -> BOOL {
        auto* state = reinterpret_cast<State*>(param);
        wchar_t name[128]{};
        if (GetClassNameW(handle, name, 128) > 0 && wcscmp(name, state->name) == 0) {
            ++state->count;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&state));
    return state.count;
}

std::unique_ptr<dhsh::ScpChatWindow> make_chat_window(MapResources& resources,
    dhsh::ChatModel& model, dhsh::ChatSendSink& sink, int x, int y, int w, int h,
    bool local_preview = false) {
    resources.add("ui/main/chatmain.scp", chatmain_source(false));
    resources.add("chat/chatskin/skin0.tga", std::string(8, '\0'));
    return std::make_unique<dhsh::ScpChatWindow>(resources, "ui/main/chatmain.scp",
        model, sink, x, y, w, h, local_preview);
}

void click_client(HWND handle, int x, int y) {
    SendMessageW(handle, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
    SendMessageW(handle, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
}

// The physical wheel message carries screen coordinates; translate them
// exactly like the window proc does so the point lands where requested.
void wheel_client(HWND handle, int x, int y, int delta) {
    POINT point{x, y};
    ClientToScreen(handle, &point);
    SendMessageW(handle, WM_MOUSEWHEEL, MAKEWPARAM(0, delta),
        MAKELPARAM(static_cast<std::int16_t>(point.x),
            static_cast<std::int16_t>(point.y)));
}

void paint_client(HWND handle) {
    SendMessageW(handle, WM_PAINT, 0, 0);
}

void test_chat_main_layout_matches_native_geometry_at_549x590() {
    // 549x590 is the measured runtime client area of the original detached
    // window; Layout receives (cw, ch-28) and never scales the SCP tree.
    const dhsh::ChatMainLayout layout =
        dhsh::layout_chat_main(549, 590, 3, 20, 20, 28, false);
    check(layout.client_width == 549 && layout.client_height == 590,
        "layout must keep the runtime client size it was given");
    check(layout.content_height == 562,
        "Layout input height must be ch-28 (FUN_00401970 -> FSChatMain::Layout)");
    check(layout.switch_offset_y == 23,
        "dy must be switchbtn top+height (3+20), not a scaled value");
    check(layout.all_buttons == dhsh::LogicalRect{0, 542, 549, 20},
        "allbtn must be moved to the absolute bottom row y=H-bottom+dy=542");
    check(layout.message_list == dhsh::LogicalRect{0, 23, 549, 519},
        "message list must fill (0, dy, cw, H-dy-bottom)");
    check(layout.message_text_width == 545,
        "list text width must be cw-4 (right inset)");
    check(!layout.input_bar_visible,
        "detached layout must hide the input row like the original");
}

void test_chat_main_layout_second_size_proves_absolute_rows() {
    // A second size must recompute the same absolute formulas; proportional
    // scaling of the 549x590 rows would land elsewhere.
    const dhsh::ChatMainLayout compact =
        dhsh::layout_chat_main(400, 300, 3, 20, 20, 28, false);
    check(compact.content_height == 272 && compact.switch_offset_y == 23
            && compact.all_buttons == dhsh::LogicalRect{0, 252, 400, 20}
            && compact.message_list == dhsh::LogicalRect{0, 23, 400, 229}
            && compact.message_text_width == 396,
        "400x300 must recompute absolute rows (y=ch-28-20=252; scaling would give ~275)");

    const dhsh::ChatMainLayout attached =
        dhsh::layout_chat_main(549, 590, 3, 20, 20, 28, true);
    check(attached.input_bar_visible
            && attached.input_bar == dhsh::LogicalRect{0, 534, 549, 28}
            && attached.all_buttons == dhsh::LogicalRect{0, 514, 549, 20}
            && attached.message_list == dhsh::LogicalRect{0, 23, 549, 491},
        "attached layout must stack list, allbtn and input bar by the same H=ch-28 formula");
    check(attached.message_list.y + attached.message_list.height
            == attached.all_buttons.y
            && attached.all_buttons.y + attached.all_buttons.height
            == attached.input_bar.y
            && attached.input_bar.y + attached.input_bar.height
            == attached.content_height,
        "attached rows must stack exactly without gaps or overlaps");
}

void test_chat_window_native_layout_skin_frame_and_close_behavior() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    auto window = make_chat_window(resources, model, sink, 60, 60, 549, 590);
    const HWND handle = window->handle();
    check(handle != nullptr, "chat window was not created");
    const dhsh::ScpWindow* ui = window->ui();
    check(ui != nullptr, "chat window must expose its SCP UI for inspection");

    const dhsh::Widget* strip = ui->find_widget("chatmain_switchbtn");
    check(strip != nullptr && strip->bounds() == dhsh::LogicalRect{3, 3, 637, 20},
        "switch strip must keep its SCP origin: source x=3 stays 3 (no scaling)");
    const dhsh::Widget* list = ui->find_widget("chatmain_txtlst_msg");
    check(list != nullptr && list->bounds() == dhsh::LogicalRect{0, 23, 549, 519},
        "message list must be laid out at (0,23,cw,H-dy-bottom) in native units");
    check(list != nullptr && list->client_rect().has_value()
            && *list->client_rect() == dhsh::LogicalRect{1, 0, 545, 519},
        "list client rect must give the evidenced (1,dy) origin with cw-4 text width");
    const dhsh::Widget* allbtn = ui->find_widget("chatmain_allbtn");
    check(allbtn != nullptr && allbtn->bounds() == dhsh::LogicalRect{0, 542, 549, 20},
        "allbtn must move to the absolute bottom row (0,542,cw,20)");
    const dhsh::Widget* stop = ui->find_widget("chatmain_stop");
    check(stop != nullptr && stop->bounds() == dhsh::LogicalRect{23, 542, 24, 18},
        "allbtn children must move with the row: (23,0) -> (23,542)");
    const dhsh::Widget* bar = ui->find_widget("chatmain_barwnd");
    check(bar != nullptr && !bar->visible(),
        "detached chat window must hide the input row like the original");
    const dhsh::Widget* edit = ui->find_widget("chatmain_input_mes");
    check(edit != nullptr && edit->supported() && !edit->visible(),
        "input edit stays supported but hidden in detached mode");

    RECT client_rect{};
    RECT window_rect{};
    GetClientRect(handle, &client_rect);
    GetWindowRect(handle, &window_rect);
    check(client_rect.right - client_rect.left == 549
            && client_rect.bottom - client_rect.top == 590,
        "client area must stay 549x590");
    check(window_rect.right - window_rect.left == 565
            && window_rect.bottom - window_rect.top == 629,
        "frame must be 565x629 like the original (caption + thick frame)");
    const LONG style = GetWindowLongW(handle, GWL_STYLE);
    check((style & WS_SYSMENU) == 0 && (style & WS_CAPTION) != 0
            && (style & WS_THICKFRAME) != 0,
        "chat window must have no WS_SYSMENU (no X button) but keep caption+thickframe");
    const LONG ex_style = GetWindowLongW(handle, GWL_EXSTYLE);
    check((ex_style & WS_EX_WINDOWEDGE) != 0,
        "chat window must keep the WS_EX_WINDOWEDGE border");

    std::size_t skin0_reads = 0;
    std::size_t skin2_reads = 0;
    for (const std::string& read : resources.reads) {
        skin0_reads += read == "chat/chatskin/skin0.tga" ? 1 : 0;
        skin2_reads += read.find("skin2") != std::string::npos ? 1 : 0;
    }
    check(skin0_reads == 1, "skin0 must be requested exactly once");
    check(skin2_reads == 0, "the new-version client must never request skin2");

    SendMessageW(handle, WM_CLOSE, 0, 0);
    check(!window->closed() && IsWindow(handle),
        "WM_CLOSE must not close the chat window (the original has no close path)");
}

void test_chat_window_resize_recomputes_absolute_layout() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    auto window = make_chat_window(resources, model, sink, 60, 60, 549, 590);
    const HWND handle = window->handle();
    RECT target{0, 0, 400, 300};
    AdjustWindowRectEx(&target, GetWindowLongW(handle, GWL_STYLE), FALSE,
        GetWindowLongW(handle, GWL_EXSTYLE));
    SetWindowPos(handle, nullptr, 60, 60, target.right - target.left,
        target.bottom - target.top, SWP_NOZORDER | SWP_NOACTIVATE);
    const dhsh::ScpWindow* ui = window->ui();
    check(ui->find_widget("chatmain_allbtn")->bounds()
            == dhsh::LogicalRect{0, 252, 400, 20},
        "resizing to 400x300 must move allbtn to y=ch-28-20=252");
    check(ui->find_widget("chatmain_switchbtn")->bounds()
            == dhsh::LogicalRect{3, 3, 637, 20},
        "resizing must not move the switch strip: source x=3 stays 3");
    check(ui->find_widget("chatmain_txtlst_msg")->bounds()
            == dhsh::LogicalRect{0, 23, 400, 229},
        "resizing must recompute the list rect natively (no scale factor)");
}

void test_chat_window_shares_model_and_filter_preserves_history() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    auto window = make_chat_window(resources, model, sink, 60, 60, 549, 590);
    auto* view = static_cast<dhsh::ListViewEx*>(
        window->ui()->behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr && view->model() == &model,
        "chat window must bind the shared chat model without copying history");
    const auto append = [&](std::uint32_t channel, const std::string& text) {
        dhsh::ChatMessage message;
        message.channel = channel;
        message.spans = {{dhsh::ChatSpanKind::text, text, "red", {}}};
        model.append(std::move(message));
    };
    append(0, "a");
    append(5, "b");
    append(9, "c");
    check(view->rows().size() == 3, "shared appends must reach the chat list");
    // World filter through the real top-strip button (abs x=98..122, y=3..21).
    click_client(window->handle(), 105, 12);
    check(view->rows().size() == 1,
        "world filter button must show only world messages");
    // Back to "all" through the first strip button (abs x=3..27).
    click_client(window->handle(), 10, 12);
    check(view->rows().size() == 3,
        "filter changes must keep history: all messages return");
}

void test_chat_window_pause_appends_without_jump_and_resume_returns() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    auto window = make_chat_window(resources, model, sink, 60, 60, 549, 590);
    const HWND handle = window->handle();
    const auto append = [&](const std::string& text) {
        dhsh::ChatMessage message;
        message.channel = 5;
        message.spans = {{dhsh::ChatSpanKind::text, text, "red", {}}};
        model.append(std::move(message));
    };
    for (int index = 0; index < 40; ++index) {
        append(std::string(80, static_cast<char>('a' + index % 26)));
    }
    auto* view = static_cast<dhsh::ListViewEx*>(
        window->ui()->behavior_for("chatmain_txtlst_msg"));
    paint_client(handle);
    check(view->first_visible_row() == view->bottom_first_row()
            && view->first_visible_row() > 0,
        "auto-scroll must pin the view to the newest message");
    // Pause through the stop button (abs x=23..47, y=542..560).
    click_client(handle, 35, 551);
    check(!model.auto_scroll(), "stop button must pause auto-scroll");
    const std::size_t paused_first = view->first_visible_row();
    for (int index = 0; index < 5; ++index) {
        append(std::string(80, 'z'));
    }
    paint_client(handle);
    check(view->first_visible_row() == paused_first,
        "appending while paused must not jump the view");
    check(window->ui()->find_widget("chatmain_stop")->visible() == false
            && window->ui()->find_widget("chatmain_stop2")->visible(),
        "pausing must swap the stop buttons like the original");
    // Resume through stop2, which occupies the same spot while paused.
    click_client(handle, 35, 551);
    check(model.auto_scroll(), "stop2 button must resume auto-scroll");
    paint_client(handle);
    check(view->first_visible_row() == view->bottom_first_row()
            && view->first_visible_row() > paused_first,
        "resuming must return the view to the newest message");
}

// Auto-scroll must keep pinning the newest message once the wrapped history
// grows past the SCROLL VALUERGN span (the real chatmain declares 10..100,
// span 90): the maximum scroll value is the bottom endpoint, so the first
// visible row must follow bottom_first_row() instead of stopping "span rows
// down" from the top.
void test_chat_window_auto_scroll_reaches_bottom_past_range_span() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    auto window = make_chat_window(resources, model, sink, 60, 60, 549, 590);
    const HWND handle = window->handle();
    auto* view = static_cast<dhsh::ListViewEx*>(
        window->ui()->behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr, "LISTVIEWEX behavior was not registered");
    const int span = view->scroll_range().max - view->scroll_range().min;
    // ChatModel caps history at 200 messages; one short message per visual
    // row pushes the bottom first row well past the 90-row virtual range.
    for (int index = 0;
            index < static_cast<int>(dhsh::ChatModel::max_messages); ++index) {
        dhsh::ChatMessage message;
        message.channel = 5;
        message.spans = {{dhsh::ChatSpanKind::text, "m" + std::to_string(index),
            "red", {}}};
        model.append(std::move(message));
    }
    check(view->rows().size() == dhsh::ChatModel::max_messages,
        "short messages must each occupy exactly one visual row");
    check(view->bottom_first_row() > static_cast<std::size_t>(span),
        "fixture must push the bottom first row past the VALUERGN span");
    paint_client(handle);
    check(view->first_visible_row() == view->bottom_first_row(),
        "auto-scroll past the VALUERGN span must pin the first row to the bottom");
}

// Fills the shared model to the 200-message cap with one-row messages and
// paints once, returning the pinned bottom first row (past the VALUERGN span).
std::size_t paint_to_bottom(dhsh::ChatModel& model, HWND handle,
    dhsh::ListViewEx* view) {
    for (int index = 0;
            index < static_cast<int>(dhsh::ChatModel::max_messages); ++index) {
        dhsh::ChatMessage message;
        message.channel = 5;
        message.spans = {{dhsh::ChatSpanKind::text, "m" + std::to_string(index),
            "red", {}}};
        model.append(std::move(message));
    }
    paint_client(handle);
    const std::size_t bottom = view->bottom_first_row();
    const int span = view->scroll_range().max - view->scroll_range().min;
    check(bottom > static_cast<std::size_t>(span),
        "fixture must push the bottom first row past the VALUERGN span");
    check(view->first_visible_row() == bottom,
        "auto-scroll must pin the view to the bottom first");
    return bottom;
}

// Leaving the bottom through the real paging button must work even when the
// history outgrows the SCROLL VALUERGN span: the visual row target and the
// virtual scroll value must not clamp each other back onto the bottom.
void test_chat_window_up_button_leaves_bottom_by_one_row() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    auto window = make_chat_window(resources, model, sink, 60, 60, 549, 590);
    const HWND handle = window->handle();
    auto* view = static_cast<dhsh::ListViewEx*>(
        window->ui()->behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr, "LISTVIEWEX behavior was not registered");
    const std::size_t bottom = paint_to_bottom(model, handle, view);
    // Click the declared center of chat_btnup (computed from its SCP bounds,
    // not a hand-picked pixel).
    const dhsh::LogicalRect up = window->ui()->find_widget("chat_btnup")->bounds();
    click_client(handle, up.x + up.width / 2, up.y + up.height / 2);
    check(!model.auto_scroll(), "chat_btnup must pause auto-scroll");
    check(view->first_visible_row() == bottom - 1,
        "chat_btnup from the bottom must move exactly one row toward older content");
    paint_client(handle);
    check(view->first_visible_row() == bottom - 1,
        "pausing must keep the one-row-up position across paints");
}

// One wheel notch up from the auto-scrolled bottom must move the view
// exactly one row toward older content, not land on the raw virtual offset
// (row 90 of the 10..100 VALUERGN) far above the true bottom; one notch
// down must return to the bottom.
void test_chat_window_wheel_steps_one_row_off_the_bottom() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    auto window = make_chat_window(resources, model, sink, 60, 60, 549, 590);
    const HWND handle = window->handle();
    auto* view = static_cast<dhsh::ListViewEx*>(
        window->ui()->behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr, "LISTVIEWEX behavior was not registered");
    const std::size_t bottom = paint_to_bottom(model, handle, view);
    wheel_client(handle, 100, 100, 120);
    check(!model.auto_scroll(), "wheel up must pause auto-scroll");
    check(view->first_visible_row() == bottom - 1,
        "one wheel notch up from the bottom must move exactly one row");
    wheel_client(handle, 100, 100, -120);
    check(view->first_visible_row() == bottom,
        "one wheel notch down must return to the bottom");
}

// Repeated chat_btnup/chat_btndown paging must move exactly one visual row
// per click in both directions, even with far more rows than the SCROLL
// VALUERGN can address: the actual row position is the authoritative state
// and must not be re-quantized through the virtual scroll value on every
// click (91 virtual values cannot name 173 row positions exactly).
void test_chat_window_repeated_paging_steps_one_row() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    auto window = make_chat_window(resources, model, sink, 60, 60, 549, 590);
    const HWND handle = window->handle();
    auto* view = static_cast<dhsh::ListViewEx*>(
        window->ui()->behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr, "LISTVIEWEX behavior was not registered");
    const std::size_t bottom = paint_to_bottom(model, handle, view);
    const dhsh::LogicalRect up = window->ui()->find_widget("chat_btnup")->bounds();
    const dhsh::LogicalRect down =
        window->ui()->find_widget("chat_btndown")->bounds();
    const auto click_up = [&] {
        click_client(handle, up.x + up.width / 2, up.y + up.height / 2);
    };
    const auto click_down = [&] {
        click_client(handle, down.x + down.width / 2, down.y + down.height / 2);
    };
    for (int step = 1; step <= 4; ++step) {
        click_up();
        check(view->first_visible_row() == bottom - static_cast<std::size_t>(step),
            "each chat_btnup click must move exactly one row toward older content");
    }
    for (int step = 3; step >= 0; --step) {
        click_down();
        check(view->first_visible_row() == bottom - static_cast<std::size_t>(step),
            "each chat_btndown click must move exactly one row toward newer content");
    }
    check(view->first_visible_row() == bottom,
        "paging down must be able to return to the exact bottom");
}

void test_chat_window_input_enters_through_the_single_sink_without_fake_success() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    auto window = make_chat_window(resources, model, sink, 60, 60, 549, 590);
    const HWND handle = window->handle();
    window->set_attached(true);
    check(window->ui()->find_widget("chatmain_barwnd")->visible(),
        "attached mode must show the input row");
    auto* edit = static_cast<dhsh::RichEdit*>(
        window->ui()->behavior_for("chatmain_input_mes"));
    check(edit != nullptr, "input edit behavior was not registered");
    // The edit sits at (56,538,300,16) once the bar row is shown.
    click_client(handle, 100, 545);
    SendMessageW(handle, WM_CHAR, L'h', 0);
    SendMessageW(handle, WM_CHAR, L'i', 0);
    check(edit->text() == "hi", "typed text must reach the focused edit");
    SendMessageW(handle, WM_KEYDOWN, VK_RETURN, 0);
    check(sink.sends.size() == 1 && sink.sends.front().second == "hi",
        "Enter must send the edit text through the single sink exactly once");
    check(sink.sends.front().first == 1,
        "the default send channel must be 当前 (current, channel 1)");
    check(edit->text().empty(), "a completed send must clear the edit");
    check(model.visible_messages().empty(),
        "sending must not echo into the shared model as a fake success");
    // The combo selection drives the send channel (world = index 4).
    auto* combo = static_cast<dhsh::ComboBox*>(
        window->ui()->behavior_for("chatmain_txtlstchanel"));
    check(combo != nullptr, "channel combo behavior was not registered");
    check(combo->select(4), "world combo item must be selectable");
    window->messages().dispatch({"chatmain_txtlstchanel", "FSM_COMBOBOX_SELECTED",
        -1, "OnChannelSel", "chatmain.scp"});
    check(window->selected_channel() == 5,
        "combo selection must set the evidenced world channel 5");
    SendMessageW(handle, WM_CHAR, L'x', 0);
    SendMessageW(handle, WM_KEYDOWN, VK_RETURN, 0);
    check(sink.sends.size() == 2 && sink.sends.back().first == 5,
        "subsequent sends must use the combo-selected channel");
}

void test_chat_window_switch_button_toggles_attached_without_new_window() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    const int baseline =
        count_class_windows(dhsh::ScpChatWindow::kClassName);
    auto window = make_chat_window(resources, model, sink, 60, 60, 549, 590);
    int switches = 0;
    window->set_on_switch([&switches] { ++switches; });
    check(!window->attached(), "a new chat window must start detached");
    // chatmain_switch is the first allbtn button: y=542 detached, y=514
    // attached (the row stacks above the input bar). Click where it is.
    click_client(window->handle(), 12, 551);
    check(switches == 1 && window->attached(),
        "chatmain_switch must toggle attached mode and report the switch");
    check(window->ui()->find_widget("chatmain_barwnd")->visible(),
        "attached mode must reveal the input row");
    click_client(window->handle(), 12, 523);
    check(switches == 2 && !window->attached(),
        "a second click must toggle back to detached");
    check(!window->ui()->find_widget("chatmain_barwnd")->visible(),
        "detached mode must hide the input row again");
    click_client(window->handle(), 12, 551);
    check(switches == 3 && window->attached(),
        "repeated switch clicks must keep toggling idempotently");
    check(count_class_windows(dhsh::ScpChatWindow::kClassName) == baseline + 1,
        "switch clicks must never create additional Win32 windows");
}

void test_chat_window_host_toggle_is_idempotent_and_leaks_no_window() {
    const int baseline = count_class_windows(dhsh::ScpChatWindow::kClassName);
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    int creates = 0;
    {
        dhsh::ChatWindowHost host([&]() {
            ++creates;
            return make_chat_window(resources, model, sink, 60, 60, 549, 590);
        });
        host.toggle();
        check(creates == 1 && host.visible(),
            "the first toggle must create and show the chat window");
        host.toggle();
        check(creates == 1 && !host.visible(),
            "the second toggle must hide the same window");
        host.toggle();
        check(creates == 1 && host.visible(),
            "the third toggle must show the same window again");
        host.toggle();
        host.toggle();
        host.toggle();
        check(creates == 1,
            "repeated toggles must never recreate the window");
        check(count_class_windows(dhsh::ScpChatWindow::kClassName)
                == baseline + 1,
            "exactly one chat window may exist while the host is alive");
    }
    check(count_class_windows(dhsh::ScpChatWindow::kClassName) == baseline,
        "destroying the host must destroy its Win32 window");
}

// Hiding the detached window while the pause buttons are swapped and
// showing it again must restore the SCP-declared visibility (the HIDE=1
// stop2 button stays hidden); a forced subtree-wide "visible" would leak
// the paused button back onto the bottom row.
void test_chat_window_hide_show_keeps_runtime_state() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    dhsh::ChatWindowHost host([&]() {
        return make_chat_window(resources, model, sink, 60, 60, 549, 590);
    });
    host.toggle();
    const HWND handle = host.window()->handle();
    const auto state = [&]() {
        return std::string("stop=")
            + (host.window()->ui()->find_widget("chatmain_stop")->visible() ? "V" : "h")
            + " stop2="
            + (host.window()->ui()->find_widget("chatmain_stop2")->visible() ? "V" : "h")
            + " bar="
            + (host.window()->ui()->find_widget("chatmain_barwnd")->visible() ? "V" : "h")
            + " list="
            + (host.window()->ui()->find_widget("chatmain_txtlst_msg")->visible() ? "V" : "h");
    };
    click_client(handle, 35, 551); // pause: stop hides, stop2 shows
    check(!host.window()->ui()->find_widget("chatmain_stop")->visible()
            && host.window()->ui()->find_widget("chatmain_stop2")->visible(),
        "pausing must swap the stop buttons first");
    host.toggle(); // hide
    host.toggle(); // show again
    check(host.window()->ui()->find_widget("chatmain_stop2")->visible()
            && !host.window()->ui()->find_widget("chatmain_stop")->visible(),
        ("the paused stop2 button keeps its runtime state across hide/show ("
            + state() + ")").c_str());
    check(!host.window()->ui()->find_widget("chatmain_barwnd")->visible(),
        ("hide/show must keep the detached input row hidden (" + state() + ")").c_str());
    dhsh::ChatMessage message;
    message.channel = 5;
    message.spans = {{dhsh::ChatSpanKind::text, "hello", "red", {}}};
    model.append(std::move(message));
    auto* view = static_cast<dhsh::ListViewEx*>(
        host.window()->ui()->behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr && view->rows().size() == 1,
        "the shared model history must still render after hide/show");
    check(host.window()->ui()->find_widget("chatmain_txtlst_msg")->visible(),
        ("the message list must stay visible across hide/show (" + state() + ")").c_str());
}

// Scrolled views must rebase rows into the content clip: rows carry their
// absolute layout offset, and drawing them as-is pushes every row below the
// first visible one outside the clip (nothing renders once the auto-roll or
// the user scrolls past the first page).
void test_listview_rows_rebase_into_view_when_scrolled() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(true, resources, bus);
    dhsh::ChatModel model;
    window.set_chat_model(&model);
    auto* view = static_cast<dhsh::ListViewEx*>(
        window.behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr, "LISTVIEWEX behavior was not registered");
    for (int index = 0; index < 60; ++index) {
        dhsh::ChatMessage message;
        message.channel = 5;
        message.spans = {{dhsh::ChatSpanKind::text,
            std::string(60, static_cast<char>('a' + index % 26)), "red", {}}};
        model.append(std::move(message));
    }
    check(view->rows().size() > view->visible_row_capacity(),
        "fixture must produce more rows than one page");
    const int bottom = static_cast<int>(
        view->rows().size() - view->visible_row_capacity());
    view->set_scroll_value(view->scroll_range().min + std::max(0, bottom));
    const std::size_t first = view->first_visible_row();
    check(first > 0 && first + view->visible_row_capacity() <= view->rows().size(),
        "scrolling to the bottom must move the first row without passing the end");

    dhsh::SoftwareRenderer renderer(700, 600);
    check(window.render(renderer), "scrolled chat rows did not render");
    const dhsh::Image& target = renderer.target();
    int text_pixels = 0;
    int first_text_y = -1;
    // Scan only the message-list band: the fixture's allbtn row renders its
    // button images lower down and must not satisfy this assertion.
    for (int y = 23; y < 460 && first_text_y < 0; ++y) {
        for (int x = 1; x < 546; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * 700 + x) * 4;
            if (target.rgba[offset + 3] != std::byte{0}) {
                first_text_y = y;
                break;
            }
        }
    }
    for (int y = 23; y < 460; ++y) {
        for (int x = 1; x < 546; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * 700 + x) * 4;
            if (target.rgba[offset + 3] != std::byte{0}) {
                ++text_pixels;
            }
        }
    }
    check(text_pixels > 0,
        "rows scrolled past the first page must still render inside the clip");
    check(first_text_y >= 23 && first_text_y < 23 + 40,
        "the first visible row must start at the content top, not its absolute offset");
}

// The first visible row must never pass the last visible page: (a) the
// wheel only honors the parsed VALUERGN, so with few rows scrolling down
// clamps scroll_value at the range maximum while the row offset runs past
// the end; (b) a paused (auto-scroll off) view keeps its offset when the
// channel filter shrinks the row count below it. Both must still show the
// last visible page instead of going blank.
void test_listview_first_row_clamps_to_last_visible_page() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(true, resources, bus);
    dhsh::ChatModel model;
    window.set_chat_model(&model);
    auto* view = static_cast<dhsh::ListViewEx*>(
        window.behavior_for("chatmain_txtlst_msg"));
    check(view != nullptr, "LISTVIEWEX behavior was not registered");
    const auto band_pixels = [&]() {
        dhsh::SoftwareRenderer renderer(700, 600);
        window.render(renderer);
        const dhsh::Image& target = renderer.target();
        int pixels = 0;
        for (int y = 23; y < 460; ++y) {
            for (int x = 1; x < 546; ++x) {
                if (target.rgba[(static_cast<std::size_t>(y) * 700 + x) * 4 + 3]
                        != std::byte{0}) {
                    ++pixels;
                }
            }
        }
        return pixels;
    };
    const auto append = [&](std::uint32_t channel, const std::string& text) {
        dhsh::ChatMessage message;
        message.channel = channel;
        message.spans = {{dhsh::ChatSpanKind::text, text, "red", {}}};
        model.append(std::move(message));
    };

    // (a) Fewer rows than a page: wheel down to the VALUERGN maximum must
    // not push the first row past the content.
    append(5, "one");
    append(5, "two");
    append(5, "three");
    check(view->rows().size() < view->visible_row_capacity(),
        "fixture must start with less than one page of rows");
    for (int index = 0; index < 120; ++index) {
        window.handle_event(wheel_event({100, 100}, -120));
    }
    check(view->scroll_value() == view->scroll_range().max,
        "wheel down must reach the VALUERGN maximum");
    check(view->first_visible_row() == 0,
        "first row must clamp to the last visible page, not past the end");
    check(band_pixels() > 0,
        "scrolling past a short history must not blank the view");

    // (b) Paused view at an offset, then a filter that leaves fewer rows.
    for (int index = 0; index < 40; ++index) {
        append(5, std::string(80, static_cast<char>('a' + index % 26)));
    }
    append(9, "lonely other-channel line");
    check(view->rows().size() > view->visible_row_capacity(),
        "fixture must grow beyond one page");
    model.set_auto_scroll(false);
    const int span = view->scroll_range().max - view->scroll_range().min;
    view->set_scroll_value(view->scroll_range().min
        + std::min(12, span));
    check(view->first_visible_row() > 0,
        "the paused view must hold a non-zero first row");
    model.set_channel_filter(9);
    // Filter applied: only the single channel-9 message remains.
    check(view->rows().size() == 1,
        "filter must shrink below one page");
    check(view->first_visible_row() == 0,
        "first row must follow the shrunk content while paused");
    check(band_pixels() > 0,
        "a paused view must not go blank when the filter shrinks the rows");
    model.set_channel_filter(std::nullopt);
}

// The physical Enter sequence is WM_KEYDOWN, then TranslateMessage's
// WM_CHAR(0x0D), then WM_KEYUP. The key down sends and clears the edit; an
// unfiltered WM_CHAR would re-insert CR into the cleared buffer, so the
// next send carries a leading CR and key auto-repeat can re-send. Backspace
// has the same physical shape (its control WM_CHAR must not pollute either).
void test_chat_window_physical_enter_sequence_leaves_edit_empty() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    auto window = make_chat_window(resources, model, sink, 60, 60, 549, 590);
    const HWND handle = window->handle();
    window->set_attached(true);
    auto* edit = static_cast<dhsh::RichEdit*>(
        window->ui()->behavior_for("chatmain_input_mes"));
    check(edit != nullptr, "input edit behavior was not registered");
    click_client(handle, 100, 545); // focus the input edit

    SendMessageW(handle, WM_CHAR, L'a', 0);
    SendMessageW(handle, WM_KEYDOWN, VK_RETURN, 0);
    SendMessageW(handle, WM_CHAR, 0x0D, 0);
    SendMessageW(handle, WM_KEYUP, VK_RETURN, 0);
    check(sink.sends.size() == 1 && sink.sends.front().second == "a",
        "the physical Enter sequence must send the typed text exactly once");
    check(edit->text().empty(),
        "the Enter WM_CHAR must not leave a carriage return in the edit");

    SendMessageW(handle, WM_CHAR, L'b', 0);
    SendMessageW(handle, WM_KEYDOWN, VK_RETURN, 0);
    SendMessageW(handle, WM_CHAR, 0x0D, 0);
    SendMessageW(handle, WM_KEYUP, VK_RETURN, 0);
    check(sink.sends.size() == 2 && sink.sends.back().second == "b",
        "the second physical Enter must send only the new text, without a leading CR");

    SendMessageW(handle, WM_CHAR, L'c', 0);
    SendMessageW(handle, WM_KEYDOWN, VK_BACK, 0);
    SendMessageW(handle, WM_CHAR, 0x08, 0);
    SendMessageW(handle, WM_KEYUP, VK_BACK, 0);
    check(edit->text().empty(),
        "the Backspace WM_CHAR must not insert a control byte into the edit");
    SendMessageW(handle, WM_CHAR, L'd', 0);
    SendMessageW(handle, WM_KEYDOWN, VK_RETURN, 0);
    SendMessageW(handle, WM_CHAR, 0x0D, 0);
    SendMessageW(handle, WM_KEYUP, VK_RETURN, 0);
    check(sink.sends.size() == 3 && sink.sends.back().second == "d",
        "text edited after Backspace must send cleanly");
}

// Records send attempts so tests can prove text leaves through the single
// sink and is never echoed into the shared model as a fake success.
// The main HUD chat bar (ui/main/bar.scp) is the on-screen counterpart of
// the detached chat window input row: clicking input_mes focuses it, typed
// text stays in the edit, and Enter must send the text through the single
// ChatSendSink and clear the edit. Before the MainChatBar bindings existed,
// the real client logged "Unsupported API: control=input_mes code=OnChatInput"
// on every key down and Enter never reached the sink (field evidence:
// .rea/replica_online_20261125_attempt24.console.log:114-146).
void test_main_chat_bar_enter_sends_through_sink_and_clears() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_bar_window(resources, bus);
    RecordingSendSink sink;
    dhsh::MainChatBar bar(window, bus, sink);
    auto* edit = static_cast<dhsh::RichEdit*>(window.behavior_for("input_mes"));
    check(edit != nullptr, "input_mes RICHEDIT behavior was not registered");
    using Type = dhsh::WindowEvent::Type;

    // The 800x600 bottom strip: barwnd sits at (0,582) and input_mes is at
    // client (56,586,300,16). Clicking anywhere on the visible input row
    // (here x=100, y=590) must focus it.
    window.handle_event(mouse_event(Type::left_button_down, {100, 590}));
    window.handle_event(mouse_event(Type::left_button_up, {100, 590}));
    check(window.focused_widget() == window.find_widget("input_mes"),
        "clicking input_mes did not focus it");
    window.handle_event(text_event("hello"));
    check(edit->text() == "hello",
        "typed text did not stay visible in the input edit");

    bar.note_key_down(VK_RETURN);
    window.handle_event(key_event(VK_RETURN));
    check(sink.sends.size() == 1 && sink.sends.front().first == 1
            && sink.sends.front().second == "hello",
        "Enter on the focused input did not send its text once through the sink");
    check(edit->text().empty(), "Enter did not clear the input edit");
    check(bus.diagnostics().empty(),
        "the OnChatInput message was still dispatched without a subscriber: "
            + (bus.diagnostics().empty() ? std::string() : bus.diagnostics().front()));

    // The send must not fire twice on the physical key sequence (key repeat
    // or the Enter WM_CHAR) and must stay silent for other keys / empty text.
    bar.note_key_down(VK_RETURN);
    window.handle_event(key_event(VK_RETURN));
    check(sink.sends.size() == 1,
        "Enter on an empty edit must not send");
    window.handle_event(text_event("x"));
    bar.note_key_down(VK_LEFT);
    window.handle_event(key_event(VK_LEFT));
    check(sink.sends.size() == 1 && edit->text() == "x",
        "a non-Enter key down must not send");
    bar.note_key_down(VK_RETURN);
    window.handle_event(key_event(VK_RETURN));
    check(sink.sends.size() == 2 && sink.sends.back().second == "x",
        "Enter after editing must send only the new text");
}

// Original 1.50.35 client screenshot .rea/original_dynamic_main_client_20261125.png
// provides runtime evidence missing from the older PAK declarations. Its known
// input sample "test111" has a compact 39x8 dark-ink core, rather than the
// much larger Microsoft YaHei UI 14 raster used by the initial clone. The
// generic rasterizer must therefore use the small native-style default font;
// this test deliberately contains no channel label or widget-name special case.
void test_original_runtime_default_text_is_small_native_font() {
    const dhsh::LogicalRect bounds{0, 0, 300, 16};
    const dhsh::Image image = dhsh::rasterize_text_image(
        "test111", bounds, bounds, RGB(0, 0, 0));
    int left = bounds.width;
    int top = bounds.height;
    int right = -1;
    int bottom = -1;
    for (int y = 0; y < bounds.height; ++y) {
        for (int x = 0; x < bounds.width; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * bounds.width + x) * 4;
            if (std::to_integer<unsigned char>(image.rgba[offset + 3]) < 128) {
                continue;
            }
            left = std::min(left, x);
            top = std::min(top, y);
            right = std::max(right, x);
            bottom = std::max(bottom, y);
        }
    }
    check(right >= left && bottom >= top,
        "the original-style ASCII text sample did not rasterize");
    const int width = right - left + 1;
    const int height = bottom - top + 1;
    check(width >= 35 && width <= 43 && height <= 10,
        "generic default text does not match the original small-font metrics: "
        "width=" + std::to_string(width) + " height=" + std::to_string(height));
}

// The original popup's nine rows are 18 px apart and grow upwards from the
// declared CLIENTRECT bottom: the first text origin is y=422 (ink near 424),
// not y=444 from dividing the old 140 px declaration into nine equal rows.
// This is a generic TXTLIST layout rule; the expected geometry comes only from
// RECT, CLIENTRECT, item count and the observed native row height.
void test_original_runtime_txtlist_rows_are_bottom_anchored() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_bar_window(resources, bus);
    auto* combo = static_cast<dhsh::ComboBox*>(
        window.behavior_for("bar_txtlstchanel"));
    check(combo != nullptr, "channel combo behavior missing for TXTLIST layout");
    check(combo->item_area() == dhsh::LogicalRect{23, 422, 26, 162},
        "TXTLIST must use nine 18px rows anchored to the CLIENTRECT bottom");
    check(combo->item_at({30, 424}) == std::optional<std::size_t>{0}
            && combo->item_at({30, 502}) == std::optional<std::size_t>{4}
            && combo->item_at({30, 568}) == std::optional<std::size_t>{8},
        "bottom-anchored TXTLIST rows do not hit-test at original coordinates");
}

// Physical path for the bar channel combo, mirroring the original 1.50.35
// runtime at 800x600: clicking the SCP-declared channel BUTTON fixedpart
// (bar_btnchanel, client 20,584,32,30) opens the menu above the bar
// (.rea/original_main_channels_20261125.png), clicking the 世界 row selects
// it through FSM_COMBOBOX_SELECTED OnChannelSel, the label on the EDIT
// fixedpart updates to 世界, and the unsent input text is preserved without
// auto-sending (.rea/original_main_world_selected_20261125.png). The next
// Enter then sends on channel 5; the same physical path back to 当前 sends
// on channel 1.
void test_main_chat_bar_channel_combo_physical_click() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_bar_window(resources, bus);
    RecordingSendSink sink;
    dhsh::MainChatBar bar(window, bus, sink);
    auto* combo = static_cast<dhsh::ComboBox*>(
        window.behavior_for("bar_txtlstchanel"));
    auto* edit = static_cast<dhsh::RichEdit*>(window.behavior_for("input_mes"));
    check(combo != nullptr && edit != nullptr,
        "bar_txtlstchanel COMBOBOX or input_mes RICHEDIT behavior missing");
    using Type = dhsh::WindowEvent::Type;
    const auto click = [&window](dhsh::LogicalPoint point) {
        window.handle_event(mouse_event(Type::left_button_down, point));
        window.handle_event(mouse_event(Type::left_button_up, point));
    };
    // Selected channel label band on the bar_editchanel display field
    // (client 23,585,32,30; the 582..600 strip is what the 800x600 window
    // shows at the bottom).
    const auto label_band = [&window]() {
        dhsh::SoftwareRenderer renderer(800, 600);
        window.render(renderer);
        const dhsh::Image& target = renderer.target();
        std::vector<std::byte> band;
        for (int y = 585; y < 600; ++y) {
            for (int x = 23; x < 55; ++x) {
                for (int c = 0; c < 4; ++c) {
                    band.push_back(
                        target.rgba[(static_cast<std::size_t>(y) * 800 + x) * 4 + c]);
                }
            }
        }
        return band;
    };

    // Initial state matches the original main window at login
    // (.rea/original_main_screen_20261125.png shows 当前 before any pick):
    // the combo natively starts on the first ADDTEXT item and the visible
    // EDIT fixedpart already shows it.
    check(combo->selected_index() == std::optional<std::size_t>{0},
        "channel combo must start selected on the first ADDTEXT item (当前)");
    const std::vector<std::byte> initial = label_band();
    check(std::any_of(initial.begin(), initial.end(),
            [](std::byte value) { return value != std::byte{0}; }),
        "the 当前 label is not visible on the EDIT fixedpart before any pick");

    // Type first: the channel pick must preserve the unsent text.
    click({100, 590});
    check(window.focused_widget() == window.find_widget("input_mes"),
        "clicking input_mes in the bottom strip did not focus it");
    window.handle_event(text_event("hello"));
    check(edit->text() == "hello",
        "typed text did not stay visible in the input edit");

    // Channel BUTTON fixedpart (bar_btnchanel at client 20,584,32,30).
    click({35, 590});
    check(combo->dropdown_visible(),
        "clicking the channel BUTTON fixedpart did not open the dropdown");
    // 世界 is row 4 of the 9 ADDTEXT items rendered inside the bottom-anchored
    // TXTLIST CLIENTRECT area (client 23,422,26,162). Rows are 18px high, so
    // row 4 spans y 494..511.
    click({30, 511});
    check(combo->selected_index() == std::optional<std::size_t>{4}
            && !combo->dropdown_visible(),
        "clicking the 世界 row did not select it and close the dropdown");
    check(edit->text() == "hello",
        "selecting a channel must preserve the unsent input text");
    check(bus.diagnostics().empty(),
        "the OnChannelSel message was dispatched without a subscriber");
    const std::vector<std::byte> world = label_band();
    check(world != initial,
        "the channel display did not update to the selected 世界 label");

    // No refocus click: after the channel pick the unsent text must send
    // with a plain Enter, exactly like the original main bar.
    bar.note_key_down(VK_RETURN);
    window.handle_event(key_event(VK_RETURN));
    check(sink.sends.size() == 1 && sink.sends.front().first == 5
            && sink.sends.front().second == "hello",
        "selecting 世界 did not route the plain Enter after the pick through channel 5");
    check(edit->text().empty(), "Enter did not clear the input edit");

    // Same physical path back to 当前 (row 0, y 422..439), plain Enter again.
    window.handle_event(text_event("c"));
    click({35, 590});
    click({30, 430});
    check(combo->selected_index() == std::optional<std::size_t>{0},
        "clicking the 当前 row did not select it");
    check(label_band() == initial,
        "the channel display did not return to the 当前 label");
    bar.note_key_down(VK_RETURN);
    window.handle_event(key_event(VK_RETURN));
    check(sink.sends.size() == 2 && sink.sends.back().first == 1
            && sink.sends.back().second == "c",
        "selecting 当前 did not route the plain Enter after the pick through channel 1");
    check(edit->text().empty(), "Enter did not clear the input edit");
}

// The barwnd subtree ships with HIDE=1 in the real chatmain.scp, so
// build_node skips image loading for the whole input row; showing the row
// at runtime (FSChatMain attached mode) must load those images on demand,
// otherwise the input background/combo render nothing at all.
void test_chatmain_hidden_subtree_loads_images_when_shown() {
    MapResources resources;
    resources.add("ui/bar/chatmain/chatinputbg.a16", std::string(8, ''));
    resources.add("ui/bar/channel.a16", std::string(8, ''));
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_chatmain_window(false, resources, bus);
    const dhsh::Widget* bar = window.find_widget("chatmain_barwnd");
    check(bar != nullptr && !bar->visible() && bar->image() == nullptr,
        "hidden barwnd must build without an image");
    const dhsh::Widget* drop = window.find_widget("chatmain_txtlst_channel");
    check(drop != nullptr && !drop->visible() && drop->image() == nullptr,
        "hidden channel list must build without an image");
    check(window.set_widget_subtree_visible("chatmain_barwnd", true),
        "showing the input row subtree failed");
    const dhsh::Widget* shown_bar = window.find_widget("chatmain_barwnd");
    const dhsh::Widget* shown_drop = window.find_widget("chatmain_txtlst_channel");
    check(shown_bar->visible() && shown_bar->image() != nullptr,
        "showing the input row must load the bar background image");
    check(shown_drop->visible() && shown_drop->image() != nullptr,
        "showing the input row must load the channel list image");
}

// Loads the shipped UI/main/chatmain.scp straight out of the real config.pak
// (NZ-packed on disk, decoded through the project's NZ decoder) and verifies
// the Task 7 control families against the real declarations.
void test_real_chatmain_declarations_from_config_pak(const std::string& shdata) {
    dhsh::PakResourceProvider resources(shdata, {"config.pak", "ui.pak"});
    const std::string path = "ui/main/chatmain.scp";
    const std::vector<std::byte> packed = resources.bytes(path);
    check(packed.size() >= 2 && packed[0] == std::byte{'N'}
            && packed[1] == std::byte{'Z'},
        "real chatmain.scp was not read as its original NZ resource");
    const dhsh::ScpDocument document =
        dhsh::ScpParser::parse(dhsh::NzDecoder::decode(packed), path);
    check(document.includes.empty(),
        "real chatmain.scp unexpectedly gained includes the fixture does not cover");

    dhsh::MessageBus bus;
    dhsh::ScpWindow window(std::move(document), resources, bus);

    const dhsh::Widget* list = window.find_widget("chatmain_txtlst_msg");
    check(list != nullptr && list->type() == dhsh::WidgetType::list_view_ex
            && list->supported(),
        "real chatmain_txtlst_msg is not a supported LISTVIEWEX");
    check(list->bounds() == dhsh::LogicalRect{3, 30, 640, 480}
            && list->client_rect().has_value()
            && *list->client_rect() == dhsh::LogicalRect{0, 0, 640, 480},
        "real LISTVIEWEX RECT/CLIENTRECT differ from the new-version declarations");
    const dhsh::Widget* input = window.find_widget("chatmain_input_mes");
    check(input != nullptr && input->type() == dhsh::WidgetType::rich_edit
            && input->supported() && !input->visible(),
        "real chatmain_input_mes is not a supported hidden RICHEDIT");
    check(input->bounds() == dhsh::LogicalRect{1656, 1204, 300, 16},
        "real RICHEDIT RECT differs from the new-version declaration");
    const dhsh::Widget* combo = window.find_widget("chatmain_txtlstchanel");
    check(combo != nullptr && combo->type() == dhsh::WidgetType::combo_box
            && combo->supported() && !combo->visible(),
        "real chatmain_txtlstchanel is not a supported hidden COMBOBOX");
    check(combo->bounds() == dhsh::LogicalRect{1552, 1200, 32, 30},
        "real COMBOBOX RECT differs from the new-version declaration");

    auto* view = static_cast<dhsh::ListViewEx*>(
        window.behavior_for("chatmain_txtlst_msg"));
    auto* picker = static_cast<dhsh::ComboBox*>(
        window.behavior_for("chatmain_txtlstchanel"));
    check(view != nullptr && picker != nullptr,
        "real chatmain behaviors were not registered");
    check(view->draw_text_type() == 2 && view->trans_msg(),
        "real LISTVIEWEX DRAWTXTTYPE/TRANSMSG differ from the new-version declarations");
    check(view->scroll_range().min == 10 && view->scroll_range().max == 100
            && view->scroll_range().page == 10 && view->scroll_value() == 15,
        "real LISTVIEWEX SCROLL VALUERGN/PAGESIZE/VALUE were not parsed");
    check(view->track_rect() == dhsh::LogicalRect{113, 150, 20, 20},
        "real LISTVIEWEX SCROLL track geometry differs");

    // Every SCROLL fixed part in the real file (message list plus both
    // channel-list scrolls) must be a supported widget now.
    std::size_t scrolls = 0;
    for (const dhsh::Widget& widget : window.widgets()) {
        if (widget.type() == dhsh::WidgetType::scroll) {
            check(widget.supported(), "real SCROLL control was not supported");
            ++scrolls;
        }
    }
    check(scrolls >= 3, "real chatmain.scp lost its SCROLL fixed parts");

    const std::vector<std::string> expected = {
        "\xE5\xBD\x93\xE5\x89\x8D", "\xE9\x98\x9F\xE4\xBC\x8D", "\xE5\xB8\xAE\xE6\xB4\xBE",
        "\xE7\xA7\x81\xE8\x81\x8A", "\xE4\xB8\x96\xE7\x95\x8C", "\xE7\xAB\x9E\xE6\x8A\x80",
        "G M", "\xE5\x90\x8C\xE5\x9F\x8E", "\xE7\xAB\x9E\xE6\x8A\x80",
        "\xE5\x9C\xB0\xE5\x9B\xBE"};
    check(picker->items() == expected,
        "real COMBOBOX items differ from the ADDTEXT channel labels");

    const std::vector<dhsh::UiMessage> declarations = window.message_declarations();
    check(has_message(declarations, "chatmain_input_mes", "FSM_KEY_DOWN", -1, "OnChatInput")
            && has_message(declarations, "chatmain_txtlstchanel",
                "FSM_COMBOBOX_SELECTED", -1, "OnChannelSel")
            && has_message(declarations, "chatmain_txtlst_msg", "FSM_MOUSE_DOWN", 2,
                "OnTxtListButtonDown"),
        "real chatmain message declarations differ from the new-version names");

    std::size_t unknown = 0;
    for (const std::string& diagnostic : window.diagnostics()) {
        if (diagnostic.find("Unsupported") == std::string::npos) {
            continue;
        }
        check(diagnostic.find("type=LISTVIEWEX") == std::string::npos
                && diagnostic.find("type=RICHEDIT") == std::string::npos
                && diagnostic.find("type=COMBOBOX") == std::string::npos
                && diagnostic.find("type=SCROLL") == std::string::npos,
            "real target control was reported unsupported: " + diagnostic);
        ++unknown;
    }
    check(unknown > 0, "real chatmain.scp produced no unknown-control diagnostics");

    std::cout << "REAL_SCP_UI PASS pak=config.pak,ui.pak path=" << path
              << " widgets=" << window.widgets().size()
              << " scrolls=" << scrolls << " unsupported=" << unknown << "\n";
}

// Locks the layout fact the main chat bar tests rely on: the App mounts
// 800config.pak before config.pak, so ui/main/bar.scp resolves to the
// 800x600-anchored variant (barwnd 0,582,800,600 -- input row in the
// 582..600 bottom strip). This is the shipped configuration table the
// original 1.50.35 runtime uses at 800x600 (see
// .rea/original_main_typed_20261125.png); no replica-side layout function
// repositions the bar.
void test_real_overlay_config_includes_and_file_refs(const std::string& shdata) {
    dhsh::PakResourceProvider resources(
        shdata, {"800config.pak", "config.pak", "ui.pak"});

    const auto check_root = [&](std::string_view path, std::string_view expected_name) {
        dhsh::ScpLoadDiagnostics load_profile;
        dhsh::ScpDocument document = dhsh::ScpParser::load(
            resources, std::string(path), {}, &load_profile);
        check(document.warnings.empty(),
            "overlay include chain produced warnings for " + std::string(path));
        check(!document.windows.empty(), "overlay SCP produced no windows: " + std::string(path));
        const std::string* name = document.windows.front().property("NAME");
        check(name != nullptr && dhsh::scp_unquote(*name) == expected_name,
            "overlay SCP did not expand to expected config.pak root: " + std::string(path));
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(std::move(document), resources, bus);
        check(window.find_widget(expected_name) != nullptr,
            "expanded overlay root widget missing: " + std::string(path));
        return window.widgets().size();
    };

    check(check_root("ui/friend/friend.scp", "Friend") > 50, "friend overlay expanded to a stub");
    check(check_root("ui/mail/mail_main.scp", "mail_main") > 20, "mail overlay expanded to a stub");
    check(check_root("ui/shop/shop_buy3.scp", "shop_buy3") > 5, "shop_buy3 overlay expanded to a stub");

    dhsh::ScpDocument user_doc = dhsh::ScpParser::load(resources, "ui/user/user_main.scp");
    check(user_doc.warnings.empty() && user_doc.windows.size() == 1
            && user_doc.windows.front().children.size() == 5,
        "user_main.scp FILE references did not parse as five sibling leaf nodes");
    const char* expected_files[] = {
        "config/ui/user/vip.scp", "config/ui/user/skill2.scp", "config/ui/user/card.scp",
        "config/ui/user/attr.scp", "config/ui/user/gam.scp",
    };
    for (std::size_t index = 0; index < 5; ++index) {
        const std::string* file = user_doc.windows.front().children[index].property("FILE");
        check(file != nullptr && dhsh::scp_unquote(*file) == expected_files[index],
            "user_main.scp FILE child order/value mismatch");
    }
    std::cout << "REAL_OVERLAY_CONFIG INCLUDE_AND_FILE_REFS PASS\n";
}



void ensure_widget_shown(dhsh::ScpWindow& window, const dhsh::Widget* target) {
    if (target == nullptr) return;
    std::vector<const dhsh::ScpNode*> chain;
    std::function<bool(const dhsh::ScpNode&)> walk =
        [&](const dhsh::ScpNode& node) {
            chain.push_back(&node);
            if (&node == &target->node()) return true;
            for (const auto& child : node.children) {
                if (walk(child)) return true;
            }
            chain.pop_back();
            return false;
        };
    for (const auto& root : window.document().windows) {
        if (walk(root)) break;
    }
    for (std::size_t i = 0; i < chain.size(); ++i) {
        if (const std::string* name = chain[i]->property("NAME")) {
            window.set_widget_subtree_visible(dhsh::scp_unquote(*name), true);
        }
    }
}

void make_topmost_at(dhsh::ScpWindow& window, dhsh::Widget* target, dhsh::LogicalPoint pt) {
    if (target == nullptr) return;
    ensure_widget_shown(window, target);
    std::function<bool(const dhsh::ScpNode&, const dhsh::ScpNode*)> contains_node =
        [&](const dhsh::ScpNode& n, const dhsh::ScpNode* needle) -> bool {
            if (&n == needle) return true;
            for (const auto& c : n.children) if (contains_node(c, needle)) return true;
            return false;
        };
    std::vector<std::string> to_hide;
    for (const auto& w : window.widgets()) {
        if (&w == target || !w.intercepts_input() || !w.hit_bounds().contains(pt)) continue;
        if (contains_node(w.node(), &target->node()) || contains_node(target->node(), &w.node())) continue;
        to_hide.push_back(w.name());
    }
    for (const auto& name : to_hide) window.set_widget_subtree_visible(name, false);
}

void test_listview_columns_selection_messages_and_scroll() {
    MapResources resources;
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,360,260
 WINDOW TYPE=LISTVIEW
  NAME="lv"
  RECT=10,10,170,80
  CLIENTRECT=4,4,140,48
  COLUMNNUM=2
  COLUMNWIDTH=60,80
  LINEHEIGHT=16
  LINESPACE=4
  SELECTTYPE=3
  MOVEHL="1"
  SELHLCOLOR="0x800000ff"
  TEXTCOLOR=255,255,255
  ADDTEXT="R0A"
  ADDTEXT="R0B"
  ADDTEXT="R1A"
  MESSAGE FSM_LIST_SELECTED -1 CODE "OnListSel"
  MESSAGE FSM_LISTVIEWITEMTIP -1 CODE "OnItemTip"
  MESSAGE FSM_MOUSE_UP 1 CODE "OnListUp"
 END
 WINDOW TYPE=LISTVIEW
  NAME="lv_up"
  RECT=200,10,80,60
  CLIENTRECT=0,0,80,40
  LINEHEIGHT=16
  SELECTTYPE="2"
  ADDTEXT="U0"
 END
END
)SCP";
    dhsh::MessageBus bus;
    std::vector<std::pair<int, int>> sel_msgs; // (item_index, event_value)
    std::vector<int> tip_indices;
    int mouse_ups = 0;
    bus.subscribe("lv", "FSM_LIST_SELECTED", [&](const dhsh::UiMessage& m) {
        sel_msgs.emplace_back(m.item_index, m.event_value);
    });
    bus.subscribe("lv", "FSM_LISTVIEWITEMTIP", [&](const dhsh::UiMessage& m) {
        tip_indices.push_back(m.item_index);
    });
    bus.subscribe("lv", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) { ++mouse_ups; });

    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "lv.scp"),
        resources, bus);
    check(window.diagnostics().empty(), "LISTVIEW fixture produced diagnostics");
    auto* lv = dynamic_cast<dhsh::ListView*>(window.behavior_for("lv"));
    auto* lv_up = dynamic_cast<dhsh::ListView*>(window.behavior_for("lv_up"));
    check(lv != nullptr && lv_up != nullptr,
        "LISTVIEW behavior not registered");

    check(lv->item_count() == 3 && lv->items()[0].text == "R0A"
            && lv->column_count() == 2 && lv->column_width(0) == 60
            && lv->column_width(1) == 80 && lv->line_height() == 16
            && lv->line_space() == 4 && lv->selected_index() == -1
            && lv->select_type() == 3 && lv->move_highlight(),
        "LISTVIEW static ADDTEXT or property defaults mismatch");
    check(lv->client_area_abs() == dhsh::LogicalRect{14, 14, 140, 48}
            && lv->item_rect(0) == dhsh::LogicalRect{14, 14, 140, 16}
            && lv->item_rect(1) == dhsh::LogicalRect{14, 34, 140, 16}
            && lv->item_index_at({20, 18}) == 0
            && lv->item_index_at({20, 38}) == 1
            && lv->column_index_at({20, 18}) == 0
            && lv->column_index_at({80, 18}) == 1,
        "LISTVIEW CLIENTRECT/PICRECT-like geometry or hit test mismatch");

    using Type = dhsh::WindowEvent::Type;
    window.handle_event(mouse_event(Type::left_button_down, {30, 40}));
    check(lv->selected_index() == 1 && lv->is_item_selected(1)
            && sel_msgs.size() == 1 && sel_msgs[0].first == 1
            && sel_msgs[0].second == 1,
        "LISTVIEW SELECTTYPE bit0 did not select on LBUTTON_DOWN or message wrong");
    window.handle_event(mouse_event(Type::left_button_up, {30, 40}));
    check(mouse_ups == 1 && sel_msgs.size() == 1,
        "LISTVIEW FSM_MOUSE_UP or duplicate up-selection mismatch");

    // Native ListView SetItemSel (0x8d0540) emits again on same-index click.
    window.handle_event(mouse_event(Type::left_button_down, {30, 40}));
    window.handle_event(mouse_event(Type::left_button_up, {30, 40}));
    check(sel_msgs.size() == 2 && lv->selected_index() == 1,
        "LISTVIEW same-index click should notify FSM_LIST_SELECTED per native 0x8d0540");

    // Hover highlight, tooltip and FSM_LISTVIEWITEMTIP notice.
    window.handle_event(mouse_event(Type::mouse_move, {30, 40}));
    lv->clear_items();
    lv->add_item({{"A0"}, "A0", "TipZero", true});
    lv->add_item({{"A1"}, "A1", "TipOne", true});
    window.handle_event(mouse_event(Type::mouse_move, {30, 40}));
    check(lv->hovered_index() == 1 && window.hovered_tooltip()
            == std::optional<std::string>("TipOne")
            && !tip_indices.empty() && tip_indices.back() == 1,
        "LISTVIEW hover tooltip or FSM_LISTVIEWITEMTIP notice failed");

    // Blank row inside client clears selection to -1 and notifies -1.
    window.handle_event(mouse_event(Type::left_button_down, {20, 18}));
    window.handle_event(mouse_event(Type::left_button_up, {20, 18}));
    check(lv->selected_index() == 0, "LISTVIEW click item 0 failed");
    window.handle_event(mouse_event(Type::left_button_down, {20, 58}));
    window.handle_event(mouse_event(Type::left_button_up, {20, 58}));
    check(lv->selected_index() == -1 && sel_msgs.back().first == -1
            && sel_msgs.back().second == -1,
        "LISTVIEW blank row deselect to -1 failed");

    // Disabled item refuses selection without message.
    lv->add_item({{"Dis"}, "Dis", "", false});
    const auto dis_size = sel_msgs.size();
    window.handle_event(mouse_event(Type::left_button_down, {20, 58}));
    check(lv->selected_index() == -1 && sel_msgs.size() == dis_size,
        "LISTVIEW disabled item changed selection");

    // Wheel row scroll shifts visible top row.
    lv->clear_items();
    for (int i = 0; i < 6; ++i) lv->add_text("row" + std::to_string(i));
    check(lv->max_scroll_offset() == 4, "LISTVIEW max_scroll_offset mismatch");
    window.handle_event(wheel_event({30, 18}, -120));
    check(lv->scroll_offset() == 1 && lv->item_index_at({20, 18}) == 1,
        "LISTVIEW wheel scroll did not shift first visible row");

    // SELECTTYPE=2 (left enabled, select on mouse UP): down does not select yet.
    window.handle_event(mouse_event(Type::left_button_down, {210, 20}));
    check(lv_up->selected_index() == -1, "SELECTTYPE=2 selected on down");
    window.handle_event(mouse_event(Type::left_button_up, {210, 20}));
    check(lv_up->selected_index() == 0, "SELECTTYPE=2 did not select on up");
    check(bus.diagnostics().empty(), "LISTVIEW tests produced bus diagnostics");
}

void test_txtlist_static_selection_and_messages() {
    MapResources resources;
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,300,120
 WINDOW TYPE=TXTLIST
  NAME="tl"
  RECT=10,10,100,44
  CLIENTRECT=2,2,80,24
  AUTOSCROLL="1"
  MOVEHIGHLIGHT="1"
  ADDTEXT="Alpha"
  ADDTEXT="Beta"
  ADDTEXT="Gamma"
  MESSAGE FSM_LIST_SELECTED -1 CODE "OnTlSel"
  MESSAGE FSM_MOUSE_DBCLK -1 CODE "OnTlDb"
  MESSAGE FSM_MOUSE_UP 2 CODE "OnTlRight"
 END
 WINDOW TYPE=TXTLIST
  NAME="tl_zero"
  RECT=140,10,80,40
  CLIENTRECT=0,0,80,24
  SELECTTYPE="0"
  ADDTEXT="Z0"
 END
END
)SCP";
    dhsh::MessageBus bus;
    std::vector<int> sel_indices;
    int dbclks = 0, right_ups = 0;
    bus.subscribe("tl", "FSM_LIST_SELECTED", [&](const dhsh::UiMessage& m) {
        sel_indices.push_back(m.item_index);
    });
    bus.subscribe("tl", "FSM_MOUSE_DBCLK", [&](const dhsh::UiMessage&) { ++dbclks; });
    bus.subscribe("tl", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) { ++right_ups; });

    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "tl.scp"),
        resources, bus);
    auto* tl = dynamic_cast<dhsh::TxtList*>(window.behavior_for("tl"));
    auto* tl0 = dynamic_cast<dhsh::TxtList*>(window.behavior_for("tl_zero"));
    check(tl != nullptr && tl0 != nullptr && window.diagnostics().empty(),
        "standalone TXTLIST behavior missing or diagnostics present");
    check(tl->item_count() == 3 && tl->items()[1].text == "Beta"
            && tl->line_height() == 12 && tl->select_type() == 1
            && tl->select_on_down() && tl->move_highlight()
            && tl->auto_scroll() == 1 && tl->selected_index() == -1,
        "TxtList native defaults or ADDTEXT order mismatch");

    using Type = dhsh::WindowEvent::Type;
    window.handle_event(mouse_event(Type::left_button_down, {20, 28}));
    window.handle_event(mouse_event(Type::left_button_up, {20, 28}));
    check(tl->selected_index() == 1 && sel_indices.size() == 1 && right_ups == 0,
        "TxtList left click failed or triggered FSM_MOUSE_UP 2 filter");
    // Native TxtList SetSel (0x8cd720) emits only when selection changes.
    window.handle_event(mouse_event(Type::left_button_down, {20, 28}));
    window.handle_event(mouse_event(Type::left_button_up, {20, 28}));
    check(sel_indices.size() == 1, "TxtList same-item click re-emitted FSM_LIST_SELECTED");

    tl->clear_items();
    tl->add_text("Only", "OnlyTip");
    window.handle_event(mouse_event(Type::left_button_down, {20, 14}));
    window.handle_event(mouse_event(Type::left_button_up, {20, 14}));
    check(tl->selected_index() == 0, "TxtList select first item failed");
    window.handle_event(mouse_event(Type::mouse_move, {20, 14}));
    check(window.hovered_tooltip() == std::optional<std::string>("OnlyTip"),
        "TxtList item tip tooltip failed");
    window.handle_event(mouse_event(Type::left_button_down, {20, 28}));
    window.handle_event(mouse_event(Type::left_button_up, {20, 28}));
    check(tl->selected_index() == -1 && sel_indices.back() == -1,
        "TxtList blank row deselect failed");

    // Double click FSM_MOUSE_DBCLK and right click FSM_MOUSE_UP 2.
    dhsh::WindowEvent dbl = mouse_event(Type::left_button_double_click, {20, 14});
    window.handle_event(dbl);
    check(dbclks == 1, "TxtList FSM_MOUSE_DBCLK not delivered");
    dhsh::WindowEvent rdown = mouse_event(Type::right_button_down, {20, 14});
    dhsh::WindowEvent rup = mouse_event(Type::right_button_up, {20, 14});
    window.handle_event(rdown);
    window.handle_event(rup);
    check(right_ups == 1, "TxtList FSM_MOUSE_UP 2 right filter not delivered");

    // SELECTTYPE=0 disables click selection.
    window.handle_event(mouse_event(Type::left_button_down, {145, 14}));
    window.handle_event(mouse_event(Type::left_button_up, {145, 14}));
    check(tl0->selected_index() == -1 && tl0->select_type() == 0,
        "TxtList SELECTTYPE=0 unexpectedly selected item");

    // Scroll interface row clamp.
    for (int i = 0; i < 6; ++i) tl->add_text("extra" + std::to_string(i));
    check(tl->max_scroll_offset() == 5, "TxtList max_scroll_offset mismatch");
    check(window.handle_event(wheel_event({20, 14}, -120)) && tl->scroll_offset() == 1,
        "TxtList wheel scroll failed");
    check(bus.diagnostics().empty(), "TxtList produced unexpected bus diagnostics");
}

void test_richtext_markup_links_and_scroll() {
    MapResources resources;
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,320,160
 WINDOW TYPE=RICHTEXT
  NAME="rt"
  RECT=10,10,220,44
  CLIENTRECT=0,0,200,30
  TEXTCOLOR=10,20,30
  AUTOSCROLL="1"
  MESSAGE FSM_MOUSE_DOWN -1 CODE "OnRtDown"
  MESSAGE FSM_MOUSE_UP -1 CODE "OnRtUp"
 END
 WINDOW TYPE=RICHTEXT
  NAME="rt_static"
  RECT=10,80,220,40
  CLIENTRECT=0,0,200,30
  TEXT="First<BR>Second"
 END
END
)SCP";
    dhsh::MessageBus bus;
    int downs = 0, ups = 0;
    bus.subscribe("rt", "FSM_MOUSE_DOWN", [&](const dhsh::UiMessage&) { ++downs; });
    bus.subscribe("rt", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) { ++ups; });
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "rt.scp"),
        resources, bus);
    auto* rt = dynamic_cast<dhsh::RichText*>(window.behavior_for("rt"));
    auto* rt2 = dynamic_cast<dhsh::RichText*>(window.behavior_for("rt_static"));
    check(rt != nullptr && rt2 != nullptr && window.diagnostics().empty(),
        "RICHTEXT behaviors missing or diagnostics");
    check(rt->auto_scroll() == 1 && rt->text().empty()
            && rt2->text() == "First<BR>Second" && rt2->line_count() == 2,
        "RICHTEXT initial text or <BR> line split mismatch");

    rt->set_text("Hello <INFO COLOR=\"0xffff0000\">Red</INFO><BR>"
                 "<HTTP COLOR=\"0xff0000ff\" UPCOLOR=\"0xffffff00\" "
                 "LINK=\"goto_shop\">ClickMe</HTTP>");
    check(rt->line_count() == 2, "RICHTEXT expected two lines after <BR>");
    // Client origin is (10,10); line 1 y=25..40 and link span x starts at 10.
    check(rt->link_at({18, 30}) == std::optional<std::string>("goto_shop")
            && !rt->link_at({18, 15}).has_value(),
        "RICHTEXT link hit rect mismatch");

    dhsh::SoftwareRenderer renderer(260, 120);
    check(window.render(renderer), "RICHTEXT render reported no change");
    bool red_px = false, blue_px = false;
    for (int y = 10; y < 25; ++y) {
        for (int x = 10; x < 120; ++x) {
            const auto p = render_pixel(renderer, x, y);
            if (p[0] > 150 && p[1] < 80) red_px = true;
        }
    }
    for (int y = 25; y < 40; ++y) {
        for (int x = 10; x < 120; ++x) {
            const auto p = render_pixel(renderer, x, y);
            if (p[2] > 100 && p[0] < 140) blue_px = true;
        }
    }
    check(red_px && blue_px, "RICHTEXT <INFO> red span or <HTTP> link color not rendered");

    std::string cb_link, cb_text;
    rt->set_link_handler([&](const std::string& l, const std::string& t) {
        cb_link = l; cb_text = t;
    });
    using Type = dhsh::WindowEvent::Type;
    window.handle_event(mouse_event(Type::mouse_move, {18, 30}));
    check(rt->hovered_link() == std::optional<std::string>("goto_shop"),
        "RICHTEXT hover link state failed");
    window.handle_event(mouse_event(Type::left_button_down, {18, 30}));
    window.handle_event(mouse_event(Type::left_button_up, {18, 30}));
    check(rt->last_clicked_link() == std::optional<std::string>("goto_shop")
            && cb_link == "goto_shop" && cb_text == "ClickMe"
            && downs == 1 && ups == 1,
        "RICHTEXT link click callback or generic mouse FSM messages mismatch");

    std::string many;
    for (int i = 0; i < 12; ++i) many += "line" + std::to_string(i) + "<BR>";
    rt->set_text(many);
    check(rt->line_count() >= 12 && rt->max_scroll_offset() > 0
            && window.handle_event(wheel_event({20, 20}, -120))
            && rt->scroll_offset() == 1,
        "RICHTEXT line wrapping / wheel scroll failed");
    check(bus.diagnostics().empty() && window.diagnostics().empty(),
        "RICHTEXT tests produced diagnostics");
}

void test_treeview_expand_select_and_msg_mask() {
    MapResources resources;
    const std::string source = R"SCP(WINDOW TYPE=TREEVIEW
 NAME="tv"
 RECT=5,5,200,80
 CLIENTRECT=0,0,180,60
 XSPACE=14
 LINESPACE=2
 SHOWVERSC=1
 MSGMASK=1
 MESSAGE FSM_TREEVIEW 1 CODE "OnTreeSel"
 MESSAGE FSM_TREEVIEW 0x200 CODE "OnTreeClick"
 MESSAGE FSM_MOUSE_UP 1 CODE "OnTreeUp"
 MESSAGE FSM_MOUSE_DBCLK -1 CODE "OnTreeDb"
END
)SCP";
    // Standalone top-level WINDOW is fine as root node of ScpDocument.
    dhsh::MessageBus bus;
    std::vector<std::pair<int, int>> tv_events; // (event_value, item_index)
    int mouse_ups = 0, dbclks = 0;
    bus.subscribe("tv", "FSM_TREEVIEW", [&](const dhsh::UiMessage& m) {
        tv_events.emplace_back(m.event_value, m.item_index);
    });
    bus.subscribe("tv", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) { ++mouse_ups; });
    bus.subscribe("tv", "FSM_MOUSE_DBCLK", [&](const dhsh::UiMessage&) { ++dbclks; });
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "tv.scp"),
        resources, bus);
    auto* tv = dynamic_cast<dhsh::TreeView*>(window.behavior_for("tv"));
    check(tv != nullptr && window.diagnostics().empty(),
        "TREEVIEW build failed (hex MESSAGE 0x200 should parse)");
    check(tv->msg_mask() == 1 && tv->x_space() == 14 && tv->line_space() == 2
            && tv->select_type() == 0xff,
        "TREEVIEW MSGMASK/XSPACE/LINESPACE/SELECTTYPE defaults mismatch");

    const int r = tv->add_node("RootA");
    const int c1 = tv->add_node("Child1", r, "ChildTip");
    const int c2 = tv->add_node("Child2", r);
    const int r2 = tv->add_node("RootB");
    check(tv->node_count() == 4 && tv->visible_row_count() == 4
            && tv->selected_node() == dhsh::TreeView::invalid_node,
        "TREEVIEW external node model mismatch");

    tv->set_expanded(r, false);
    check(tv->visible_row_count() == 2, "TREEVIEW collapse root did not hide children");
    tv->set_expanded(r, true);
    check(tv->visible_row_count() == 4, "TREEVIEW re-expand root failed");

    using Type = dhsh::WindowEvent::Type;
    // Row 1 is child c1 at y=5+18=23..39. MSGMASK=1 suppresses 0x100/0x200 codes.
    window.handle_event(mouse_event(Type::left_button_down, {40, 30}));
    window.handle_event(mouse_event(Type::left_button_up, {40, 30}));
    check(tv->selected_node() == c1 && tv_events.size() == 1
            && tv_events[0].first == 1 && tv_events[0].second == c1
            && mouse_ups == 1,
        "TREEVIEW selection FSM_TREEVIEW code 1 or MSGMASK gating or FSM_MOUSE_UP failed");

    window.handle_event(mouse_event(Type::mouse_move, {40, 30}));
    check(tv->hovered_node() == c1 && window.hovered_tooltip()
            == std::optional<std::string>("ChildTip"),
        "TREEVIEW hover item tooltip failed");

    // Click root A row 0: selects root and toggles collapse on mouse UP.
    window.handle_event(mouse_event(Type::left_button_down, {40, 12}));
    window.handle_event(mouse_event(Type::left_button_up, {40, 12}));
    check(tv->selected_node() == r && !tv->is_expanded(r)
            && tv->visible_row_count() == 2 && tv_events.size() == 2,
        "TREEVIEW branch click toggle or masked close event mismatch");

    // Unmask 0x200 code and verify hex <n>=0x200 declaration receives event_value 512.
    tv->set_msg_mask(0x200);
    window.handle_event(mouse_event(Type::left_button_down, {40, 12}));
    window.handle_event(mouse_event(Type::left_button_up, {40, 12}));
    check(!tv_events.empty() && tv_events.back().first == 0x200,
        "TREEVIEW hex 0x200 value filter did not match native event code 512");

    dhsh::WindowEvent dbl = mouse_event(Type::left_button_double_click, {40, 12});
    window.handle_event(dbl);
    check(dbclks == 1, "TREEVIEW generic FSM_MOUSE_DBCLK missing");
    (void)c2; (void)r2;
    check(window.diagnostics().empty(), "TREEVIEW produced window diagnostics");
}

void test_radiogroup_mutex_needone_and_messages() {
    MapResources resources;
    add_four_state_skin(resources, "ui/cb_rg");
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,240,120
 WINDOW TYPE=RADIOGROUP
  NAME="rg"
  RECT=10,10,30,64
  NEEDONE="1"
  MESSAGE FSM_RADIOCANCHANGE -1 CODE "OnCan"
  MESSAGE FSM_RADIOGROUP -1 CODE "OnGroup"
  WINDOW TYPE=CHECKBOX
   NAME="rb0"
   RECT=0,0,24,24
   BMPPATH="ui/cb_rg"
  END
  WINDOW TYPE=CHECKBOX
   NAME="rb1"
   RECT=0,30,24,24
   BMPPATH="ui/cb_rg"
  END
 END
 WINDOW TYPE=RADIOGROUP
  NAME="rg_opt"
  RECT=80,10,30,60
  NEEDONE="0"
  WINDOW TYPE=CHECKBOX
   NAME="opt0"
   RECT=0,0,24,24
   BMPPATH="ui/cb_rg"
  END
 END
END
)SCP";
    dhsh::MessageBus bus;
    std::vector<std::pair<int, int>> can_msgs; // (event_value, item_index)
    std::vector<int> group_indices;
    bus.subscribe("rg", "FSM_RADIOCANCHANGE", [&](const dhsh::UiMessage& m) {
        can_msgs.emplace_back(m.event_value, m.item_index);
    });
    bus.subscribe("rg", "FSM_RADIOGROUP", [&](const dhsh::UiMessage& m) {
        group_indices.push_back(m.item_index);
    });
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "rg.scp"),
        resources, bus);
    auto* rg = dynamic_cast<dhsh::RadioGroup*>(window.behavior_for("rg"));
    auto* rg2 = dynamic_cast<dhsh::RadioGroup*>(window.behavior_for("rg_opt"));
    check(rg != nullptr && rg2 != nullptr && window.diagnostics().empty(),
        "RADIOGROUP behaviors missing");
    dhsh::Widget* rb0 = window.find_widget("rb0");
    dhsh::Widget* rb1 = window.find_widget("rb1");
    check(rg->need_one() && rg->current_checked() == 0 && rb0->checked() && !rb1->checked(),
        "RADIOGROUP NEEDONE=1 did not auto-select first unchecked child on init");

    dhsh::SoftwareRenderer before(120, 100);
    window.render(before);
    check(render_pixel(before, 14, 14) == std::array<unsigned, 3>{30, 200, 30},
        "RADIOGROUP initial checked skin not rendered");

    using Type = dhsh::WindowEvent::Type;
    window.handle_event(mouse_event(Type::left_button_down, {22, 52}));
    window.handle_event(mouse_event(Type::left_button_up, {22, 52}));
    check(rb1->checked() && !rb0->checked() && rg->current_checked() == 1
            && can_msgs.size() == 1 && can_msgs[0].first == ((1 << 16) | 0)
            && can_msgs[0].second == 1 && group_indices.size() == 1
            && group_indices[0] == 1,
        "RADIOGROUP mutex switch or FSM_RADIOCANCHANGE packed value / FSM_RADIOGROUP failed");

    dhsh::SoftwareRenderer after(120, 100);
    window.render(after);
    check(render_pixel(after, 14, 44) == std::array<unsigned, 3>{30, 200, 30}
            && render_pixel(after, 14, 14) == std::array<unsigned, 3>{200, 30, 30},
        "RADIOGROUP checked skins did not update pixels exclusively");

    // Re-click same child: no toggle (NEEDONE allows current, allow_uncheck false).
    window.handle_event(mouse_event(Type::left_button_down, {22, 52}));
    window.handle_event(mouse_event(Type::left_button_up, {22, 52}));
    check(can_msgs.size() == 1 && group_indices.size() == 1 && rb1->checked(),
        "RADIOGROUP re-click current child unexpectedly changed state");

    // Click group blank point outside children: NEEDONE blocks deselection.
    window.handle_event(mouse_event(Type::left_button_down, {37, 20}));
    window.handle_event(mouse_event(Type::left_button_up, {37, 20}));
    check(rb1->checked() && group_indices.size() == 1,
        "RADIOGROUP NEEDONE=1 allowed blank deselect");

    // FSM_RADIOCANCHANGE owner veto blocks state change while notice is emitted.
    rg->set_can_change_handler([](int, int) { return false; });
    window.handle_event(mouse_event(Type::left_button_down, {22, 20}));
    window.handle_event(mouse_event(Type::left_button_up, {22, 20}));
    check(!rb0->checked() && rb1->checked() && can_msgs.size() == 2
            && group_indices.size() == 1,
        "RADIOCANCHANGE veto failed to block selection or group message not suppressed");

    // allow_uncheck toggles current off and reports FSM_RADIOGROUP with index -1.
    rg->set_can_change_handler({});
    rg->set_allow_uncheck(true);
    window.handle_event(mouse_event(Type::left_button_down, {22, 52}));
    window.handle_event(mouse_event(Type::left_button_up, {22, 52}));
    check(rg->current_checked() == -1 && !rb1->checked()
            && group_indices.back() == -1,
        "RADIOGROUP allow_uncheck toggle-off failed");

    // NEEDONE=0 programmatic select(-1) unchecks all; select(0) checks only 0 quietly.
    rg2->select(0);
    check(rg2->selected_index() == 0, "RADIOGROUP select(0) failed");
    rg2->select(-1);
    check(rg2->current_checked() == -1, "RADIOGROUP NEEDONE=0 select(-1) failed");
    check(bus.diagnostics().empty(), "RADIOGROUP produced unexpected bus diagnostics");
}


void test_real_wp_c2_generic_controls_golden(const std::string& shdata) {
    dhsh::PakResourceProvider resources(
        shdata, {"800config.pak", "config.pak", "ui.pak"});
    using Type = dhsh::WindowEvent::Type;

    const char* clean_panels[] = {
        "ui/task/task_main.scp", "ui/clan/clanmain.scp", "ui/mail/mail_main.scp",
        "ui/stargod/starmoon/starMoonMain.scp", "ui/user/gam.scp",
    };
    for (const char* path : clean_panels) {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, path), resources, bus);
        check(window.diagnostics().empty(), std::string("expected zero diagnostics for ") + path);
    }
    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/stargod/palace.scp"),
            resources, bus);
        check(window.diagnostics().empty(),
            "palace expected zero diagnostics after RATEBAR support");
        auto* lv = dynamic_cast<dhsh::ListView*>(window.behavior_for("lsvRanking"));
        check(lv != nullptr && lv->column_count() == 3
                && lv->column_widths() == std::vector<int>{100, 275, 160},
            "palace lsvRanking COLUMNNUM/COLUMNWIDTH mismatch");
    }
    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/stargod/Main.scp"),
            resources, bus);
        check(window.diagnostics().empty(),
            "stargod Main expected zero diagnostics after RATEBAR support");
        auto* lv = dynamic_cast<dhsh::ListView*>(window.behavior_for("general_attrlist"));
        check(lv != nullptr && lv->column_count() == 2
                && lv->column_widths() == std::vector<int>{120, 46},
            "stargod general_attrlist column config mismatch");
    }
    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/ib/ib_main3.scp"),
            resources, bus);
        check(window.diagnostics().empty(),
            "ib_main3 expected zero diagnostics");
        auto* rg = dynamic_cast<dhsh::RadioGroup*>(window.behavior_for("ib_main_rg_gold_silver"));
        check(rg != nullptr && rg->child_count() == 2,
            "ib_main RADIOGROUP did not collect 2 CHECKBOX children");
    }
    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/user/vip.scp"),
            resources, bus);
        check(window.diagnostics().empty()
                && window.behavior_for("Vip_Info") != nullptr,
            "user/vip expected zero diagnostics and RICHTEXT behavior");
    }
    {
        // normal2 numeric #define macros DOCK_ITEM=0/DROP_ITEM=1 expand so all
        // 44 FSM_ITEMDOCK declarations parse cleanly with zero diagnostics.
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/property/normal2.scp"),
            resources, bus);
        const auto decls = window.message_declarations();
        int dock_count = 0, dock0 = 0, dock1 = 0;
        for (const auto& m : decls) {
            if (m.type != "FSM_ITEMDOCK") continue;
            ++dock_count;
            if (m.value == 0) ++dock0;
            if (m.value == 1) ++dock1;
        }
        check(window.diagnostics().empty() && decls.size() == 157
                && dock_count == 47 && dock0 > 0 && dock1 > 0
                && window.document().defines.count("DOCK_ITEM") == 1
                && window.document().defines.at("DOCK_ITEM") == "0"
                && window.document().defines.at("DROP_ITEM") == "1",
            "normal2 expected 0 diagnostics, 157 parsed declarations and 47 FSM_ITEMDOCK with DOCK_ITEM=0/DROP_ITEM=1");
        auto* tl = dynamic_cast<dhsh::TxtList*>(window.behavior_for("sum_txt"));
        auto* lv = dynamic_cast<dhsh::ListView*>(window.behavior_for("property_horselist"));
        auto* rt = dynamic_cast<dhsh::RichText*>(window.behavior_for("equiplevel_tip"));
        check(tl != nullptr && lv != nullptr && rt != nullptr,
            "normal2 TXTLIST/LISTVIEW/RICHTEXT behaviors missing");
    }
    {
        dhsh::MessageBus bus;
        int tl_sel = 0, tl_right_up = 0, dock_calls = 0, drag_can_calls = 0;
        bus.subscribe("sum_txt", "FSM_LIST_SELECTED", [&](const dhsh::UiMessage& m) {
            if (m.item_index >= 0) ++tl_sel;
        });
        bus.subscribe("sum_txt", "FSM_MOUSE_UP", [&](const dhsh::UiMessage& m) {
            if (m.value == 2) ++tl_right_up;
        });
        bus.subscribe("sum_txt", "FSM_ITEMDOCK", [&](const dhsh::UiMessage&) { ++dock_calls; });
        bus.subscribe("sum_txt", "FSM_ISITEMCANDRAG", [&](const dhsh::UiMessage&) { ++drag_can_calls; });
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/property/normal2.scp"),
            resources, bus);
        auto* tl = dynamic_cast<dhsh::TxtList*>(window.behavior_for("sum_txt"));
        ensure_widget_shown(window, window.find_widget("sum_txt"));
        window.set_widget_subtree_visible("property_horselist", false);
        for (int i = 0; i < 3; ++i) tl->add_text("summon" + std::to_string(i));
        const auto ca = tl->client_area_abs();
        const dhsh::LogicalPoint pt{ca.x + 8, ca.y + tl->line_height() + 3};
        make_topmost_at(window, window.find_widget("sum_txt"), pt);
        window.handle_event(mouse_event(Type::left_button_down, pt));
        window.handle_event(mouse_event(Type::left_button_up, pt));
        check(tl->selected_index() == 1 && tl_sel == 1 && tl_right_up == 0,
            "real sum_txt click did not emit declared FSM_LIST_SELECTED");
        dhsh::WindowEvent rd = mouse_event(Type::right_button_down, pt);
        dhsh::WindowEvent ru = mouse_event(Type::right_button_up, pt);
        window.handle_event(rd);
        window.handle_event(ru);
        check(tl_right_up == 1, "real sum_txt right click did not emit FSM_MOUSE_UP 2");
        check(dock_calls == 0 && drag_can_calls == 0,
            "FSM_ITEMDOCK / ISITEMCANDRAG must never be dispatched by mouse input");
        check(window.diagnostics().empty(), "normal2 must stay diagnostic-free after input");
    }

    {
        // Real clan LISTVIEW 5 columns and double-valued FSM_MOUSE_UP filter.
        dhsh::MessageBus bus;
        std::vector<int> mouse_values;
        bus.subscribe("clanmain_member_list", "FSM_MOUSE_UP",
            [&](const dhsh::UiMessage& m) { mouse_values.push_back(m.value); });
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/clan/clanmain.scp"),
            resources, bus);
        auto* lv = dynamic_cast<dhsh::ListView*>(window.behavior_for("clanmain_member_list"));
        check(lv != nullptr && lv->column_count() == 5
                && lv->column_widths() == std::vector<int>{95, 94, 61, 39, 105},
            "clanmain_member_list columns mismatch");
        ensure_widget_shown(window, window.find_widget("clanmain_member_list"));
        for (int i = 0; i < 3; ++i) {
            lv->add_item({{"100" + std::to_string(i), "Name" + std::to_string(i),
                "Online", "A", "99"}, "", "", true});
        }
        const auto r0 = lv->item_rect(0);
        check(r0.has_value(), "clanmain member list item 0 rect missing");
        const dhsh::LogicalPoint center{r0->x + 12, r0->y + 3};
        make_topmost_at(window, window.find_widget("clanmain_member_list"), center);
        check(window.find_widget("clanmain_member_list")->visible(),
            "clanmain member list must remain visible after hiding overlaps");
        dhsh::SoftwareRenderer before(800, 600);
        window.render(before);
        window.handle_event(mouse_event(Type::left_button_down, center));
        window.handle_event(mouse_event(Type::left_button_up, center));
        dhsh::SoftwareRenderer after(800, 600);
        window.render(after);
        check(lv->selected_index() == 0 && !mouse_values.empty(),
            "clanmain real LISTVIEW click did not select or emit FSM_MOUSE_UP");
        bool saw_minus1 = false, saw_1 = false;
        for (const int v : mouse_values) { if (v == -1) saw_minus1 = true; if (v == 1) saw_1 = true; }
        check(saw_minus1 && saw_1,
            "clanmain FSM_MOUSE_UP -1 wildcard and FSM_MOUSE_UP 1 both expected");
        int diff_px = 0;
        for (int y = r0->y; y < r0->y + r0->height; ++y) {
            for (int x = r0->x; x < r0->x + r0->width && x < 800; ++x) {
                if (render_pixel(before, x, y) != render_pixel(after, x, y)) ++diff_px;
            }
        }
        check(diff_px > 0 && window.diagnostics().empty(),
            "clanmain selected row render or zero diagnostics check failed");
    }

    {
        // Real mail RadioGroup mutual exclusion and mail LISTVIEW double click.
        dhsh::MessageBus bus;
        int rg_can = 0, rg_group = 0, mail_dbclk = 0;
        bus.subscribe("mail_main_send_groupmoney", "FSM_RADIOCANCHANGE",
            [&](const dhsh::UiMessage&) { ++rg_can; });
        bus.subscribe("mail_main_send_groupmoney", "FSM_RADIOGROUP",
            [&](const dhsh::UiMessage&) { ++rg_group; });
        bus.subscribe("mail_main_list", "FSM_MOUSE_DBCLK",
            [&](const dhsh::UiMessage&) { ++mail_dbclk; });
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/mail/mail_main.scp"),
            resources, bus);
        auto* rg = dynamic_cast<dhsh::RadioGroup*>(
            window.behavior_for("mail_main_send_groupmoney"));
        check(rg != nullptr && rg->child_count() == 2,
            "mail groupmoney RadioGroup behavior missing");
        ensure_widget_shown(window, window.find_widget("mail_main_send_groupmoney"));
        dhsh::Widget* c0 = rg->child(0);
        dhsh::Widget* c1 = rg->child(1);
        const bool initial0 = c0->checked();
        const int target_idx = initial0 ? 1 : 0;
        dhsh::Widget* target_cb = rg->child(static_cast<std::size_t>(target_idx));
        const dhsh::LogicalRect tb = target_cb->bounds();
        const dhsh::LogicalPoint tcenter{tb.x + tb.width / 2, tb.y + tb.height / 2};
        make_topmost_at(window, target_cb, tcenter);
        window.handle_event(mouse_event(Type::left_button_down, tcenter));
        window.handle_event(mouse_event(Type::left_button_up, tcenter));
        check(target_cb->checked() && c0->checked() != target_cb->checked()
                && rg->current_checked() == target_idx
                && rg_can == 1 && rg_group == 1,
            "real mail RadioGroup click did not mutually switch children and emit FSMs");

        auto* lv = dynamic_cast<dhsh::ListView*>(window.behavior_for("mail_main_list"));
        ensure_widget_shown(window, window.find_widget("mail_main_list"));
        lv->add_text("mail0", "tip0");
        lv->add_text("mail1", "tip1");
        const auto mr = lv->item_rect(0);
        check(mr.has_value(), "mail list item rect missing");
        const dhsh::LogicalPoint mcenter{mr->x + 20, mr->y + 4};
        make_topmost_at(window, window.find_widget("mail_main_list"), mcenter);
        window.handle_event(mouse_event(Type::left_button_down, mcenter));
        window.handle_event(mouse_event(Type::left_button_up, mcenter));
        dhsh::WindowEvent dbl = mouse_event(Type::left_button_double_click, mcenter);
        window.handle_event(dbl);
        check(mail_dbclk == 1 && window.diagnostics().empty(),
            "real mail_main_list FSM_MOUSE_DBCLK not delivered cleanly");
    }

    {
        // Real starMoon NEEDONE groups and task TREEVIEW/LISTVIEW/RICHTEXT nodes.
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(
            resources, "ui/stargod/starmoon/starMoonMain.scp"), resources, bus);
        auto* rg = dynamic_cast<dhsh::RadioGroup*>(window.behavior_for("res_group_0"));
        check(rg != nullptr && rg->need_one() && rg->child_count() == 3
                && rg->current_checked() >= 0,
            "starMoon res_group_0 NEEDONE group initial state invalid");
        ensure_widget_shown(window, window.find_widget("res_group_0"));
        const int next_idx = rg->current_checked() == 0 ? 1 : 0;
        dhsh::Widget* target_w = rg->child(static_cast<std::size_t>(next_idx));
        const auto b = target_w->bounds();
        const dhsh::LogicalPoint c{b.x + b.width / 2, b.y + b.height / 2};
        window.handle_event(mouse_event(Type::left_button_down, c));
        window.handle_event(mouse_event(Type::left_button_up, c));
        check(rg->current_checked() == next_idx && target_w->checked()
                && window.diagnostics().empty(),
            "starMoon real NEEDONE radio switch failed");
    }
    {
        dhsh::MessageBus bus;
        int tv_up = 0;
        bus.subscribe("task_list", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) { ++tv_up; });
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/task/task_main.scp"),
            resources, bus);
        auto* tv = dynamic_cast<dhsh::TreeView*>(window.behavior_for("task_list"));
        check(tv != nullptr && window.diagnostics().empty(),
            "task_list TREEVIEW behavior missing");
        ensure_widget_shown(window, window.find_widget("task_list"));
        const int root = tv->add_node("QuestRoot");
        const int child = tv->add_node("QuestChild", root);
        check(tv->visible_row_count() == 2, "task_list tree visible rows mismatch");
        const auto row1 = tv->row_rect(1);
        check(row1.has_value(), "task_list row 1 rect missing");
        const dhsh::LogicalPoint p{row1->x + 30, row1->y + 4};
        window.handle_event(mouse_event(Type::left_button_down, p));
        window.handle_event(mouse_event(Type::left_button_up, p));
        check(tv->selected_node() == child && tv_up == 1 && window.diagnostics().empty(),
            "task_list real TREEVIEW selection and FSM_MOUSE_UP failed");

        int lv_count = 0, rt_count = 0;
        for (const auto& w : window.widgets()) {
            if (w.type() == dhsh::WidgetType::list_view) ++lv_count;
            if (w.type() == dhsh::WidgetType::rich_text) ++rt_count;
        }
        check(lv_count == 4 && rt_count == 4, "task_main expected 4 LISTVIEW and 4 RICHTEXT widgets");
    }
}


void test_scroll_range_buttons_drag_wheel_messages() {
    MapResources resources;
    resources.add("ui/sc/btn.tga", solid_tga_bytes(16, 16, 200, 60, 60));
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,260,300
 WINDOW TYPE=SCROLL
  NAME="sc"
  RECT=10,10,16,140
  CLIENTRECT=0,0,0,140
  VALUERGN="0,100"
  PAGESIZE="10"
  VALUE="20"
  FIXEDPART TYPE=BUTTON
   RECT=0,0,16,16
   BMP="ui/sc/btn.tga"
  END
  FIXEDPART TYPE=BUTTON
   RECT=0,124,16,16
   BMP="ui/sc/btn.tga"
  END
  FIXEDPART TYPE=TWOSTBTN
   RECT=0,0,16,12
  END
  MESSAGE FSM_SCROLL -1 CODE "OnSc"
 END
 WINDOW TYPE=SCROLL
  NAME="hsc"
  RECT=10,180,140,16
  CLIENTRECT=0,0,140,0
  VALUERGN="0,50"
  PAGESIZE="5"
  VALUE="0"
  FIXEDPART TYPE=BUTTON
   RECT=0,0,16,16
   BMP="ui/sc/btn.tga"
  END
  FIXEDPART TYPE=BUTTON
   RECT=124,0,16,16
   BMP="ui/sc/btn.tga"
  END
  FIXEDPART TYPE=TWOSTBTN
   RECT=0,0,12,16
  END
 END
END
)SCP";
    dhsh::MessageBus bus;
    std::vector<std::pair<int, int>> scroll_events; // (event_value=orientation, item_index=value)
    bus.subscribe("sc", "FSM_SCROLL", [&](const dhsh::UiMessage& m) {
        scroll_events.emplace_back(m.event_value, m.item_index);
    });
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "sc.scp"),
        resources, bus);
    auto* bar = dynamic_cast<dhsh::ScrollControl*>(window.behavior_for("sc"));
    auto* hbar = dynamic_cast<dhsh::ScrollControl*>(window.behavior_for("hsc"));
    check(bar != nullptr && hbar != nullptr && window.diagnostics().empty(),
        "SCROLL ScrollControl behaviors missing or diagnostics present");
    check(!bar->is_horizontal() && bar->orientation() == 0
            && bar->min_value() == 0 && bar->max_value() == 100
            && bar->page_size() == 10 && bar->value() == 20
            && hbar->is_horizontal() && hbar->orientation() == 1,
        "SCROLL VALUERGN/PAGESIZE/VALUE/orientation defaults mismatch");

    check(bar->client_rect_abs() == dhsh::LogicalRect{10, 10, 16, 140}
            && bar->dec_button_rect() == dhsh::LogicalRect{10, 10, 16, 16}
            && bar->inc_button_rect() == dhsh::LogicalRect{10, 134, 16, 16}
            && bar->track_rect() == dhsh::LogicalRect{10, 26, 16, 108}
            && bar->travel_span() == 96,
        "SCROLL track/button/thumb travel geometry mismatch");

    using Type = dhsh::WindowEvent::Type;
    window.handle_event(mouse_event(Type::left_button_down, {18, 18}));
    window.handle_event(mouse_event(Type::left_button_up, {18, 18}));
    check(bar->value() == 19 && scroll_events.size() == 1
            && scroll_events[0].first == 0 && scroll_events[0].second == 19,
        "SCROLL dec button step or FSM_SCROLL value mismatch");

    window.handle_event(mouse_event(Type::left_button_down, {18, 142}));
    window.handle_event(mouse_event(Type::left_button_up, {18, 142}));
    check(bar->value() == 20 && scroll_events.size() == 2,
        "SCROLL inc button step failed");

    // Track page click above thumb (thumb y~45) -> -page; below thumb -> +page.
    window.handle_event(mouse_event(Type::left_button_down, {18, 30}));
    window.handle_event(mouse_event(Type::left_button_up, {18, 30}));
    check(bar->value() == 10, "SCROLL track page-down click failed");
    window.handle_event(mouse_event(Type::left_button_down, {18, 120}));
    window.handle_event(mouse_event(Type::left_button_up, {18, 120}));
    check(bar->value() == 20, "SCROLL track page-up click failed");

    // Programmatic set_value is silent and range-checked.
    check(bar->set_value(0) && bar->value() == 0 && scroll_events.size() == 4
            && !bar->set_value(150) && bar->value() == 0,
        "SCROLL programmatic set_value must be silent and reject out-of-range");
    const auto tr0 = bar->thumb_rect();
    check(tr0.y == 26, "SCROLL thumb at min should sit at track top");

    // Thumb drag: move +48px (half of 96px travel) -> value 50 via native formula.
    window.handle_event(mouse_event(Type::left_button_down, {18, tr0.y + 5}));
    check(bar->dragging(), "SCROLL thumb press did not start drag");
    const std::size_t before_drag_msgs = scroll_events.size();
    window.handle_event(mouse_event(Type::mouse_move, {18, tr0.y + 5 + 48}));
    check(bar->dragging() && bar->value() == 50
            && scroll_events.size() > before_drag_msgs
            && scroll_events.back().second == 50,
        "SCROLL thumb drag +48px did not map to value 50 and emit FSM_SCROLL");
    window.handle_event(mouse_event(Type::mouse_move, {18, 600}));
    check(bar->value() == 100, "SCROLL thumb drag past end did not clamp to max");
    window.handle_event(mouse_event(Type::left_button_up, {18, 200}));
    check(!bar->dragging(), "SCROLL mouse release did not end thumb drag");

    // Page size native bounds (0 < page <= max-min).
    check(!bar->set_page_size(0) && !bar->set_page_size(101)
            && bar->page_size() == 10, "SCROLL invalid page size accepted");
    check(bar->set_range(80, 20) && bar->min_value() == 20 && bar->max_value() == 80
            && bar->value() <= 80 && bar->value() >= 20,
        "SCROLL set_range endpoint ordering/clamping mismatch");

    // Wheel steps one unit on SCROLL.
    bar->set_value(40);
    const int before_w = bar->value();
    window.handle_event(wheel_event({18, 60}, -120));
    check(bar->value() == before_w + 1, "SCROLL wheel down did not step +1");

    // Horizontal SCROLL drag along X and native orientation value 1.
    bar->set_range(0, 100);
    hbar->set_value(0);
    const auto htr = hbar->thumb_rect();
    dhsh::MessageBus hbus;
    (void)hbus;
    window.handle_event(mouse_event(Type::left_button_down, {htr.x + 5, htr.y + 7}));
    window.handle_event(mouse_event(Type::mouse_move, {htr.x + 5 + 48, htr.y + 7}));
    window.handle_event(mouse_event(Type::left_button_up, {htr.x + 53, htr.y + 7}));
    check(hbar->value() == 25 && bar->value() != 25, // hbar: 51*48/96 = 25
        "horizontal SCROLL thumb drag along X failed");
    check(bus.diagnostics().empty(), "SCROLL tests produced unexpected bus diagnostics");
}

void test_scroll_linked_list_autohide_and_listviewex_guard() {
    MapResources resources;
    resources.add("ui/sc/btn.tga", solid_tga_bytes(16, 16, 180, 180, 180));
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,420,260
 WINDOW TYPE=LISTVIEW
  NAME="lv"
  RECT=10,10,150,120
  CLIENTRECT=0,0,120,120
  LINEHEIGHT=12
  SHOWVERSC=2
  FIXEDPART TYPE=SCROLL
   NAME="lv_sc"
   RECT=120,0,16,120
   CLIENTRECT=0,0,0,120
   PAGESIZE="5"
   FIXEDPART TYPE=BUTTON
    RECT=0,0,16,16
    BMP="ui/sc/btn.tga"
   END
   FIXEDPART TYPE=BUTTON
    RECT=0,104,16,16
    BMP="ui/sc/btn.tga"
   END
   FIXEDPART TYPE=TWOSTBTN
    RECT=0,0,16,14
   END
   MESSAGE FSM_SCROLL -1 CODE "OnLvSc"
  END
 END
 WINDOW TYPE=LISTVIEW
  NAME="lv_force"
  RECT=170,10,80,80
  CLIENTRECT=0,0,60,80
  SHOWVERSC=1
  FIXEDPART TYPE=SCROLL
   NAME="force_sc"
   RECT=60,0,16,80
   CLIENTRECT=0,0,0,80
  END
 END
 WINDOW TYPE=IMGLIST
  NAME="im"
  RECT=260,10,100,50
  CLIENTRECT=0,0,100,50
  PICRECT=0,0,20,20
  AUTOSCROLL="1"
  MESSAGE FSM_LISTSCROLL -1 CODE "OnImgLs"
 END
 WINDOW TYPE=LISTVIEWEX
  NAME="lvx"
  RECT=10,150,120,80
  CLIENTRECT=0,0,100,80
  FIXEDPART TYPE=SCROLL
   NAME="lvx_sc"
   RECT=100,0,16,80
   FIXEDPART TYPE=TWOSTBTN
    RECT=0,0,14,20
   END
  END
 END
END
)SCP";
    dhsh::MessageBus bus;
    int sc_scroll_count = 0, last_sc_val = -1;
    int list_scroll_count = 0, last_ls_val = -1;
    bus.subscribe("lv_sc", "FSM_SCROLL", [&](const dhsh::UiMessage& m) {
        ++sc_scroll_count; last_sc_val = m.item_index;
    });
    bus.subscribe("im", "FSM_LISTSCROLL", [&](const dhsh::UiMessage& m) {
        ++list_scroll_count; last_ls_val = m.item_index;
    });
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "links.scp"),
        resources, bus);
    auto* lv = dynamic_cast<dhsh::ListView*>(window.behavior_for("lv"));
    auto* bar = dynamic_cast<dhsh::ScrollControl*>(window.behavior_for("lv_sc"));
    check(lv != nullptr && bar != nullptr && window.diagnostics().empty(),
        "linked LISTVIEW child SCROLL behaviors missing");

    dhsh::Widget* bar_w = window.find_widget("lv_sc");
    dhsh::Widget* force_w = window.find_widget("force_sc");
    check(!bar_w->visible() && bar->max_value() == 0 && force_w->visible(),
        "SHOWVERSC=2 auto-hide on empty list or SHOWVERSC=1 always-show mismatch");

    for (int i = 0; i < 20; ++i) lv->add_text("row" + std::to_string(i));
    check(lv->max_scroll_offset() == 10, "linked list expected max scroll offset 10");
    window.sync_linked_scrollbars();
    check(bar_w->visible() && bar->max_value() == 10 && bar->value() == lv->scroll_offset(),
        "SHOWVERSC=2 auto-show after overflow or range sync failed");

    // Drag linked SCROLL thumb: list follows bar and SCROLL emits FSM_SCROLL.
    const auto tr = bar->thumb_rect();
    window.handle_event(mouse_event(dhsh::WindowEvent::Type::left_button_down, {tr.x + 7, tr.y + 5}));
    window.handle_event(mouse_event(dhsh::WindowEvent::Type::mouse_move, {tr.x + 7, tr.y + 5 + 25}));
    window.handle_event(mouse_event(dhsh::WindowEvent::Type::left_button_up, {tr.x + 7, tr.y + 30}));
    check(bar->value() > 0 && lv->scroll_offset() == bar->value()
            && sc_scroll_count > 0 && last_sc_val == bar->value(),
        "SCROLL thumb drag did not drive linked ListView offset and FSM_SCROLL");

    // Wheel on list body updates linked SCROLL position silently in sync.
    const int before_off = lv->scroll_offset();
    window.handle_event(wheel_event({60, 60}, -120));
    check(lv->scroll_offset() == before_off + 1 && bar->value() == lv->scroll_offset(),
        "ListView wheel scroll did not sync linked SCROLL thumb value");

    // ImageList wheel emits FSM_LISTSCROLL when declared.
    auto* im = dynamic_cast<dhsh::ImageList*>(window.behavior_for("im"));
    check(im != nullptr, "IMGLIST behavior missing in link fixture");
    for (int i = 0; i < 30; ++i) im->add_item({{}, "", ""});
    window.handle_event(wheel_event({270, 20}, -120));
    check(im->scroll_offset() == 1 && list_scroll_count == 1 && last_ls_val == 1,
        "IMGLIST wheel FSM_LISTSCROLL notice mismatch");

    // LISTVIEWEX child SCROLL must keep ListViewEx ownership (no ScrollControl).
    check(window.behavior_for("lvx_sc") == nullptr
            && dynamic_cast<dhsh::ListViewEx*>(window.behavior_for("lvx")) != nullptr,
        "ListViewEx child SCROLL must not be hijacked by generic ScrollControl");
    check(bus.diagnostics().empty(), "scroll link fixture produced bus diagnostics");
}

void test_ratebar_render_states_and_messages() {
    MapResources resources;
    resources.add("ui/rb/bar.tga", solid_tga_bytes(100, 12, 40, 220, 230));
    resources.add("ui/rb/vbar.tga", solid_tga_bytes(12, 100, 220, 80, 40));
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,260,160
 WINDOW TYPE=RATEBAR
  NAME="rb"
  RECT=10,10,100,12
  BMP="ui/rb/bar.tga"
  VALUERGN="0,200"
  VALUE="50"
  PICWIDTH="100"
  SHOWTYPE="0"
  ALIGNTYPE="0x11"
  MESSAGE FSM_MOUSE_UP 2 CODE "OnRbRight"
  MESSAGE FSM_MOUSE_DBCLK -1 CODE "OnRbDb"
 END
 WINDOW TYPE=RATEBAR
  NAME="vrb"
  RECT=130,10,12,100
  BMP="ui/rb/vbar.tga"
  VALUERGN="0,100"
  VALUE="25"
  SHOWTYPE="1"
 END
 WINDOW TYPE=RATEBAR
  NAME="rb_dis"
  RECT=10,30,100,12
  BMP="ui/rb/bar.tga"
  VALUERGN="0,100"
  VALUE="50"
  ENABLE="0"
  MESSAGE FSM_MOUSE_UP 2 CODE "OnDisUp"
 END
END
)SCP";
    dhsh::MessageBus bus;
    int rb_right = 0, rb_db = 0, dis_right = 0;
    bus.subscribe("rb", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) { ++rb_right; });
    bus.subscribe("rb", "FSM_MOUSE_DBCLK", [&](const dhsh::UiMessage&) { ++rb_db; });
    bus.subscribe("rb_dis", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) { ++dis_right; });
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "rb.scp"),
        resources, bus);
    auto* rb = dynamic_cast<dhsh::RateBar*>(window.behavior_for("rb"));
    auto* vrb = dynamic_cast<dhsh::RateBar*>(window.behavior_for("vrb"));
    check(rb != nullptr && vrb != nullptr && window.diagnostics().empty(),
        "RATEBAR RateBar behaviors missing or diagnostics");
    check(rb->value() == 50 && rb->min_value() == 0 && rb->max_value() == 200
            && rb->pic_width() == 100 && rb->show_type() == 0
            && rb->fill_rect() == dhsh::LogicalRect{10, 10, 25, 12}
            && vrb->show_type() == 1
            && vrb->fill_rect() == dhsh::LogicalRect{130, 85, 12, 25},
        "RATEBAR range/value/fill rect or SHOWTYPE vertical geometry mismatch");

    dhsh::SoftwareRenderer renderer(260, 160);
    window.render(renderer);
    check(render_pixel(renderer, 15, 15) == std::array<unsigned, 3>{40, 220, 230}
            && render_pixel(renderer, 60, 15) == std::array<unsigned, 3>{0, 0, 0},
        "RATEBAR SHOWTYPE=0 did not clip bar image to proportional width");
    check(render_pixel(renderer, 135, 105) == std::array<unsigned, 3>{220, 80, 40}
            && render_pixel(renderer, 135, 40) == std::array<unsigned, 3>{0, 0, 0},
        "RATEBAR SHOWTYPE=1 vertical fill anchor/color mismatch");

    rb->set_value(100);
    check(rb->fill_rect().width == 50, "RATEBAR set_value(100/200) fill width should be 50");
    rb->set_value(999);
    check(rb->value() == 200 && rb->fill_rect().width == 100,
        "RATEBAR set_value above max did not clamp to max");
    rb->set_value(0);
    check(rb->fill_rect().width == 0, "RATEBAR value=min must draw no fill");

    using Type = dhsh::WindowEvent::Type;
    dhsh::WindowEvent rd = mouse_event(Type::right_button_down, {20, 15});
    dhsh::WindowEvent ru = mouse_event(Type::right_button_up, {20, 15});
    window.handle_event(rd);
    window.handle_event(ru);
    check(rb_right == 1, "RATEBAR FSM_MOUSE_UP 2 not delivered");
    dhsh::WindowEvent dbl = mouse_event(Type::left_button_double_click, {20, 15});
    window.handle_event(dbl);
    check(rb_db == 1, "RATEBAR FSM_MOUSE_DBCLK not delivered");
    window.handle_event(mouse_event(Type::right_button_down, {20, 35}));
    window.handle_event(mouse_event(Type::right_button_up, {20, 35}));
    check(dis_right == 0, "ENABLE=0 RATEBAR dispatched FSM_MOUSE_UP");
    check(bus.diagnostics().empty(), "RATEBAR tests produced bus diagnostics");
}

void test_spin_buttons_limits_format_and_messages() {
    MapResources resources;
    resources.add("ui/sc/btn.tga", solid_tga_bytes(16, 10, 150, 150, 210));
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,360,120
 WINDOW TYPE=SPIN
  NAME="sp"
  RECT=10,10,100,22
  LIMIT="0,10"
  NUMBER="5"
  SHOWMODE="6"
  MESSAGE FSM_SPIN_CHANGE -1 CODE "OnSpin"
  FIXEDPART TYPE=BUTTON
   RECT=60,11,15,10
   BMP="ui/sc/btn.tga"
  END
  FIXEDPART TYPE=BUTTON
   RECT=60,1,15,10
   BMP="ui/sc/btn.tga"
  END
  FIXEDPART TYPE=EDIT
   RECT=1,5,50,16
   READONLY="1"
  END
 END
 WINDOW TYPE=SPIN
  NAME="sp2"
  RECT=140,10,100,22
  LIMIT="1,3"
  NUMBER="2"
  SHOWMODE="2"
 END
 WINDOW TYPE=SPIN
  NAME="sp1"
  RECT=140,45,100,22
  LIMIT="1,3"
  NUMBER="2"
  SHOWMODE="1"
 END
END
)SCP";
    dhsh::MessageBus bus;
    std::vector<int> changes;
    bus.subscribe("sp", "FSM_SPIN_CHANGE", [&](const dhsh::UiMessage& m) {
        changes.push_back(m.item_index);
    });
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "sp.scp"),
        resources, bus);
    auto* sp = dynamic_cast<dhsh::Spin*>(window.behavior_for("sp"));
    auto* sp2 = dynamic_cast<dhsh::Spin*>(window.behavior_for("sp2"));
    auto* sp1 = dynamic_cast<dhsh::Spin*>(window.behavior_for("sp1"));
    check(sp != nullptr && sp2 != nullptr && sp1 != nullptr && window.diagnostics().empty(),
        "SPIN Spin behaviors missing");
    check(sp->value() == 5 && sp->display_text() == "5%/10%"
            && sp->edit_widget() != nullptr && sp->edit_widget()->text() == "5%/10%"
            && sp2->display_text() == "2/3" && sp1->display_text() == "1/2",
        "SPIN SHOWMODE format or LIMIT/NUMBER initialization mismatch");
    check(sp->dec_button() != nullptr && sp->inc_button() != nullptr
            && sp->dec_button()->name() != sp->inc_button()->name(),
        "SPIN child DEC/INC buttons missing");

    using Type = dhsh::WindowEvent::Type;
    const auto ib = sp->inc_button()->bounds();
    const dhsh::LogicalPoint ic{ib.x + ib.width / 2, ib.y + ib.height / 2};
    window.handle_event(mouse_event(Type::left_button_down, ic));
    window.handle_event(mouse_event(Type::left_button_up, ic));
    check(sp->value() == 6 && changes.size() == 1 && changes[0] == 6
            && sp->edit_widget()->text() == "6%/10%",
        "SPIN INC click did not step to 6 and emit FSM_SPIN_CHANGE");

    const auto db = sp->dec_button()->bounds();
    const dhsh::LogicalPoint dc{db.x + db.width / 2, db.y + db.height / 2};
    window.handle_event(mouse_event(Type::left_button_down, dc));
    window.handle_event(mouse_event(Type::left_button_up, dc));
    check(sp->value() == 5 && changes.size() == 2 && changes[1] == 5,
        "SPIN DEC click did not step back to 5");

    // Silent programmatic set and boundary clamp without duplicate messages.
    check(sp->set_value(10, false) && sp->value() == 10 && changes.size() == 2,
        "SPIN programmatic set_value(10) must be silent");
    window.handle_event(mouse_event(Type::left_button_down, ic));
    window.handle_event(mouse_event(Type::left_button_up, ic));
    check(sp->value() == 10 && changes.size() == 2,
        "SPIN at max INC must not change value or emit FSM_SPIN_CHANGE");

    // Native LIMIT setter clamps current value with notify flag 1.
    check(sp->set_limit(0, 4) && sp->value() == 4 && changes.size() == 2
            && sp->display_text() == "4%/4%",
        "SPIN LIMIT clamp to new max failed");
    check(bus.diagnostics().empty() && window.diagnostics().empty(),
        "SPIN tests produced diagnostics");
}

void test_macro_messages_and_legal_overlap_zorder() {
    MapResources resources;
    resources.add("ui/sc/btn.tga", solid_tga_bytes(32, 24, 120, 180, 240));
    resources.add("config/ui/test/defines.scp",
        "#define DOCK_ITEM 0\n#define DROP_ITEM 1\n#define MAX_PAGE 0x20\n#define STR_NUM \"7\"\n"
        "#define EXPR 1 | 2\n#define true \"1\"\n");
    const std::string main_scp = R"SCP(#include "config/ui/test/defines.scp"
WINDOW TYPE=WIN
 NAME="w"
 RECT=0,0,300,200
 WINDOW TYPE=TXTLIST
  NAME="lst"
  RECT=5,5,80,80
  ADDTEXT="A"
  ADDTEXT="B"
  MESSAGE FSM_ITEMDOCK DOCK_ITEM CODE "OnDock"
  MESSAGE FSM_ITEMDOCK DROP_ITEM CODE "OnDrop"
  MESSAGE FSM_TREEVIEW MAX_PAGE CODE "OnMax"
  MESSAGE FSM_MOUSE_UP STR_NUM CODE "OnStrNum"
  MESSAGE FSM_MOUSE_UP UNDEFINED_MACRO CODE "OnBad"
 END
 WINDOW TYPE=BUTTON
  NAME="mode_1"
  RECT=150,20,60,24
  BMP="ui/sc/btn.tga"
  MESSAGE FSM_MOUSE_UP 1 CODE "OnMode1"
 END
 WINDOW TYPE=BUTTON
  NAME="mode_2"
  RECT=150,20,60,24
  BMP="ui/sc/btn.tga"
  MESSAGE FSM_MOUSE_UP 1 CODE "OnMode2"
 END
 WINDOW TYPE=BUTTON
  NAME="tab_x"
  RECT=150,60,60,24
  BMP="ui/sc/btn.tga"
  MESSAGE FSM_BTN_MSG 1 CODE "OnSharedTab"
 END
 WINDOW TYPE=BUTTON
  NAME="tab_y"
  RECT=150,60,60,24
  BMP="ui/sc/btn.tga"
  MESSAGE FSM_BTN_MSG 1 CODE "OnSharedTab"
 END
END
)SCP";
    resources.add("ui/test/main.scp", main_scp);
    dhsh::ScpDocument doc = dhsh::ScpParser::load(resources, "ui/test/main.scp");
    check(doc.defines.count("DOCK_ITEM") == 1 && doc.defines.at("DOCK_ITEM") == "0"
            && doc.defines.at("DROP_ITEM") == "1" && doc.defines.at("MAX_PAGE") == "32"
            && doc.defines.at("STR_NUM") == "7" && doc.defines.count("EXPR") == 0,
        "cross-file numeric #define map mismatch");

    dhsh::MessageBus bus;
    int mode1 = 0, mode2 = 0, tab_btn = 0, item_dock_bus = 0;
    bus.subscribe("mode_1", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) { ++mode1; });
    bus.subscribe("mode_2", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) { ++mode2; });
    bus.subscribe("tab_x", "FSM_BTN_MSG", [&](const dhsh::UiMessage&) { ++tab_btn; });
    bus.subscribe("tab_y", "FSM_BTN_MSG", [&](const dhsh::UiMessage&) { ++tab_btn; });
    bus.subscribe("lst", "FSM_ITEMDOCK", [&](const dhsh::UiMessage&) { ++item_dock_bus; });
    dhsh::ScpWindow window(std::move(doc), resources, bus);

    // Exactly ONE Unsupported MESSAGE diagnostic (the genuinely unknown macro).
    check(window.diagnostics().size() == 1
            && diag_count_containing(window, "Unsupported MESSAGE") == 1
            && diag_count_containing(window, "UNDEFINED_MACRO") == 1,
        "unknown numeric macro MESSAGE must still report Unsupported MESSAGE");

    int decl0 = 0, decl1 = 0, decl32 = 0, decl7 = 0;
    for (const auto& m : window.message_declarations()) {
        if (m.type == "FSM_ITEMDOCK" && m.value == 0) ++decl0;
        if (m.type == "FSM_ITEMDOCK" && m.value == 1) ++decl1;
        if (m.type == "FSM_TREEVIEW" && m.value == 32) ++decl32;
        if (m.type == "FSM_MOUSE_UP" && m.value == 7) ++decl7;
    }
    check(decl0 == 1 && decl1 == 1 && decl32 == 1 && decl7 == 1,
        "macro-expanded MESSAGE declaration values mismatch");

    // mode_1/mode_2: same skin, indexed names, different TIPS/CODE -> legal overlap.
    // tab_x/tab_y: same skin and same FSM_BTN_MSG CODE -> legal overlap.
    check(window.find_widget("mode_1")->supported() && window.find_widget("mode_2")->supported()
            && window.find_widget("tab_x")->supported() && window.find_widget("tab_y")->supported(),
        "legal alternative overlap buttons were marked unsupported");

    using Type = dhsh::WindowEvent::Type;
    // Topmost visible (last declared) mode_2 receives click at shared center.
    window.handle_event(mouse_event(Type::left_button_down, {175, 32}));
    window.handle_event(mouse_event(Type::left_button_up, {175, 32}));
    check(mode2 == 1 && mode1 == 0, "overlap Z-order did not pick last-declared mode_2");

    window.set_widget_subtree_visible("mode_2", false);
    window.handle_event(mouse_event(Type::left_button_down, {175, 32}));
    window.handle_event(mouse_event(Type::left_button_up, {175, 32}));
    check(mode1 == 1 && mode2 == 1,
        "hiding top overlap button did not let next visible button receive click");

    // Indexed rule vs same-action rule: mode_2 hidden, click tab pair.
    window.handle_event(mouse_event(Type::left_button_down, {175, 72}));
    window.handle_event(mouse_event(Type::left_button_up, {175, 72}));
    check(tab_btn == 1, "same-action overlap tab pair click failed");

    // Click parsed FSM_ITEMDOCK declaration control: selection may fire, dock never.
    window.handle_event(mouse_event(Type::left_button_down, {20, 20}));
    window.handle_event(mouse_event(Type::left_button_up, {20, 20}));
    check(item_dock_bus == 0, "FSM_ITEMDOCK declaration must never be emitted by click");
}

void test_real_tail_controls_macro_overlap_golden(const std::string& shdata) {
    dhsh::PakResourceProvider resources(
        shdata, {"800config.pak", "config.pak", "ui.pak"});
    using Type = dhsh::WindowEvent::Type;

    const char* zero_panels[] = {
        "ui/task/task_main.scp", "ui/clan/clanmain.scp", "ui/mail/mail_main.scp",
        "ui/ib/ib_main3.scp", "ui/stargod/palace.scp", "ui/stargod/Main.scp",
        "ui/stargod/starmoon/starMoonMain.scp", "ui/xingpan/xingpan.scp",
        "ui/user/vip.scp", "ui/user/attr.scp", "ui/user/gam.scp",
        "ui/property/normal2.scp",
    };
    for (const char* p : zero_panels) {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, p), resources, bus);
        check(window.diagnostics().empty(), std::string("expected zero diagnostics: ") + p);
    }

    {
        // Real ib_main3 tab3_9/10/11 overlap Z-order and runtime show/hide.
        dhsh::MessageBus bus;
        int t9 = 0, t10 = 0, t11 = 0;
        bus.subscribe("tab3_9", "FSM_BTN_MSG", [&](const dhsh::UiMessage&) { ++t9; });
        bus.subscribe("tab3_10", "FSM_BTN_MSG", [&](const dhsh::UiMessage&) { ++t10; });
        bus.subscribe("tab3_11", "FSM_BTN_MSG", [&](const dhsh::UiMessage&) { ++t11; });
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/ib/ib_main3.scp"),
            resources, bus);
        dhsh::Widget* b9 = window.find_widget("tab3_9");
        dhsh::Widget* b10 = window.find_widget("tab3_10");
        dhsh::Widget* b11 = window.find_widget("tab3_11");
        check(b9 && b10 && b11 && b9->supported() && b10->supported() && b11->supported()
                && b11->image() != nullptr,
            "ib_main3 tab3_9/10/11 must all be supported with APG skin loaded");
        ensure_widget_shown(window, b11);
        ensure_widget_shown(window, b9);
        ensure_widget_shown(window, b10);
        const dhsh::LogicalRect rb = b11->bounds();
        const dhsh::LogicalPoint pt{rb.x + rb.width / 2, rb.y + rb.height / 2};
        window.handle_event(mouse_event(Type::left_button_down, pt));
        window.handle_event(mouse_event(Type::left_button_up, pt));
        check(t11 == 1 && t10 == 0 && t9 == 0,
            "ib_main3 topmost tab3_11 did not receive FSM_BTN_MSG at shared RECT");

        window.set_widget_subtree_visible("tab3_11", false);
        window.handle_event(mouse_event(Type::left_button_down, pt));
        window.handle_event(mouse_event(Type::left_button_up, pt));
        check(t10 == 1 && t11 == 1,
            "hiding tab3_11 did not expose tab3_10 as topmost hit target");
        check(window.diagnostics().empty(), "ib_main3 gained diagnostics after tab clicks");
    }

    {
        // Real xingpan btn_i1/2/3 topmost Z-order hit via distinct TIPS.
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/xingpan/xingpan.scp"),
            resources, bus);
        dhsh::Widget* b1 = window.find_widget("btn_i1");
        dhsh::Widget* b2 = window.find_widget("btn_i2");
        dhsh::Widget* b3 = window.find_widget("btn_i3");
        check(b1 && b2 && b3 && b1->supported() && b2->supported() && b3->supported(),
            "xingpan btn_i1/2/3 must be supported");
        ensure_widget_shown(window, b3);
        ensure_widget_shown(window, b2);
        ensure_widget_shown(window, b1);
        const auto tip_text_of = [](const dhsh::Widget* w) {
            std::string text = dhsh::scp_unquote(*w->node().property("TIPS"));
            for (std::size_t esc = 0; (esc = text.find("\\n", esc)) != std::string::npos; ++esc) {
                text.replace(esc, 2, "\n");
            }
            return std::optional<std::string>(text);
        };
        // Rank the three buttons by their position in window.widgets() (native
        // child list order: later child is painted/hit on top).
        std::vector<dhsh::Widget*> ranked;
        for (const auto& w : window.widgets()) {
            if (&w == b1 || &w == b2 || &w == b3) ranked.push_back(const_cast<dhsh::Widget*>(&w));
        }
        check(ranked.size() == 3, "ranked btn_i order failed");
        const dhsh::Widget* top_first = ranked.back();
        const dhsh::Widget* top_second = ranked[1];
        const dhsh::Widget* top_third = ranked[0];
        // Find a point inside shared RECT not shadowed by higher overlay icons.
        const dhsh::LogicalRect rb = b1->bounds();
        dhsh::LogicalPoint chosen{-1, -1};
        for (int dy = 3; dy < rb.height - 2 && chosen.x < 0; dy += 5) {
            for (int dx = 3; dx < rb.width - 2; dx += 5) {
                const dhsh::LogicalPoint cand{rb.x + dx, rb.y + dy};
                window.handle_event(mouse_event(Type::mouse_move, cand));
                if (window.hovered_tooltip() == tip_text_of(top_first)) { chosen = cand; break; }
            }
        }
        check(chosen.x >= 0, "no unshadowed point found for topmost btn_i button");
        window.handle_event(mouse_event(Type::mouse_move, chosen));
        const auto tip_top = window.hovered_tooltip();
        window.set_widget_subtree_visible(top_first->name(), false);
        window.handle_event(mouse_event(Type::mouse_move, chosen));
        const auto tip_second = window.hovered_tooltip();
        window.set_widget_subtree_visible(top_second->name(), false);
        window.handle_event(mouse_event(Type::mouse_move, chosen));
        const auto tip_third = window.hovered_tooltip();
        check(tip_top == tip_text_of(top_first) && tip_second == tip_text_of(top_second)
                && tip_third == tip_text_of(top_third)
                && *tip_top != *tip_second && *tip_second != *tip_third,
            "xingpan btn_i Z-order hit did not follow child-list topmost order and visibility");
        check(window.diagnostics().empty(), "xingpan must remain diagnostic-free");
    }

    {
        // Real syset.scp standalone SCROLL with declared FSM_SCROLL OnMusicVol/EffectVol.
        dhsh::ScpDocument probe_doc = dhsh::ScpParser::load(resources, "ui/system/syset.scp");
        std::string sc_name;
        for (const auto& root : probe_doc.windows) {
            std::function<void(const dhsh::ScpNode&)> walk = [&](const dhsh::ScpNode& n) {
                if (!sc_name.empty()) return;
                if (n.type == "SCROLL") {
                    for (const auto& [k, v] : n.properties) {
                        if (k == "MESSAGE" && v.find("FSM_SCROLL") != std::string::npos
                            && n.property("NAME") != nullptr) {
                            sc_name = dhsh::scp_unquote(*n.property("NAME"));
                            return;
                        }
                    }
                }
                for (const auto& c : n.children) walk(c);
            };
            walk(root);
        }
        check(!sc_name.empty(), "syset.scp expected a named SCROLL with FSM_SCROLL declaration");

        dhsh::MessageBus bus;
        int fsm_scroll_calls = 0, last_value = -1;
        bus.subscribe(sc_name, "FSM_SCROLL", [&](const dhsh::UiMessage& m) {
            ++fsm_scroll_calls; last_value = m.item_index;
        });
        dhsh::ScpWindow window(std::move(probe_doc), resources, bus);
        auto* bar = dynamic_cast<dhsh::ScrollControl*>(window.behavior_for(sc_name));
        dhsh::Widget* bar_w = window.find_widget(sc_name);
        check(bar != nullptr && bar_w != nullptr, "syset SCROLL ScrollControl behavior missing");
        ensure_widget_shown(window, bar_w);
        check(bar_w->visible(), "syset SCROLL must be visible after ensure_shown");

        // Thumb drag to middle changes value and emits real declared FSM_SCROLL.
        bar->set_value_clamped((bar->min_value() + bar->max_value()) / 2);
        const auto tr = bar->thumb_rect();
        const dhsh::LogicalPoint start{tr.x + tr.width / 2, tr.y + tr.height / 2};
        make_topmost_at(window, bar_w, start);
        window.handle_event(mouse_event(Type::left_button_down, start));
        const int before = bar->value();
        const int step_px = bar->is_horizontal() ? 12 : 12;
        const dhsh::LogicalPoint moved = bar->is_horizontal()
            ? dhsh::LogicalPoint{start.x + step_px, start.y}
            : dhsh::LogicalPoint{start.x, start.y + step_px};
        window.handle_event(mouse_event(Type::mouse_move, moved));
        window.handle_event(mouse_event(Type::left_button_up, moved));
        check(bar->value() != before && fsm_scroll_calls > 0 && last_value == bar->value(),
            "real syset SCROLL thumb drag did not emit declared FSM_SCROLL with new value");
    }

    {
        // Real attr SPIN click on real INC button skin emits FSM_SPIN_CHANGE.
        dhsh::MessageBus bus;
        int spin_calls = 0, last_num = -1;
        bus.subscribe("Attr_Str", "FSM_SPIN_CHANGE", [&](const dhsh::UiMessage& m) {
            ++spin_calls; last_num = m.item_index;
        });
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/user/attr.scp"),
            resources, bus);
        auto* sp = dynamic_cast<dhsh::Spin*>(window.behavior_for("Attr_Str"));
        check(sp != nullptr && sp->inc_button() != nullptr && sp->edit_widget() != nullptr,
            "real attr Attr_Str Spin parts missing");
        check(window.diagnostics().empty(), "attr must have zero diagnostics");
        ensure_widget_shown(window, sp->inc_button());
        const auto ib = sp->inc_button()->bounds();
        const dhsh::LogicalPoint center{ib.x + ib.width / 2, ib.y + ib.height / 2};
        make_topmost_at(window, sp->inc_button(), center);
        const int before = sp->value();
        dhsh::SoftwareRenderer before_r(800, 600);
        window.render(before_r);
        window.handle_event(mouse_event(Type::left_button_down, center));
        window.handle_event(mouse_event(Type::left_button_up, center));
        dhsh::SoftwareRenderer after_r(800, 600);
        window.render(after_r);
        check(sp->value() == before + 1 && spin_calls == 1 && last_num == sp->value()
                && sp->edit_widget()->text().find(std::to_string(sp->value())) != std::string::npos,
            "real attr Attr_Str INC button click failed to step and emit FSM_SPIN_CHANGE");

        // Real RATEBAR in attr renders its BMP proportionally.
        const dhsh::Widget* rbw = nullptr;
        for (const auto& w : window.widgets()) {
            if (w.type() == dhsh::WidgetType::rate_bar && w.image() != nullptr) { rbw = &w; break; }
        }
        if (rbw == nullptr) {
            dhsh::MessageBus b2;
            dhsh::ScpWindow w2(dhsh::ScpParser::load(resources, "ui/stargod/Main.scp"), resources, b2);
            for (const auto& w : w2.widgets()) if (w.type() == dhsh::WidgetType::rate_bar && w.image() != nullptr) { rbw = &w; break; }
        }
        check(rbw != nullptr, "expected a real RATEBAR with BMP image in attr or Main");
        auto* rb = dynamic_cast<dhsh::RateBar*>(window.behavior_for(rbw->name()));
        if (rb != nullptr) {
            ensure_widget_shown(window, window.find_widget(rbw->name()));
            rb->set_value(rb->min_value() + (rb->max_value() - rb->min_value()) / 2);
            dhsh::SoftwareRenderer r1(800, 600);
            window.render(r1);
            rb->set_value(rb->max_value());
            dhsh::SoftwareRenderer r2(800, 600);
            window.render(r2);
            int diff = 0;
            const dhsh::LogicalRect b = rbw->bounds();
            for (int y = std::max(0, b.y); y < std::min(600, b.y + b.height); ++y) {
                for (int x = std::max(0, b.x); x < std::min(800, b.x + b.width); ++x) {
                    if (render_pixel(r1, x, y) != render_pixel(r2, x, y)) ++diff;
                }
            }
            check(diff > 0 && window.diagnostics().empty(),
                "real RATEBAR proportional render did not change pixels with value");
        }
    }
}

void test_real_wp_c3_c4_targets_and_states(const std::string& shdata) {
    dhsh::PakResourceProvider resources(
        shdata, {"800config.pak", "config.pak", "ui.pak"});
    using Type = dhsh::WindowEvent::Type;

    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/friend/friend.scp"),
            resources, bus);
        check(window.diagnostics().empty(),
            "friend.scp must have zero diagnostics after WP-C3/WP-C4, got: "
                + (window.diagnostics().empty() ? std::string() : window.diagnostics().front()));
        check(window.message_declarations().size() == 198,
            "friend.scp should parse all 198 declared MESSAGE entries");
        std::size_t tw = 0;
        for (const auto& w : window.widgets()) {
            if (w.type() == dhsh::WidgetType::two_state_button) {
                ++tw;
                check(w.supported(), "friend TWOSTBTN not supported");
            }
        }
        check(tw == 6, "friend.scp TWOSTBTN count mismatch");
        check(window.set_widget_subtree_visible("Friend", true)
                && window.find_widget("frdgrp1")->visible()
                && !window.find_widget("frdgrp2")->visible(),
            "friend initial group visibility baseline mismatch after showing root");
        const dhsh::Widget* switch_btn = window.find_widget("Friend_Grp2");
        check(switch_btn != nullptr && switch_btn->visible(),
            "friend main page Friend_Grp2 switch button not visible");
        const dhsh::LogicalRect b = switch_btn->bounds();
        const dhsh::LogicalPoint center{b.x + b.width / 2, b.y + b.height / 2};
        window.handle_event(mouse_event(Type::left_button_down, center));
        check(!window.find_widget("frdgrp1")->visible()
                && window.find_widget("frdgrp2")->visible()
                && window.find_widget("Friend_DefBottomBar")->visible()
                && !window.find_widget("Friend_TrustBottomBar")->visible(),
            "real friend local FSM_MOUSE_DOWN MESSAGE FSM_SHOW did not switch group/bottom bars");
    }

    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/task/task_main.scp"),
            resources, bus);
        check(window.diagnostics().empty(),
            "task_main should have zero diagnostics after LISTVIEW/RICHTEXT/TREEVIEW support");
    }
    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/task/dailytask_main.scp"),
            resources, bus);
        check(window.diagnostics().empty(), "dailytask_main must stay diagnostic-free");
    }
    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/clan/clanmain.scp"),
            resources, bus);
        check(window.diagnostics().empty(),
            "clanmain should have zero diagnostics after LISTVIEW support");
    }
    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/mail/mail_main.scp"),
            resources, bus);
        check(window.diagnostics().empty(),
            "mail_main expected zero diagnostics after LISTVIEW/TXTLIST/RADIOGROUP support");
        check(window.find_widget("mail_main_send_groupmoney_ask") != nullptr
                && window.find_widget("mail_main_send_groupmoney_ask")->type()
                    == dhsh::WidgetType::check_box,
            "mail checkbox did not build as CHECKBOX widget");
    }
    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/shop/shop_buy_base.scp"),
            resources, bus);
        check(window.diagnostics().empty(),
            "shop_buy_base expected zero diagnostics after IMGLIST support");
        const dhsh::Widget* close = window.find_widget("shop_buybase_close");
        check(close != nullptr && close->bounds() == dhsh::LogicalRect{496, 123, 32, 24},
            "shop_buybase_close LEFTTOP bounds from close3 image size mismatch");
    }

    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/magicstar/main.scp"),
            resources, bus);
        check(window.diagnostics().empty()
                && diag_count_containing(window, "Resource error") == 0,
            "magicstar expected zero diagnostics after IMGLIST support");
    }

    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/mail/mail_main.scp"),
            resources, bus);
        dhsh::Widget* cb = window.find_widget("mail_main_send_groupmoney_ask");
        auto* box = dynamic_cast<dhsh::CheckBox*>(window.behavior_for("mail_main_send_groupmoney_ask"));
        check(cb != nullptr && box != nullptr && cb->visible() && !cb->checked(),
            "mail_main_send_groupmoney_ask initial state mismatch");
        dhsh::SoftwareRenderer before(800, 600);
        window.render(before);
        const dhsh::LogicalPoint chosen{441, 389};
        window.handle_event(mouse_event(Type::left_button_down, chosen));
        check(box->armed(), "real mail checkbox click point was intercepted before press");
        window.handle_event(mouse_event(Type::left_button_up, chosen));
        dhsh::SoftwareRenderer after(800, 600);
        window.render(after);
        check(cb->checked() && render_pixel(before, chosen.x, chosen.y)
                != render_pixel(after, chosen.x, chosen.y)
                && window.diagnostics().empty(),
            "real mail groupmoney checkbox click did not check and render selected skin without diagnostics");
    }

    {
        dhsh::MessageBus bus;
        std::size_t body_bus_codes = 0;
        bus.subscribe("body_close", "FSM_MOUSE_UP",
            [&](const dhsh::UiMessage&) { ++body_bus_codes; });
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/body/body.scp"),
            resources, bus);
        check(window.diagnostics().empty()
                && window.message_declarations().size() == 78,
            "body expected zero diagnostics and 78 parsed declarations");
        const dhsh::Widget* close = window.find_widget("body_close");
        const dhsh::LogicalRect b = close->bounds();
        const dhsh::LogicalPoint center{b.x + b.width / 2, b.y + b.height / 2};
        check(window.find_widget("body")->visible(), "body root expected visible before close");
        window.handle_event(mouse_event(Type::left_button_down, center));
        window.handle_event(mouse_event(Type::left_button_up, center));
        check(!window.find_widget("body")->visible() && body_bus_codes == 0,
            "real body_close local FSM_SHOW 0 must hide body subtree without CODE/bus dispatch");
        check(window.set_widget_subtree_visible("body", true)
                && window.find_widget("body")->visible(),
            "body root failed to reopen after local close");
    }
}



std::string frame_tga_32_bytes(int width, int height, int thickness,
    unsigned r, unsigned g, unsigned b) {
    std::string data(18, '\0');
    data[2] = static_cast<char>(2);
    data[12] = static_cast<char>(width & 0xff);
    data[13] = static_cast<char>((width >> 8) & 0xff);
    data[14] = static_cast<char>(height & 0xff);
    data[15] = static_cast<char>((height >> 8) & 0xff);
    data[16] = 32;
    data[17] = 0x20;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const bool border = x < thickness || y < thickness
                || x >= width - thickness || y >= height - thickness;
            data.push_back(static_cast<char>(border ? b : 0));
            data.push_back(static_cast<char>(border ? g : 0));
            data.push_back(static_cast<char>(border ? r : 0));
            data.push_back(static_cast<char>(border ? 255 : 0));
        }
    }
    return data;
}

void test_imglist_grid_selection_and_item_messages() {
    MapResources resources;
    resources.add("ui/test/icon_a.tga", solid_tga_bytes(16, 16, 220, 40, 40));
    resources.add("ui/test/icon_b.tga", solid_tga_bytes(16, 16, 40, 220, 40));
    resources.add("ui/test/sel.tga", frame_tga_32_bytes(20, 20, 2, 200, 40, 220));

    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,200,120
 WINDOW TYPE=IMGLIST
  NAME="grid"
  RECT=10,10,64,64
  CLIENTRECT=2,2,44,44
  PICRECT=5,6,20,20
  SELRECT=0,0,20,20
  SELBMP="ui/test/sel.tga"
  TIPS="GridTip"
  MESSAGE FSM_IMAGELIST -1 CODE "OnImgList"
  MESSAGE FSM_LIST_SELECTED -1 CODE "OnSelChg"
  MESSAGE FSM_LIST_SELECTED -1 MESSAGE "sel_banner" FSM_SHOW 1 0
  MESSAGE FSM_IMGLISTITEMTIP -1 CODE "OnItemTip"
  MESSAGE FSM_MOUSE_UP 1 CODE "OnListUp"
 END
 WINDOW TYPE=WIN
  NAME="sel_banner"
  RECT=80,80,20,10
  HIDE="1"
 END
END
)SCP";
    dhsh::MessageBus bus;
    std::vector<int> gate_values, selected_values, tip_values;
    int mouse_up_count = 0;
    bus.subscribe("grid", "FSM_IMAGELIST", [&](const dhsh::UiMessage& m) {
        gate_values.push_back(m.item_index);
    });
    bus.subscribe("grid", "FSM_LIST_SELECTED", [&](const dhsh::UiMessage& m) {
        selected_values.push_back(m.item_index);
    });
    bus.subscribe("grid", "FSM_IMGLISTITEMTIP", [&](const dhsh::UiMessage& m) {
        tip_values.push_back(m.item_index);
    });
    bus.subscribe("grid", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) {
        ++mouse_up_count;
    });
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "imglist.scp"),
        resources, bus);
    check(window.diagnostics().empty(),
        "IMGLIST fixture produced window diagnostics");
    auto* list = dynamic_cast<dhsh::ImageList*>(window.behavior_for("grid"));
    check(list != nullptr && window.find_widget("grid")->type()
            == dhsh::WidgetType::image_list,
        "IMGLIST did not build an ImageList behavior");
    check(list->item_width() == 20 && list->item_height() == 20
            && list->columns_per_row() == 2 && list->rows_per_column() == 2
            && list->selected_index() == 0 && list->show_selection()
            && list->has_selection_image(),
        "IMGLIST PICRECT/CLIENTRECT/default selection setup mismatch");

    for (int i = 0; i < 6; ++i) {
        list->add_item({(i % 2 == 0) ? "ui/test/icon_a.tga" : "ui/test/icon_b.tga",
            "", i == 1 ? "ItemTip1" : ""});
    }
    check(list->item_count() == 6 && list->item_index_at({14, 14}) == 0
            && list->item_index_at({34, 14}) == 1
            && list->item_index_at({14, 34}) == 2,
        "IMGLIST item_index_at row-major mapping mismatch");
    const auto r0 = list->item_rect(0);
    const auto r1 = list->item_rect(1);
    check(r0 == dhsh::LogicalRect{12, 12, 20, 20}
            && r1 == dhsh::LogicalRect{32, 12, 20, 20}
            && list->item_rect(99) == std::nullopt,
        "IMGLIST item_rect ignored PICRECT origin or CLIENTRECT offset mismatch");

    using Type = dhsh::WindowEvent::Type;
    dhsh::SoftwareRenderer initial(120, 100);
    window.render(initial);
    check(render_pixel(initial, 13, 13) == std::array<unsigned, 3>{200, 40, 220}
            && render_pixel(initial, 33, 13) == std::array<unsigned, 3>{40, 220, 40},
        "initial item 0 SELBMP border or item 1 icon pixels missing");

    window.handle_event(mouse_event(Type::mouse_move, {40, 20}));
    check(list->hovered_item_index() == 1
            && list->hovered_item_tip() == std::optional<std::string>("ItemTip1")
            && window.hovered_tooltip() == std::optional<std::string>("ItemTip1")
            && tip_values.size() == 1 && tip_values[0] == 1,
        "hovering item 1 did not emit FSM_IMGLISTITEMTIP and item tip");
    window.handle_event(mouse_event(Type::mouse_move, {20, 20}));
    check(list->hovered_item_index() == 0 && !list->hovered_item_tip().has_value()
            && window.hovered_tooltip() == std::optional<std::string>("GridTip")
            && tip_values.size() == 2 && tip_values[1] == 0,
        "item without tip did not fall back to static widget TIPS");
    window.handle_event(mouse_event(Type::mouse_move, {150, 110}));
    check(list->hovered_item_index() == -1 && !window.hovered_tooltip().has_value(),
        "moving outside IMGLIST did not clear hovered item");

    window.handle_event(mouse_event(Type::left_button_down, {40, 20}));
    window.handle_event(mouse_event(Type::left_button_up, {40, 20}));
    check(list->selected_index() == 1 && gate_values.size() == 1
            && gate_values[0] == 1 && selected_values.size() == 1
            && selected_values[0] == 1 && mouse_up_count == 1,
        "click on item 1 failed FSM_IMAGELIST gate / FSM_LIST_SELECTED / FSM_MOUSE_UP");
    check(window.find_widget("sel_banner")->visible(),
        "item-local FSM_SHOW message on FSM_LIST_SELECTED did not run");
    dhsh::SoftwareRenderer after(120, 100);
    window.render(after);
    check(render_pixel(after, 33, 13) == std::array<unsigned, 3>{200, 40, 220}
            && render_pixel(after, 13, 13) == std::array<unsigned, 3>{220, 40, 40},
        "selection border did not move from item 0 to item 1");

    while (list->item_count() > 3) {
        list->remove_item(list->item_count() - 1);
    }
    check(list->item_index_at({40, 40}) == -1,
        "empty fourth slot should map to item index -1");
    window.handle_event(mouse_event(Type::left_button_down, {40, 40}));
    window.handle_event(mouse_event(Type::left_button_up, {40, 40}));
    check(list->selected_index() == -1 && selected_values.back() == -1
            && gate_values.back() == -1,
        "blank slot click with default ALWAYSSEL=0 did not deselect to -1");
    check(bus.diagnostics().empty() && window.diagnostics().empty(),
        "IMGLIST interactions produced unexpected bus or window diagnostics");
}

void test_imglist_scroll_modes_and_hover_tips() {
    MapResources resources;
    resources.add("ui/test/icon_a.tga", solid_tga_bytes(16, 16, 220, 40, 40));
    resources.add("ui/test/sel.tga", frame_tga_32_bytes(20, 20, 2, 200, 40, 220));
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="root"
 RECT=0,0,320,160
 WINDOW TYPE=IMGLIST
  NAME="grid_col"
  RECT=10,10,60,60
  CLIENTRECT=0,0,44,44
  PICRECT=0,0,20,20
  AUTOSCROLL="2"
  SELRECT=0,0,20,20
  SELBMP="ui/test/sel.tga"
 END
 WINDOW TYPE=IMGLIST
  NAME="keep_blank"
  RECT=100,10,60,60
  CLIENTRECT=0,0,40,40
  PICRECT=0,0,20,20
  ALWAYSSEL="1"
  SHOWSEL="0"
  SELRECT=-4,-4,24,24
  SELBMP="ui/test/sel.tga"
 END
 WINDOW TYPE=IMGLIST
  NAME="grid_ver"
  RECT=200,10,60,60
  CLIENTRECT=0,0,40,40
  PICRECT=0,0,20,20
  AUTOSCROLL="FSSCCTL_SHOWTYPE_VER"
 END
END
)SCP";
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "imglist2.scp"),
        resources, bus);
    auto* col = dynamic_cast<dhsh::ImageList*>(window.behavior_for("grid_col"));
    auto* keep = dynamic_cast<dhsh::ImageList*>(window.behavior_for("keep_blank"));
    auto* ver = dynamic_cast<dhsh::ImageList*>(window.behavior_for("grid_ver"));
    check(col != nullptr && keep != nullptr && ver != nullptr,
        "secondary IMGLIST behaviors missing");
    check(col->auto_scroll() == 2 && col->rows_per_column() == 2
            && ver->auto_scroll() == 1,
        "AUTOSCROLL=2 or FSSCCTL_SHOWTYPE_VER value mismatch");
    for (int i = 0; i < 6; ++i) {
        col->add_item({"ui/test/icon_a.tga", "", ""});
        ver->add_item({"ui/test/icon_a.tga", "", ""});
    }
    check(col->item_rect(0) == dhsh::LogicalRect{10, 10, 20, 20}
            && col->item_rect(1) == dhsh::LogicalRect{10, 30, 20, 20}
            && col->item_rect(2) == dhsh::LogicalRect{30, 10, 20, 20}
            && col->max_scroll_offset() == 1
            && col->item_index_at({15, 35}) == 1,
        "column-major AUTOSCROLL=2 layout/index mapping mismatch");
    col->set_scroll_offset(1);
    check(col->scroll_offset() == 1
            && col->item_rect(2) == dhsh::LogicalRect{10, 10, 20, 20}
            && col->item_index_at({15, 10}) == 2,
        "column-major scroll offset did not shift visible columns");
    col->set_scroll_offset(0);

    using Type = dhsh::WindowEvent::Type;
    check(window.handle_event(wheel_event({205, 15}, -120))
            && ver->scroll_offset() == 1 && ver->item_index_at({205, 15}) == 2,
        "vertical IMGLIST wheel down did not advance one row of items");
    check(window.handle_event(wheel_event({205, 15}, 120))
            && ver->scroll_offset() == 0,
        "vertical IMGLIST wheel up did not restore offset 0");

    check(keep->always_select() && !keep->show_selection(),
        "keep_blank ALWAYSSEL/SHOWSEL property parse mismatch");
    keep->add_item({"ui/test/icon_a.tga", "", ""});
    window.handle_event(mouse_event(Type::left_button_down, {130, 40}));
    window.handle_event(mouse_event(Type::left_button_up, {130, 40}));
    check(keep->selected_index() == 0,
        "ALWAYSSEL=1 allowed clicking blank space to clear selection");
    dhsh::SoftwareRenderer renderer(200, 100);
    window.render(renderer);
    check(render_pixel(renderer, 96, 6) != std::array<unsigned, 3>{200, 40, 220}
            && render_pixel(renderer, 105, 15) == std::array<unsigned, 3>{220, 40, 40},
        "SHOWSEL=0 drew selection border or failed to draw item icon");

    // grid_col has no FSM_IMAGELIST declared: native default gate (+0x354=1)
    // must still allow selection and deselection without bus dispatch errors.
    window.handle_event(mouse_event(Type::left_button_down, {15, 35}));
    window.handle_event(mouse_event(Type::left_button_up, {15, 35}));
    check(col->selected_index() == 1, "undeclared FSM_IMAGELIST gate blocked select");
    window.handle_event(mouse_event(Type::left_button_down, {60, 60}));
    window.handle_event(mouse_event(Type::left_button_up, {60, 60}));
    check(col->selected_index() == -1 && bus.diagnostics().empty()
            && window.diagnostics().empty(),
        "undeclared FSM_IMAGELIST gate blocked blank deselect or logged bus error");
}


void test_real_wp_c1_imglist_golden(const std::string& shdata) {
    dhsh::PakResourceProvider resources(
        shdata, {"800config.pak", "config.pak", "ui.pak"});
    using Type = dhsh::WindowEvent::Type;

    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/shop/shop_buy_base.scp"),
            resources, bus);
        std::vector<int> selected;
        int mouse_ups = 0;
        bus.subscribe("shop_buybase_grp", "FSM_LIST_SELECTED",
            [&](const dhsh::UiMessage& m) { selected.push_back(m.item_index); });
        bus.subscribe("shop_buybase_grp", "FSM_MOUSE_UP",
            [&](const dhsh::UiMessage&) { ++mouse_ups; });
        check(window.diagnostics().empty(), "real shop_buy_base must have zero diagnostics");
        auto* list = dynamic_cast<dhsh::ImageList*>(
            window.behavior_for("shop_buybase_grp"));
        check(list != nullptr && list->item_width() == 44 && list->item_height() == 43
                && list->has_selection_image(),
            "real shop_buybase_grp PICRECT/SELBMP did not load");
        const char* icons[] = {"icon/small/10668.a16", "icon/small/75161.a16",
            "icon/little/19518.a16", "icon/small/10668.a16"};
        for (const char* icon : icons) list->add_item({icon, "", ""});

        dhsh::SoftwareRenderer before(800, 600);
        window.render(before);
        window.handle_event(mouse_event(Type::left_button_down, {356, 182}));
        window.handle_event(mouse_event(Type::left_button_up, {356, 182}));
        dhsh::SoftwareRenderer after(800, 600);
        window.render(after);
        int changed = 0;
        for (int y = 155; y < 210; ++y) {
            for (int x = 284; x < 384; ++x) {
                if (render_pixel(before, x, y) != render_pixel(after, x, y)) ++changed;
            }
        }
        check(list->selected_index() == 1 && selected.size() == 1
                && selected[0] == 1 && mouse_ups == 1 && changed > 100,
            "real shop_buybase_grp click did not select item 1 and move SELBMP highlight");

        window.handle_event(mouse_event(Type::left_button_down, {305, 225}));
        window.handle_event(mouse_event(Type::left_button_up, {305, 225}));
        check(list->selected_index() == -1 && selected.back() == -1
                && window.diagnostics().empty() && bus.diagnostics().empty(),
            "real shop_buybase_grp blank slot click did not deselect cleanly");
    }

    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/stargod/Legend.scp"),
            resources, bus);
        check(window.diagnostics().empty(), "real stargod/Legend.scp must have zero diagnostics");
        auto* list = dynamic_cast<dhsh::ImageList*>(window.behavior_for("ImgLstSkill"));
        check(list != nullptr && !list->show_selection() && list->show_type() == 0,
            "Legend ImgLstSkill expected SHOWSEL=0 and SHOWTYPE=0");
        dhsh::SoftwareRenderer empty_render(800, 600);
        window.render(empty_render);
        list->add_item({"icon/small/10668.a16", "", ""});
        const auto rect = list->item_rect(0);
        dhsh::SoftwareRenderer with_item(800, 600);
        window.render(with_item);
        int icon_pixels = 0;
        if (rect.has_value()) {
            for (int y = rect->y; y < rect->y + rect->height; ++y) {
                for (int x = rect->x; x < rect->x + rect->width; ++x) {
                    if (render_pixel(empty_render, x, y)
                        != render_pixel(with_item, x, y)) {
                        ++icon_pixels;
                    }
                }
            }
        }
        check(icon_pixels > 200 && window.diagnostics().empty(),
            "Legend ImgLstSkill did not render injected A16 icon");
    }

    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/magicstar/main.scp"),
            resources, bus);
        check(window.diagnostics().empty(), "real magicstar/main.scp must have zero diagnostics");
        dhsh::Widget* frame = window.find_widget("reward_frame");
        check(frame != nullptr && frame->type() == dhsh::WidgetType::image_list
                && frame->node().property("BMP") != nullptr,
            "magicstar reward_frame IMGLIST with static BMP missing");
        std::vector<const dhsh::ScpNode*> chain;
        std::function<bool(const dhsh::ScpNode&)> walk =
            [&](const dhsh::ScpNode& node) {
                chain.push_back(&node);
                if (&node == &frame->node()) return true;
                for (const auto& child : node.children) {
                    if (walk(child)) return true;
                }
                chain.pop_back();
                return false;
            };
        for (const auto& root : window.document().windows) {
            if (walk(root)) break;
        }
        for (std::size_t i = 0; i + 1 < chain.size(); ++i) {
            if (const std::string* name = chain[i]->property("NAME")) {
                window.set_widget_subtree_visible(dhsh::scp_unquote(*name), true);
            }
        }
        window.set_widget_subtree_visible("reward_frame", true);
        check(frame->visible() && frame->image() != nullptr
                && frame->image()->width == 48 && frame->image()->height == 48,
            "magicstar reward_frame static bg_frame.a16 did not load when shown");
        auto* slot = dynamic_cast<dhsh::ImageList*>(window.behavior_for("ImgList_1"));
        check(slot != nullptr && slot->client_area() == dhsh::LogicalRect{4, 4, 40, 40}
                && !slot->show_selection(),
            "magicstar ImgList_1 CLIENTRECT or SHOWSEL mismatch");
        dhsh::SoftwareRenderer renderer(800, 600);
        window.render(renderer);
        check(window.diagnostics().empty(),
            "magicstar render introduced window diagnostics");
    }

    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/body/body.scp"),
            resources, bus);
        check(window.diagnostics().empty()
                && window.message_declarations().size() == 78,
            "real body.scp must have zero diagnostics and 78 declarations");
    }
    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/mail/mail_main.scp"),
            resources, bus);
        check(window.diagnostics().empty(),
            "real mail_main must have zero diagnostics");
    }
    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/ib/ib_main3.scp"),
            resources, bus);
        check(window.diagnostics().empty(),
            "real ib_main3 must have zero diagnostics after tab Z-order support");
        auto* list = dynamic_cast<dhsh::ImageList*>(
            window.behavior_for("ib_main_iblist"));
        check(list != nullptr && list->item_width() == 234
                && list->item_height() == 84 && list->show_type() == 4
                && list->columns_per_row() == 2,
            "ib_main_iblist PICRECT 234x84 or SHOWTYPE=4 mismatch");
    }
    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/xingpan/xingpan.scp"),
            resources, bus);
        int centered = 0;
        for (const auto& w : window.widgets()) {
            if (w.type() != dhsh::WidgetType::image_list) continue;
            auto* list = dynamic_cast<dhsh::ImageList*>(window.behavior_for(w.name()));
            if (list != nullptr && list->show_type() == 7) ++centered;
        }
        check(window.diagnostics().empty() && centered == 7,
            "xingpan must have zero diagnostics and parse 7 SHOWTYPE=7 grids");
    }
    {
        dhsh::MessageBus bus;
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/property/normal2.scp"),
            resources, bus);
        check(window.diagnostics().empty(),
            "normal2 macro MESSAGE expansion should leave zero diagnostics");
    }
}

void test_real_bar_input_row_from_800config_pak(const std::string& shdata) {
    dhsh::PakResourceProvider resources(
        shdata, {"800config.pak", "config.pak", "ui.pak"});
    const std::string path = "ui/main/bar.scp";
    const std::vector<std::byte> packed = resources.bytes(path);
    check(packed.size() >= 2 && packed[0] == std::byte{'N'}
            && packed[1] == std::byte{'Z'},
        "real bar.scp was not read as its original NZ resource");
    dhsh::ScpDocument document =
        dhsh::ScpParser::parse(dhsh::NzDecoder::decode(packed), path);
    check(document.includes.empty(),
        "real bar.scp unexpectedly gained includes the fixture does not cover");
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(std::move(document), resources, bus);

    const dhsh::Widget* barwnd = window.find_widget("barwnd");
    check(barwnd != nullptr && barwnd->bounds() == dhsh::LogicalRect(0, 582, 800, 600),
        "app-resolved bar.scp is not the 800config 800x600 variant");
    const dhsh::Widget* input = window.find_widget("input_mes");
    check(input != nullptr && input->type() == dhsh::WidgetType::rich_edit
            && input->supported()
            && input->bounds() == dhsh::LogicalRect(56, 586, 300, 16),
        "real input_mes is not the supported RICHEDIT in the bottom strip");
    const dhsh::Widget* button = window.find_widget("bar_btnchanel");
    check(button != nullptr
            && button->bounds() == dhsh::LogicalRect(20, 584, 32, 30),
        "real bar_btnchanel FIXEDPART is not at the clickable bottom position");
    const dhsh::Widget* drop = window.find_widget("bar_txtlst_channel");
    check(drop != nullptr && drop->client_rect().has_value()
            && *drop->client_rect() == dhsh::LogicalRect(4, 2, 26, 140),
        "real bar_txtlst_channel CLIENTRECT is not the 9-row channel area");
    check(drop->image() != nullptr,
        "real bar_txtlst_channel did not load ui/bar/channel.a16");
    auto* combo = static_cast<dhsh::ComboBox*>(
        window.behavior_for("bar_txtlstchanel"));
    check(combo != nullptr && combo->items().size() == 9,
        "real channel combo does not carry the 9 bar ADDTEXT items");
    const auto declarations = window.message_declarations();
    check(has_message(declarations, "input_mes", "FSM_KEY_DOWN", -1, "OnChatInput")
            && has_message(declarations, "bar_txtlstchanel",
                "FSM_COMBOBOX_SELECTED", -1, "OnChannelSel"),
        "real bar.scp lost the OnChatInput / OnChannelSel declarations");

    std::cout << "REAL_SCP_UI PASS pak=800config.pak,config.pak,ui.pak path="
              << path << " widgets=" << window.widgets().size() << "\n";
}

void test_real_button_states_native_channel_skin_and_chat_messages(
    const std::string& shdata) {
    dhsh::PakResourceProvider resources(
        shdata, {"800config.pak", "config.pak", "ui.pak"});
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/main/bar.scp"),
        resources, bus);
    dhsh::Widget* button = window.find_widget("bar_btnchanel");
    check(button != nullptr, "real bar_btnchanel was not built");
    for (const dhsh::WidgetImageState state : {
             dhsh::WidgetImageState::normal, dhsh::WidgetImageState::hover,
             dhsh::WidgetImageState::pressed, dhsh::WidgetImageState::disabled}) {
        check(button->image(state) != nullptr,
            "a real Btnchannel button state image was not loaded");
    }
    const auto sources_for = [&resources](std::string_view logical) {
        auto sources = resources.sources(logical);
        if (sources.empty() && logical.starts_with("ui/")) {
            sources = resources.sources(logical.substr(3));
        }
        return sources;
    };
    const auto has_source_suffix = [&sources_for](std::string_view logical,
                                       std::string_view suffix) {
        const auto sources = sources_for(logical);
        return !sources.empty() && sources.front().path.ends_with(suffix);
    };
    for (const char* path : {"ui/bar/Btnchannel/default.tga",
             "ui/bar/Btnchannel/mouseon.tga", "ui/bar/Btnchannel/pressed.tga",
             "ui/bar/Btnchannel/disable.tga"}) {
        const auto sources = sources_for(path);
        check(!sources.empty(), "real Btnchannel state has no PAK source");
        std::cout << "REAL_BUTTON_SOURCE logical=" << path
                  << " actual=" << sources.front().path << '\n';
    }
    check(has_source_suffix("ui/bar/Btnchannel/default.tga", ".TGA")
            && has_source_suffix("ui/bar/Btnchannel/mouseon.tga", ".TGA")
            && has_source_suffix("ui/bar/Btnchannel/pressed.tga", ".TGA")
            && has_source_suffix("ui/bar/Btnchannel/disable.tga", ".TGA"),
        "real Btnchannel states must resolve case-insensitively to uppercase .TGA");
    for (const char* path : {"ui/bar/close/default.tga",
             "ui/chat/switch/default.tga", "ui/chat/PageBtn/up/default.tga"}) {
        check(has_source_suffix(path, ".tga"),
            "lowercase .tga state resource did not resolve: " + std::string(path));
    }

    using Type = dhsh::WindowEvent::Type;
    const auto button_pixels = [&window, button] {
        dhsh::SoftwareRenderer renderer(800, 600);
        window.render(renderer);
        std::vector<std::byte> result;
        const dhsh::LogicalRect bounds = button->bounds();
        const int bottom = std::min(600, bounds.y + bounds.height);
        const int right = std::min(800, bounds.x + bounds.width);
        for (int y = std::max(0, bounds.y); y < bottom; ++y) {
            for (int x = std::max(0, bounds.x); x < right; ++x) {
                const std::size_t offset =
                    (static_cast<std::size_t>(y) * 800 + x) * 4;
                result.insert(result.end(), renderer.target().rgba.begin() + offset,
                    renderer.target().rgba.begin() + offset + 4);
            }
        }
        return result;
    };
    const auto normal = button_pixels();
    window.handle_event(mouse_event(Type::mouse_move, {35, 590}));
    const auto hover = button_pixels();
    window.handle_event(mouse_event(Type::left_button_down, {35, 590}));
    const auto pressed = button_pixels();
    window.handle_event(mouse_event(Type::left_button_up, {35, 590}));
    button->set_enabled(false);
    const auto disabled = button_pixels();
    button->set_enabled(true);
    const auto matches_state = [button](const std::vector<std::byte>& actual,
                                   dhsh::WidgetImageState state) {
        const dhsh::Image* expected = button->image(state);
        const dhsh::LogicalRect bounds = button->bounds();
        const int bottom = std::min(600, bounds.y + bounds.height);
        const int right = std::min(800, bounds.x + bounds.width);
        std::size_t actual_offset = 0;
        for (int y = std::max(0, bounds.y); y < bottom; ++y) {
            for (int x = std::max(0, bounds.x); x < right; ++x, actual_offset += 4) {
                const std::size_t expected_offset =
                    (static_cast<std::size_t>(y - bounds.y) * expected->width
                        + (x - bounds.x)) * 4;
                if (expected->rgba[expected_offset + 3] != std::byte{0}
                    && !std::equal(actual.begin() + actual_offset,
                        actual.begin() + actual_offset + 4,
                        expected->rgba.begin() + expected_offset)) {
                    return false;
                }
            }
        }
        return true;
    };
    std::cout << "REAL_BUTTON_PIXELS hover_changed=" << (normal != hover)
              << " pressed_changed=" << (normal != pressed)
              << " disabled_changed=" << (normal != disabled) << '\n';
    check(matches_state(normal, dhsh::WidgetImageState::normal)
            && matches_state(hover, dhsh::WidgetImageState::hover)
            && matches_state(pressed, dhsh::WidgetImageState::pressed)
            && matches_state(disabled, dhsh::WidgetImageState::disabled),
        "real button did not render the image for its actual interaction state");

    const dhsh::Widget* drop = window.find_widget("bar_txtlst_channel");
    auto* combo = static_cast<dhsh::ComboBox*>(
        window.behavior_for("bar_txtlstchanel"));
    check(drop != nullptr && drop->image() != nullptr && combo != nullptr,
        "real native channel skin or combo is missing");
    const dhsh::Image& skin = *drop->image();
    std::cout << "REAL_CHANNEL_SKIN native=" << skin.width << 'x' << skin.height
              << " rect=" << drop->bounds().x << ',' << drop->bounds().y << ','
              << drop->bounds().width << ',' << drop->bounds().height << '\n';
    const dhsh::LogicalRect expected_area{23, 422, 26, 162};
    check(combo->item_area() == expected_area,
        "real TXTLIST no longer has the original bottom-anchored row area");
    check(combo->open_dropdown(), "real native channel dropdown did not open");
    dhsh::SoftwareRenderer popup(800, 600);
    window.render_popups(popup);
    // CLIENTRECT leaves a four-pixel left margin outside the text rows. That
    // strip is a direct native-image copy and cannot be affected by glyphs.
    const dhsh::LogicalRect skin_bounds = drop->bounds();
    for (std::uint32_t y = 0; y < skin.height; ++y) {
        const int target_y = skin_bounds.y + static_cast<int>(y);
        if (skin_bounds.x < 0 || target_y < 0 || target_y >= 600) {
            continue;
        }
        const std::size_t source_offset = static_cast<std::size_t>(y) * skin.width * 4;
        const std::size_t target_offset =
            (static_cast<std::size_t>(target_y) * 800 + skin_bounds.x) * 4;
        check(std::equal(skin.rgba.begin() + source_offset,
                  skin.rgba.begin() + source_offset + 4,
                  popup.target().rgba.begin() + target_offset),
            "real channel.a16 was scaled instead of drawn at native RECT origin");
    }
    const auto click = [&window](dhsh::LogicalPoint point) {
        window.handle_event(mouse_event(Type::left_button_down, point));
        window.handle_event(mouse_event(Type::left_button_up, point));
    };
    click({30, 511});
    check(combo->selected_index() == std::optional<std::size_t>{4},
        "real world row no longer hits at (30,511)");
    click({35, 590});
    click({30, 430});
    check(combo->selected_index() == std::optional<std::size_t>{0},
        "real current row no longer hits at (30,430)");

    dhsh::ScpWindow chat(dhsh::ScpParser::load(resources, "ui/main/chat.scp"),
        resources, bus);
    const auto bar_declarations = window.message_declarations();
    const auto chat_declarations = chat.message_declarations();
    std::size_t close_codes = 0;
    bool show_hide = false;
    for (const auto* declarations : {&bar_declarations, &chat_declarations}) {
        for (const dhsh::UiMessage& message : *declarations) {
            close_codes += message.control == "bar_close"
                && (message.code == "OnChatClick"
                    || message.code == "OnShowHideChatInfo");
            show_hide = show_hide || (message.control == "chat_choose"
                && message.code == "chat_show" && message.show_hide);
        }
    }
    check(close_codes == 2 && show_hide,
        "real bar_close or chat_choose declarations were not parsed");
    for (const dhsh::ScpWindow* loaded : {&window, &chat}) {
        for (const std::string& diagnostic : loaded->diagnostics()) {
            check(diagnostic.find("Unsupported MESSAGE") == std::string::npos,
                "real chat SHOWHIDE produced a diagnostic: " + diagnostic);
        }
    }
    check(chat.find_widget("chat_show") != nullptr
            && !chat.find_widget("chat_show")->visible(),
        "real chat_show must retain its declared initial HIDE state");
}

void test_real_apg_button_states_match_decoded_frames(const std::string& shdata) {
    dhsh::PakResourceProvider resources(
        shdata, {"800config.pak", "config.pak", "ui.pak"});
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/main/daynight.scp"),
        resources, bus);
    constexpr dhsh::WidgetImageState states[] = {
        dhsh::WidgetImageState::normal, dhsh::WidgetImageState::hover,
        dhsh::WidgetImageState::pressed, dhsh::WidgetImageState::disabled,
    };
    struct ApgCase {
        const char* control;
        const char* path;
    };
    for (const ApgCase item : {ApgCase{"home_btnlist_bg_rightpoint", "ui/bar/Btnhome.apg"},
             ApgCase{"bar_worldteam", "ui/bar/Btnteam.apg"}}) {
        std::vector<std::byte> packed;
        try {
            packed = resources.bytes(item.path);
        } catch (const std::exception&) {
            packed = resources.bytes(std::string_view(item.path).substr(3));
        }
        if (packed.size() >= 2 && packed[0] == std::byte{'N'}
            && packed[1] == std::byte{'Z'}) {
            packed = dhsh::NzDecoder::decode(packed);
        }
        const dhsh::ApgAnimation animation = dhsh::ApgDecoder::decode(packed);
        check(animation.frames.size() == 4,
            "real APG button does not contain exactly four frames: " + std::string(item.path));
        dhsh::Widget* button = window.find_widget(item.control);
        check(button != nullptr, "real APG button was not built: " + std::string(item.control));
        std::array<std::size_t, 4> differences{};
        for (std::size_t index = 0; index < 4; ++index) {
            const dhsh::Image& expected = animation.frames[index].image;
            const dhsh::Image* actual = button->image(states[index]);
            check(actual != nullptr && actual->width == expected.width
                    && actual->height == expected.height && actual->rgba == expected.rgba,
                "APG state does not match its independently decoded frame: "
                    + std::string(item.control) + " state=" + std::to_string(index));
            for (std::size_t byte = 0; byte < expected.rgba.size(); ++byte) {
                differences[index] += animation.frames.front().image.rgba[byte]
                    != expected.rgba[byte];
            }
            if (index != 0) {
                check(differences[index] != 0,
                    "real APG test frames are not distinct: " + std::string(item.path));
            }
        }
        std::cout << "REAL_APG_FRAMES control=" << item.control << " path=" << item.path
                  << " size=" << animation.frames.front().image.width << 'x'
                  << animation.frames.front().image.height << " rgba_differences="
                  << differences[0] << ',' << differences[1] << ',' << differences[2]
                  << ',' << differences[3] << '\n';

        const dhsh::LogicalRect bounds = button->bounds();
        const int image_width = static_cast<int>(animation.frames.front().image.width);
        const int image_height = static_cast<int>(animation.frames.front().image.height);
        const auto pixels = [&] {
            dhsh::SoftwareRenderer renderer(800, 600);
            window.render(renderer);
            std::vector<std::byte> result;
            for (int y = std::max(0, bounds.y);
                 y < std::min(600, bounds.y + image_height); ++y) {
                for (int x = std::max(0, bounds.x);
                     x < std::min(800, bounds.x + image_width); ++x) {
                    const std::size_t offset =
                        (static_cast<std::size_t>(y) * 800 + x) * 4;
                    result.insert(result.end(), renderer.target().rgba.begin() + offset,
                        renderer.target().rgba.begin() + offset + 4);
                }
            }
            return result;
        };
        const auto matches_frame = [&](const std::vector<std::byte>& actual,
                                       std::size_t frame) {
            const dhsh::Image& expected = animation.frames[frame].image;
            std::size_t opaque = 0;
            std::size_t actual_offset = 0;
            for (int y = std::max(0, bounds.y);
                 y < std::min(600, bounds.y + image_height); ++y) {
                for (int x = std::max(0, bounds.x);
                     x < std::min(800, bounds.x + image_width); ++x, actual_offset += 4) {
                    const std::size_t expected_offset =
                        (static_cast<std::size_t>(y - bounds.y) * expected.width
                            + (x - bounds.x)) * 4;
                    if (expected.rgba[expected_offset + 3] == std::byte{0xff}) {
                        ++opaque;
                        if (!std::equal(actual.begin() + actual_offset,
                                actual.begin() + actual_offset + 4,
                                expected.rgba.begin() + expected_offset)) {
                            return false;
                        }
                    }
                }
            }
            return opaque != 0;
        };
        using Type = dhsh::WindowEvent::Type;
        window.handle_event(mouse_event(Type::mouse_move, {0, 0}));
        const auto normal = pixels();
        window.handle_event(mouse_event(Type::mouse_move,
            {bounds.x + bounds.width / 2, bounds.y + bounds.height / 2}));
        const auto hover = pixels();
        window.handle_event(mouse_event(Type::left_button_down,
            {bounds.x + bounds.width / 2, bounds.y + bounds.height / 2}));
        const auto pressed = pixels();
        window.handle_event(mouse_event(Type::left_button_up,
            {bounds.x + bounds.width / 2, bounds.y + bounds.height / 2}));
        button->set_enabled(false);
        const auto disabled = pixels();
        const std::array<std::vector<std::byte>, 4> rendered{
            normal, hover, pressed, disabled};
        for (std::size_t index = 0; index < rendered.size(); ++index) {
            check(matches_frame(rendered[index], index),
                "real APG interaction state rendered the wrong frame: "
                    + std::string(item.control) + " state=" + std::to_string(index));
            if (index != 0) {
                check(rendered[index] != normal,
                    "real APG interaction pixels did not change: "
                        + std::string(item.control) + " state=" + std::to_string(index));
            }
        }
    }
}

// The real App loads these windows in this order, renders them forwards and
// dispatches events in reverse. Keeping that topology is essential: the old
// isolated bar fixture used a 1x1 button image and could not expose the real
// channel button skin covering the selected EDIT label.
struct RealAppChatFixture {
    explicit RealAppChatFixture(const std::string& shdata)
        : resources(shdata, {"800config.pak", "config.pak", "ui.pak"}) {
        const auto load_window = [this](std::string_view path) {
            ++load_counts[std::string(path)];
            dhsh::ScpDocument document = dhsh::ScpParser::load(resources, std::string(path));
            dhsh::MainToolbarHost::resolve_func_shortcut_layout(document);
            auto window = std::make_unique<dhsh::ScpWindow>(
                std::move(document), resources, bus);
            window->set_chat_model(&model);
            return window;
        };
        constexpr std::string_view paths[] = {
            "ui/main/headwnd.scp",
            "ui/main/minimap.scp",
            "ui/main/smallmap.scp",
            "ui/main/bar.scp",
            "ui/main/chat.scp",
            "ui/main/daynight.scp",
            "ui/main/fucnbtn_shortcut.scp",
        };
        for (const std::string_view path : paths) {
            auto window = load_window(path);
            if (path == "ui/main/bar.scp") {
                bar = window.get();
                main_chat_bar.emplace(*window, bus, sink);
            }
            windows.push_back(std::move(window));
        }
        check(bar != nullptr, "real App bar.scp did not load");
        main_panel_host.emplace(windows, bus, resources, load_window);
        main_toolbar_host.emplace(windows, bus, resources, load_window, [this] {
            if (main_panel_host.has_value()) {
                main_panel_host->toggle_team();
            }
        });
    }

    void render(dhsh::SoftwareRenderer& renderer) {
        for (auto& window : windows) {
            window->render(renderer);
        }
        for (auto& window : windows) {
            window->render_popups(renderer);
        }
    }

    bool handle(const dhsh::WindowEvent& event) {
        if (main_toolbar_host.has_value()) {
            main_toolbar_host->handle_event(event);
        }
        return dhsh::handle_scp_event(windows, event);
    }

    dhsh::PakResourceProvider resources;
    dhsh::ChatModel model;
    dhsh::MessageBus bus;
    RecordingSendSink sink;
    dhsh::ScpWindows windows;
    std::optional<dhsh::MainChatBar> main_chat_bar;
    std::optional<dhsh::MainPanelHost> main_panel_host;
    std::optional<dhsh::MainToolbarHost> main_toolbar_host;
    std::unordered_map<std::string, std::size_t> load_counts;
    dhsh::ScpWindow* bar = nullptr;
};

std::vector<std::byte> real_app_label_band(const dhsh::Image& image) {
    std::vector<std::byte> band;
    for (int y = 585; y < 600; ++y) {
        for (int x = 23; x < 55; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * 800 + x) * 4;
            band.insert(band.end(), image.rgba.begin() + offset,
                image.rgba.begin() + offset + 4);
        }
    }
    return band;
}

void test_real_app_main_bar_initial_current_is_visible(const std::string& shdata) {
    RealAppChatFixture app(shdata);
    auto* combo = static_cast<dhsh::ComboBox*>(
        app.bar->behavior_for("bar_txtlstchanel"));
    const dhsh::Widget* field = app.bar->find_widget("bar_editchanel");
    check(combo != nullptr && field != nullptr && field->visible(),
        "real App channel EDIT fixedpart is not visible");
    check(combo->selected_index() == std::optional<std::size_t>{0},
        "real App channel combo does not start on 当前");

    dhsh::SoftwareRenderer current(800, 600);
    app.render(current);
    combo->select(4);
    dhsh::SoftwareRenderer world(800, 600);
    app.render(world);
    check(real_app_label_band(current.target()) != real_app_label_band(world.target()),
        "real App channel skin covers the initial 当前 EDIT label");
}

void test_real_app_main_bar_full_window_input_order(const std::string& shdata) {
    RealAppChatFixture app(shdata);
    auto* edit = static_cast<dhsh::RichEdit*>(app.bar->behavior_for("input_mes"));
    auto* combo = static_cast<dhsh::ComboBox*>(
        app.bar->behavior_for("bar_txtlstchanel"));
    check(edit != nullptr && combo != nullptr, "real App chat behaviors are missing");
    using Type = dhsh::WindowEvent::Type;
    const auto click = [&app](dhsh::LogicalPoint point) {
        app.handle(mouse_event(Type::left_button_down, point));
        app.handle(mouse_event(Type::left_button_up, point));
    };

    click({100, 590});
    check(app.bar->focused_widget() == app.bar->find_widget("input_mes"),
        "full App SCP window order prevented input_mes from receiving focus");
    dhsh::SoftwareRenderer focused_empty(800, 600);
    app.render(focused_empty);
    app.handle(text_event("a"));
    check(edit->text() == "a", "real App input_mes did not accept text");
    dhsh::SoftwareRenderer typed(800, 600);
    app.render(typed);
    check(focused_empty.target().rgba != typed.target().rgba,
        "real App black input text did not change any rendered pixel");

    click({35, 590});
    check(combo->dropdown_visible(), "real App channel popup did not open");
    dhsh::SoftwareRenderer popup(800, 600);
    app.render(popup);
    const dhsh::Widget* drop = app.bar->find_widget("bar_txtlst_channel");
    check(drop != nullptr && drop->image() != nullptr,
        "real App channel popup has no channel.a16 skin");
    int white_pixels = 0;
    int yellow_pixels = 0;
    const dhsh::LogicalRect area = combo->item_area();
    for (int y = area.y; y < area.y + area.height; ++y) {
        for (int x = area.x; x < area.x + area.width; ++x) {
            const std::size_t offset = (static_cast<std::size_t>(y) * 800 + x) * 4;
            const int red = std::to_integer<unsigned char>(popup.target().rgba[offset]);
            const int green = std::to_integer<unsigned char>(popup.target().rgba[offset + 1]);
            const int blue = std::to_integer<unsigned char>(popup.target().rgba[offset + 2]);
            white_pixels += red > 180 && green > 180 && blue > 180;
            yellow_pixels += red > 120 && green > 120 && blue < 100;
        }
    }
    std::cout << "REAL_APP_POPUP area=" << area.x << ',' << area.y << ','
              << area.width << ',' << area.height << " white=" << white_pixels
              << " yellow=" << yellow_pixels << '\n';
    check(white_pixels > 0 && yellow_pixels == 0,
        "real App channel popup text is not white or still uses yellow");

    click({30, 511});
    check(combo->selected_index() == std::optional<std::size_t>{4}
            && edit->text() == "a",
        "real App 世界 selection did not preserve the unsent edit");
    app.main_chat_bar->note_key_down(VK_RETURN);
    app.handle(key_event(VK_RETURN));
    check(app.sink.sends.size() == 1 && app.sink.sends[0].first == 5
            && app.sink.sends[0].second == "a" && edit->text().empty(),
        "real App direct Enter after 世界 did not send once and clear");

    app.handle(text_event("c"));
    click({35, 590});
    click({30, 430});
    app.main_chat_bar->note_key_down(VK_RETURN);
    app.handle(key_event(VK_RETURN));
    check(app.sink.sends.size() == 2 && app.sink.sends[1].first == 1
            && app.sink.sends[1].second == "c" && edit->text().empty(),
        "real App direct Enter after 当前 did not send once and clear");
    app.main_chat_bar->note_key_down(VK_RETURN);
    app.handle(key_event(VK_RETURN));
    check(app.sink.sends.size() == 2, "real App empty Enter sent a duplicate");
}

void test_real_app_shift_arrow_full_window_message_order(const std::string& shdata) {
    RealAppChatFixture app(shdata);
    dhsh::InputState input;
    using Type = dhsh::WindowEvent::Type;
    const auto dispatch = [&app, &input](const dhsh::WindowEvent& event) {
        const bool always_clear_input = event.type == Type::key_up
            || event.type == Type::input_cancelled;
        if (always_clear_input) {
            input.handle_event(event);
        }
        if (event.type == Type::key_down) {
            app.main_chat_bar->note_key_down(event.key);
        }
        const bool ui_consumed = app.handle(event);
        if (!always_clear_input && !ui_consumed) {
            input.handle_event(event);
        }
    };
    const auto release = [&dispatch](std::uintptr_t key) {
        dhsh::WindowEvent event = key_event(key);
        event.type = Type::key_up;
        dispatch(event);
    };

    app.handle(mouse_event(Type::left_button_down, {700, 590}));
    app.handle(mouse_event(Type::left_button_up, {700, 590}));
    for (const std::uintptr_t key : {std::uintptr_t{'A'}, std::uintptr_t{'D'},
             std::uintptr_t{VK_RIGHT}, std::uintptr_t{VK_DOWN}}) {
        dispatch(key_event(key));
        check(input.horizontal() == 0.0 && input.vertical() == 0.0,
            "real App allowed an unmodified WASD/arrow key to pan");
        release(key);
    }

    dispatch(key_event(VK_SHIFT));
    dispatch(key_event(std::uintptr_t{'D'}));
    check(input.horizontal() == 0.0, "real App allowed Shift+D to pan");
    release(std::uintptr_t{'D'});
    dispatch(key_event(VK_RIGHT));
    check(input.horizontal() == 1.0,
        "real App seven-window dispatch consumed Shift+Right before InputState");
    release(VK_RIGHT);
    check(input.horizontal() == 0.0, "real App arrow release did not stop panning");

    dispatch(key_event(VK_RIGHT));
    check(input.horizontal() == 1.0, "real App did not resume Shift+Right");
    release(VK_SHIFT);
    check(input.horizontal() == 0.0, "real App Shift release did not stop panning");
    release(VK_RIGHT);

    dispatch(key_event(VK_SHIFT));
    dispatch(key_event(VK_RIGHT));
    dhsh::WindowEvent cancelled;
    cancelled.type = Type::input_cancelled;
    dispatch(cancelled);
    check(input.horizontal() == 0.0, "real App input cancellation did not clear panning");
    release(VK_RIGHT);
    release(VK_SHIFT);
}

const dhsh::Widget* real_app_widget(
    const RealAppChatFixture& app, std::string_view name) {
    for (const auto& window : app.windows) {
        if (const dhsh::Widget* widget = window->find_widget(name)) {
            return widget;
        }
    }
    return nullptr;
}

void real_app_click(RealAppChatFixture& app, std::string_view name) {
    const dhsh::Widget* widget = real_app_widget(app, name);
    check(widget != nullptr && widget->visible(),
        "real App click target is missing or hidden: " + std::string(name));
    const dhsh::LogicalRect bounds = widget->bounds();
    const dhsh::LogicalPoint center{bounds.x + bounds.width / 2,
        bounds.y + bounds.height / 2};
    app.handle(mouse_event(dhsh::WindowEvent::Type::left_button_down, center));
    app.handle(mouse_event(dhsh::WindowEvent::Type::left_button_up, center));
}

void real_app_expect_toggle(RealAppChatFixture& app,
    std::string_view button, std::string_view panel) {
    const dhsh::Widget* target = real_app_widget(app, panel);
    const bool before = target != nullptr && target->visible();
    real_app_click(app, button);
    target = real_app_widget(app, panel);
    check(target != nullptr && target->visible() != before,
        "real App button did not toggle its native panel: " + std::string(button)
            + " -> " + std::string(panel));
    real_app_click(app, button);
    target = real_app_widget(app, panel);
    check(target != nullptr && target->visible() == before,
        "real App button did not restore its native panel: " + std::string(button)
            + " -> " + std::string(panel));
}

// Matches App::load_scp_window's profiling lifetime exactly. MainPanelHost's
// initial function-arrow synchronization reveals the previously hidden arrow,
// which loads its APG after the loader's stack-local ScpWindowProfile died.
// Keeping a profiling output pointer in ScpWindow makes this crash in Release.
void test_real_app_profiled_shortcut_arrow_initialization(const std::string& shdata) {
    dhsh::PakResourceProvider resources(
        shdata, {"800config.pak", "config.pak", "ui.pak", "map.pak"});
    dhsh::MessageBus bus;
    dhsh::ScpWindows windows;
    const auto load_window = [&](std::string_view path) {
        dhsh::ScpLoadDiagnostics load_profile;
        dhsh::ScpDocument document = dhsh::ScpParser::load(
            resources, std::string(path), {}, &load_profile);
        dhsh::MainToolbarHost::resolve_func_shortcut_layout(document);
        dhsh::ScpWindowProfile window_profile;
        return std::make_unique<dhsh::ScpWindow>(std::move(document), resources, bus,
            dhsh::ScpWindow::ImageDecoder{}, dhsh::ScpWindowOptions{}, &window_profile);
    };
    windows.push_back(load_window("ui/main/bar.scp"));
    windows.push_back(load_window("ui/main/fucnbtn_shortcut.scp"));
    dhsh::MainPanelHost host(windows, bus, resources, load_window);
    const dhsh::Widget* hide = windows.front()->find_widget("bar_funcbtn_hide");
    check(hide != nullptr && hide->visible() && hide->image() != nullptr,
        "profiled App arrow initialization did not load the real deferred APG");
}

void test_real_app_main_chat_buttons_toggle_native_panels(const std::string& shdata) {
    RealAppChatFixture app(shdata);
    real_app_expect_toggle(app, "btn_revert", "chat_revert");
    real_app_expect_toggle(app, "chat_font_choose_btn", "chat_font_choose");
    real_app_expect_toggle(app, "bar_smile", "chat_face");
    real_app_click(app, "bar_smile");
    const dhsh::Widget* face = real_app_widget(app, "chat_face");
    check(face != nullptr && face->visible()
            && face->bounds() == dhsh::LogicalRect{472, 238, 328, 328}
            && face->image() != nullptr,
        "emote.csv frame did not apply the native 800px offset and smilebg.a16");
    real_app_click(app, "bar_smile");
    real_app_expect_toggle(app, "bar_body_action", "body");
}

void test_real_app_daynight_buttons_toggle_native_panels(const std::string& shdata) {
    RealAppChatFixture app(shdata);
    real_app_expect_toggle(app, "home_btnlist_bg_rightpoint", "home_btnlist");
    real_app_expect_toggle(app, "bar_worldteam", "teamlist_map");
    real_app_expect_toggle(app, "bar_worldmap", "sys_smallmap_win");
    real_app_expect_toggle(app, "newhelp_btn", "newhelp");
}

dhsh::ScpWindow* real_app_window_for(
    RealAppChatFixture& app, std::string_view widget_name) {
    for (const auto& window : app.windows) {
        if (window->find_widget(widget_name) != nullptr) {
            return window.get();
        }
    }
    return nullptr;
}

void real_app_expect_two_internal_close_cycles(RealAppChatFixture& app,
    std::string_view opener, std::string_view closer, std::string_view panel,
    std::string_view source) {
    const std::size_t initial_windows = app.windows.size();
    const std::size_t initial_loads = app.load_counts[std::string(source)];
    const dhsh::ScpWindow* reused_window = nullptr;
    const dhsh::Widget* reused_panel = nullptr;
    for (int round = 0; round < 2; ++round) {
        real_app_click(app, opener);
        const dhsh::Widget* target = real_app_widget(app, panel);
        dhsh::ScpWindow* owner = real_app_window_for(app, panel);
        check(target != nullptr && target->visible() && owner != nullptr,
            "native panel did not open before internal close: " + std::string(panel));
        check(app.load_counts[std::string(source)] == initial_loads + (initial_loads == 0 ? 1 : 0)
                && app.windows.size() == initial_windows + (initial_loads == 0 ? 1 : 0),
            "native panel loaded more than once: " + std::string(panel));
        if (round == 0) {
            reused_window = owner;
            reused_panel = target;
        } else {
            check(owner == reused_window && target == reused_panel,
                "native panel was recreated instead of reused: " + std::string(panel));
        }
        real_app_click(app, closer);
        target = real_app_widget(app, panel);
        check(target == reused_panel && real_app_window_for(app, panel) == reused_window
                && !target->visible(),
            "native internal close did not hide the reused panel: " + std::string(panel)
                + " round=" + std::to_string(round + 1));
    }
    std::cout << "REAL_PANEL_CLOSE panel=" << panel << " rounds=2 reused_window="
              << reused_window << " reused_widget=" << reused_panel << " loads="
              << app.load_counts[std::string(source)] << '\n';
}

void test_real_app_internal_close_buttons_hide_and_reopen_panels(const std::string& shdata) {
    RealAppChatFixture app(shdata);
    real_app_expect_two_internal_close_cycles(app, "bar_worldteam", "teamlist_map_close",
        "teamlist_map", "ui/team/teamlist_map.scp");
    real_app_expect_two_internal_close_cycles(app, "newhelp_btn", "newhelp_close",
        "newhelp", "ui/help/newhelp.scp");

    constexpr std::string_view minimap_source = "ui/main/minimap.scp";
    constexpr std::string_view smallmap_source = "ui/main/smallmap.scp";
    const std::size_t initial_windows = app.windows.size();
    const std::size_t minimap_loads = app.load_counts[std::string(minimap_source)];
    const std::size_t smallmap_loads = app.load_counts[std::string(smallmap_source)];
    dhsh::ScpWindow* const minimap_window = real_app_window_for(app, "sys_map");
    dhsh::ScpWindow* const smallmap_window = real_app_window_for(app, "sys_smallmap_win");
    const dhsh::Widget* const minimap = real_app_widget(app, "sys_map");
    const dhsh::Widget* const smallmap = real_app_widget(app, "sys_smallmap_win");
    check(minimap_window != nullptr && minimap != nullptr && smallmap_window != nullptr
            && smallmap != nullptr && minimap_loads == 1 && smallmap_loads == 1,
        "real minimap/smallmap fixture did not preload both native panels");
    const bool smallmap_visible = smallmap->visible();
    if (minimap->visible()) {
        real_app_click(app, "daynight_minimapbtn");
        check(!minimap->visible(),
            "minimap entry did not hide the initially visible sys_map");
    }
    for (int round = 0; round < 2; ++round) {
        real_app_click(app, round == 0 ? "daynight_minimapbtn" : "daynight_mapname");
        check(minimap->visible() && real_app_window_for(app, "sys_map") == minimap_window,
            "minimap entry did not show the preloaded sys_map in round "
                + std::to_string(round + 1));
        real_app_click(app, "minimap_close");
        check(!minimap->visible() && real_app_widget(app, "sys_map") == minimap
                && real_app_window_for(app, "sys_map") == minimap_window
                && app.load_counts[std::string(minimap_source)] == minimap_loads
                && app.windows.size() == initial_windows,
            "minimap close did not hide and reuse sys_map in round "
                + std::to_string(round + 1));
        check(real_app_widget(app, "sys_smallmap_win") == smallmap
                && real_app_window_for(app, "sys_smallmap_win") == smallmap_window
                && smallmap->visible() == smallmap_visible
                && app.load_counts[std::string(smallmap_source)] == smallmap_loads,
            "minimap interaction incorrectly toggled sys_smallmap_win");
    }
    std::cout << "REAL_PANEL_CLOSE panel=sys_map rounds=2 reused_window=" << minimap_window
              << " reused_widget=" << minimap << " loads=" << minimap_loads
              << " smallmap_loads=" << smallmap_loads
              << " smallmap_visible=" << smallmap_visible << '\n';
}

bool real_app_has_region(
    const RealAppChatFixture& app, const dhsh::LogicalRect& bounds) {
    const auto regions = dhsh::scp_input_regions(app.windows);
    return std::find(regions.begin(), regions.end(), bounds) != regions.end();
}

void test_real_app_shortcut_arrows_toggle_bars_and_input(const std::string& shdata) {
    RealAppChatFixture app(shdata);
    real_app_click(app, "bar_barbtn_show");
    const dhsh::Widget* skills = real_app_widget(app, "skill_shortcut");
    check(skills != nullptr && skills->visible()
            && !real_app_widget(app, "bar_barbtn_show")->visible()
            && real_app_widget(app, "bar_barbtn_hide")->visible()
            && real_app_has_region(app, skills->bounds()),
        "skill arrow did not show the native bar, switch arrows and add MapInput region");
    real_app_click(app, "bar_barbtn_hide");
    check(!skills->visible()
            && real_app_widget(app, "bar_barbtn_show")->visible()
            && !real_app_widget(app, "bar_barbtn_hide")->visible()
            && !real_app_has_region(app, skills->bounds()),
        "skill hide arrow did not hide the bar and remove its MapInput region");

    const dhsh::Widget* functions = real_app_widget(app, "funcbtn_shortcut");
    check(functions != nullptr, "real funcbtn_shortcut is missing");
    const bool initially_visible = functions->visible();
    real_app_click(app, initially_visible ? "bar_funcbtn_hide" : "bar_funcbtn_show");
    check(functions->visible() != initially_visible
            && real_app_has_region(app, functions->bounds()) == functions->visible()
            && real_app_widget(app, "bar_funcbtn_show")->visible() != functions->visible()
            && real_app_widget(app, "bar_funcbtn_hide")->visible() == functions->visible(),
        "function arrow did not synchronize native bar, arrows and MapInput");
}

// Real-resource coverage for the Task 8 interaction paths: the shipped
// chatmain.scp (barwnd HIDE=1) must load its input-row images when the
// attached mode shows them, and rows scrolled past the first page must
// render inside the clip after a hide/show cycle. Render-layer pixels are
// asserted (no display-session dependency).
void test_real_chatmain_attach_and_reopen_render(const std::string& shdata) {
    dhsh::PakResourceProvider resources(shdata, {"config.pak", "ui.pak"});
    dhsh::ChatModel model;
    RecordingSendSink sink;
    for (int index = 0; index < 60; ++index) {
        dhsh::ChatMessage message;
        message.channel = 5;
        message.spans = {{dhsh::ChatSpanKind::text,
            std::string(60, static_cast<char>('a' + index % 26)), "red", {}}};
        model.append(std::move(message));
    }
    dhsh::ChatWindowHost host([&]() {
        return std::make_unique<dhsh::ScpChatWindow>(resources,
            "ui/main/chatmain.scp", model, sink, 60, 60, 549, 590);
    });
    host.toggle();
    check(host.has_window(), "real chat window was not created");

    // Attached mode reveals the input row: the real chatinputbg.a16 must
    // decode and render (hidden-at-build images load on first show).
    host.window()->set_attached(true);
    const dhsh::Widget* bar = host.window()->ui()->find_widget("chatmain_barwnd");
    check(bar != nullptr && bar->visible() && bar->image() != nullptr,
        "real chatinputbg.a16 did not load when the input row was shown");

    // Reopen path: every detached presentation starts without the attached
    // input row, even if the previous host lifetime used attached mode.
    host.toggle();
    host.toggle();
    check(!host.window()->attached() && !bar->visible(),
        "real detached chat reopen leaked the attached input row");
    auto* view = static_cast<dhsh::ListViewEx*>(
        host.window()->ui()->behavior_for("chatmain_txtlst_msg"));
    const int bottom = static_cast<int>(
        view->rows().size() - view->visible_row_capacity());
    view->set_scroll_value(view->scroll_range().min + std::max(0, bottom));
    dhsh::SoftwareRenderer renderer(549, 590);
    check(host.window()->ui()->render(renderer), "real chat UI did not render");
    const dhsh::Image& target = renderer.target();
    int list_band = 0;
    for (int y = 23; y < 460; ++y) {
        for (int x = 1; x < 546; ++x) {
            if (target.rgba[(static_cast<std::size_t>(y) * 549 + x) * 4 + 3]
                    != std::byte{0}) {
                ++list_band;
            }
        }
    }
    check(list_band > 0,
        "real chatmain rows scrolled past the first page must render after reopen");
    std::cout << "REAL_CHAT_RENDER PASS list_band=" << list_band
              << " input_visible=" << bar->visible()
              << " attached=" << host.window()->attached() << '\n';
}

void test_txtlist_font_metrics_native_skin_and_hit_geometry() {
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME = "root"
 RECT = 0,0,100,100
 WINDOW TYPE=COMBOBOX
  NAME = "combo"
  RECT = 0,0,20,20
  FIXEDPART TYPE=TXTLIST
   NAME = "list"
   RECT = 0,0,20,0
   BMP = "ui/test/native.a16"
   CLIENTRECT = 1,2,18,40
   ADDTEXT = "first"
   ADDTEXT = "second"
  END
 END
END
)SCP";
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "native.scp"),
        resources, bus, [](std::string_view, std::span<const std::byte>) {
            dhsh::Image image;
            image.width = 20;
            image.height = 30;
            image.rgba.resize(20U * 30U * 4U, std::byte{0xff});
            return image;
        });
    auto* combo = static_cast<dhsh::ComboBox*>(window.behavior_for("combo"));
    check(combo != nullptr && combo->open_dropdown(), "native-skin combo did not open");

    HDC dc = CreateCompatibleDC(nullptr);
    HFONT font = dhsh::create_default_ui_font();
    HGDIOBJ old = SelectObject(dc, font);
    TEXTMETRICW metrics{};
    check(GetTextMetricsW(dc, &metrics) != FALSE, "default UI font metrics unavailable");
    SelectObject(dc, old);
    DeleteObject(font);
    DeleteDC(dc);
    // Generic single-line row chrome adds two logical pixels above and below
    // the shared font's actual line height; no per-channel or widget constant.
    const int row_height = metrics.tmHeight + metrics.tmExternalLeading + 4;
    const dhsh::LogicalRect expected{1, 42 - 2 * row_height, 18, 2 * row_height};
    const dhsh::LogicalRect actual = combo->item_area();
    check(actual == expected,
        "TXTLIST row geometry does not derive from shared GDI font metrics: actual="
            + std::to_string(actual.x) + "," + std::to_string(actual.y) + ","
            + std::to_string(actual.width) + "," + std::to_string(actual.height)
            + " expected=" + std::to_string(expected.x) + "," + std::to_string(expected.y)
            + "," + std::to_string(expected.width) + "," + std::to_string(expected.height)
            + " font=" + std::to_string(metrics.tmHeight) + "+"
            + std::to_string(metrics.tmExternalLeading));
    check(combo->item_at({2, expected.y + 1}) == std::optional<std::size_t>{0}
            && combo->item_at({2, expected.y + row_height + 1})
                == std::optional<std::size_t>{1},
        "font-derived TXTLIST geometry and hit testing disagree");

    dhsh::SoftwareRenderer renderer(100, 100);
    window.render_popups(renderer);
    // The native skin starts at its RECT origin. The former whole-image
    // vertical scaling shifted it down to fit the text area and left y=0 empty.
    const std::size_t offset = 0;
    check(renderer.target().rgba[offset + 3] == std::byte{0xff},
        "TXTLIST BMP was scaled/shifted instead of drawn at native RECT size");
}

void test_generic_button_visual_states_and_cross_window_hover() {
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME = "root"
 RECT = 0,0,20,20
 WINDOW TYPE=BUTTON
  NAME = "button"
  RECT = 0,0,20,20
  BMPPATH = "ui/test/state"
 END
END
)SCP";
    MapResources resources;
    for (const char* state : {"default.tga", "mouseon.tga", "pressed.tga", "disable.tga"}) {
        resources.add(std::string("ui/test/state/") + state, "x");
    }
    const auto decoder = [](std::string_view path, std::span<const std::byte>) {
        dhsh::Image image;
        image.width = image.height = 20;
        const bool disabled = path.ends_with("disable.tga");
        const std::byte red = path.ends_with("default.tga") || disabled ? std::byte{0xff} : std::byte{0};
        const std::byte green = path.ends_with("mouseon.tga") ? std::byte{0xff} : std::byte{0};
        const std::byte blue = path.ends_with("pressed.tga") || disabled ? std::byte{0xff} : std::byte{0};
        const std::byte alpha = std::byte{0xff};
        image.rgba.resize(20U * 20U * 4U);
        for (std::size_t offset = 0; offset < image.rgba.size(); offset += 4) {
            image.rgba[offset] = red;
            image.rgba[offset + 1] = green;
            image.rgba[offset + 2] = blue;
            image.rgba[offset + 3] = alpha;
        }
        return image;
    };
    dhsh::MessageBus bus;
    dhsh::ScpWindows windows;
    for (int index = 0; index < 2; ++index) {
        auto document = dhsh::ScpParser::parse(::bytes(source), "state.scp");
        for (auto& [key, value] : document.windows.front().properties) {
            if (key == "RECT") {
                value = std::to_string(index * 20) + ",0,20,20";
            }
        }
        windows.push_back(std::make_unique<dhsh::ScpWindow>(
            std::move(document), resources, bus, decoder));
    }
    const auto pixel = [&windows](int x) {
        dhsh::SoftwareRenderer renderer(40, 20);
        for (auto& window : windows) {
            window->render(renderer);
        }
        const std::size_t offset = (5U * 40U + static_cast<std::size_t>(x)) * 4U;
        return std::array<std::byte, 4>{renderer.target().rgba[offset],
            renderer.target().rgba[offset + 1], renderer.target().rgba[offset + 2],
            renderer.target().rgba[offset + 3]};
    };
    const auto move = [&windows](int x) {
        dhsh::handle_scp_event(windows,
            mouse_event(dhsh::WindowEvent::Type::mouse_move, {x, 5}));
    };
    check(pixel(5) == std::array<std::byte, 4>{std::byte{0xff}, std::byte{0}, std::byte{0}, std::byte{0xff}},
        "generic button did not load and render its normal state");
    move(5);
    check(pixel(5) == std::array<std::byte, 4>{std::byte{0}, std::byte{0xff}, std::byte{0}, std::byte{0xff}},
        "generic button did not render its mouseon state");
    move(25);
    check(pixel(5) == std::array<std::byte, 4>{std::byte{0xff}, std::byte{0}, std::byte{0}, std::byte{0xff}}
            && pixel(25) == std::array<std::byte, 4>{std::byte{0}, std::byte{0xff}, std::byte{0}, std::byte{0xff}},
        "moving to another SCP window left the old button hovered");
    dhsh::handle_scp_event(windows,
        mouse_event(dhsh::WindowEvent::Type::left_button_down, {5, 5}));
    check(pixel(5) == std::array<std::byte, 4>{std::byte{0}, std::byte{0}, std::byte{0xff}, std::byte{0xff}},
        "generic button did not render its pressed state");
    dhsh::handle_scp_event(windows,
        mouse_event(dhsh::WindowEvent::Type::left_button_up, {5, 5}));
    windows[0]->find_widget("button")->set_enabled(false);
    check(pixel(5) == std::array<std::byte, 4>{std::byte{0xff}, std::byte{0}, std::byte{0xff}, std::byte{0xff}},
        "disabled did not take priority over the generic button hover state");
}

void test_showhide_toggles_target_without_revealing_hidden_descendants() {
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME = "root"
 RECT = 0,0,100,30
 WINDOW TYPE=BUTTON
  NAME = "chat_choose"
  RECT = 0,0,20,20
  MESSAGE = FSM_BTN_MSG 1 SHOWHIDE "chat_show"
 END
 WINDOW TYPE=WIN
  NAME = "chat_show"
  RECT = 30,0,30,20
  HIDE = 1
  WINDOW TYPE=BUTTON
   NAME = "declared_hidden_child"
   RECT = 0,0,10,10
   HIDE = 1
  END
 END
END
)SCP";
    MapResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "showhide.scp"),
        resources, bus);
    std::size_t bus_messages = 0;
    bus.subscribe("chat_choose", "FSM_BTN_MSG",
        [&bus_messages](const dhsh::UiMessage&) { ++bus_messages; });
    const auto click_choose = [&window] {
        window.handle_event(mouse_event(
            dhsh::WindowEvent::Type::left_button_down, {5, 5}));
        window.handle_event(mouse_event(
            dhsh::WindowEvent::Type::left_button_up, {5, 5}));
    };
    check(!window.find_widget("chat_show")->visible()
            && !window.find_widget("declared_hidden_child")->visible(),
        "SHOWHIDE fixture must start with its target subtree hidden");
    click_choose();
    check(window.find_widget("chat_show")->visible(),
        "SHOWHIDE button click did not reveal its target");
    check(!window.find_widget("declared_hidden_child")->visible(),
        "SHOWHIDE revealed a descendant whose own HIDE state must be preserved");
    check(bus_messages == 0,
        "SHOWHIDE is local UI visibility, not a MessageBus CODE dispatch");
    click_choose();
    check(!window.find_widget("chat_show")->visible()
            && !window.find_widget("declared_hidden_child")->visible(),
        "a second SHOWHIDE click must hide the target again");
    const auto declarations = window.message_declarations();
    check(declarations.size() == 1 && declarations.front().control == "chat_choose"
            && declarations.front().code == "chat_show",
        "SHOWHIDE target is missing from message_declarations");
    check(window.diagnostics().empty(),
        "valid SHOWHIDE produced an Unsupported MESSAGE diagnostic");
}

void test_chat_host_restores_embedded_chat_from_real_buttons() {
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME = "root"
 RECT = 0,0,200,100
 WINDOW TYPE=BUTTON
  NAME = "bar_close"
  RECT = 0,0,20,20
  MESSAGE = FSM_BTN_MSG 1 CODE "OnChatClick"
  MESSAGE = FSM_BTN_MSG 1 CODE "OnShowHideChatInfo"
 END
 WINDOW TYPE=WIN
  NAME = "chat"
  RECT = 30,0,100,60
  WINDOW TYPE=BUTTON
   NAME = "embedded_child"
   RECT = 0,0,20,20
  END
 END
END
)SCP";
    MapResources embedded_resources;
    dhsh::MessageBus embedded_messages;
    dhsh::ScpWindow embedded(
        dhsh::ScpParser::parse(::bytes(source), "embedded_chat.scp"),
        embedded_resources, embedded_messages);
    std::size_t close_messages = 0;
    embedded_messages.subscribe("bar_close", "FSM_BTN_MSG",
        [&close_messages](const dhsh::UiMessage&) { ++close_messages; });

    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    dhsh::ChatWindowHost host([&]() {
        return make_chat_window(resources, model, sink, 60, 60, 549, 590);
    });
    host.bind_main_chat(embedded, embedded_messages);
    const auto embedded_visible = [&embedded] {
        return embedded.find_widget("chat")->visible()
            && embedded.find_widget("embedded_child")->visible();
    };
    check(embedded_visible(), "embedded chat fixture must start visible");

    host.toggle();
    check(host.visible() && !embedded_visible(),
        "opening the detached chat must hide the embedded chat subtree");
    embedded.handle_event(mouse_event(
        dhsh::WindowEvent::Type::left_button_down, {5, 5}));
    embedded.handle_event(mouse_event(
        dhsh::WindowEvent::Type::left_button_up, {5, 5}));
    check(close_messages == 2,
        "the real bar_close click must dispatch both declared CODE messages");
    check(!host.visible() && embedded_visible(),
        "two bar_close CODE messages must idempotently restore embedded chat");

    for (int round = 0; round < 2; ++round) {
        host.toggle();
        check(host.visible() && !embedded_visible(),
            "reopening the detached chat must hide embedded chat again");
        check(!host.window()->attached(),
            "each detached open must start without the attached input row");
        const dhsh::LogicalRect switch_bounds =
            host.window()->ui()->find_widget("chatmain_switch")->bounds();
        click_client(host.window()->handle(), switch_bounds.x + 2, switch_bounds.y + 2);
        check(!host.visible() && embedded_visible(),
            "chatmain_switch must close the detached window and restore embedded chat");
        check(!host.window()->attached()
                && !host.window()->ui()->find_widget("chatmain_barwnd")->visible(),
            "chatmain_switch must reset attached input state before the next open");
        host.toggle();
        check(host.visible() && !host.window()->attached()
                && !host.window()->ui()->find_widget("chatmain_barwnd")->visible(),
            "reopening after chatmain_switch leaked an attached input row");
        host.toggle();
        check(!host.visible() && embedded_visible(),
            "the second host close did not restore embedded chat");
    }
}

void test_main_bar_preview_invalidates_visible_detached_window() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    dhsh::ChatWindowHost host([&]() {
        return make_chat_window(resources, model, sink, 60, 60, 549, 590);
    });
    host.bind_chat_model(model);
    host.toggle();
    ValidateRect(host.window()->handle(), nullptr);
    dhsh::MessageBus bus;
    dhsh::ScpWindow bar_window = make_bar_window(resources, bus);
    dhsh::MainChatBar bar(bar_window, bus, sink, &model);
    bar_window.handle_event(mouse_event(
        dhsh::WindowEvent::Type::left_button_down, {100, 590}));
    bar_window.handle_event(mouse_event(
        dhsh::WindowEvent::Type::left_button_up, {100, 590}));
    bar_window.handle_event(text_event("refresh now"));
    bar.note_key_down(VK_RETURN);
    bar_window.handle_event(key_event(VK_RETURN));
    RECT update{};
    check(model.visible_messages().size() == 1
            && GetUpdateRect(host.window()->handle(), &update, FALSE) != FALSE,
        "main-bar offline preview did not synchronously invalidate the visible detached window");
}

void test_main_chat_bar_offline_preview_uses_real_enter_path() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindow window = make_bar_window(resources, bus);
    dhsh::ChatModel model;
    RecordingSendSink sink;
    dhsh::MainChatBar bar(window, bus, sink, &model);
    auto* edit = static_cast<dhsh::RichEdit*>(window.behavior_for("input_mes"));
    check(edit != nullptr, "offline preview input edit was not registered");
    using Type = dhsh::WindowEvent::Type;
    window.handle_event(mouse_event(Type::left_button_down, {100, 590}));
    window.handle_event(mouse_event(Type::left_button_up, {100, 590}));
    const auto enter = [&window, &bar] {
        bar.note_key_down(VK_RETURN);
        window.handle_event(key_event(VK_RETURN));
    };
    enter();
    check(sink.sends.empty() && model.visible_messages().empty(),
        "empty main-bar Enter must neither send nor append a preview");

    const std::string long_text(120, 'L');
    window.handle_event(text_event(long_text));
    enter();
    check(sink.sends.size() == 1 && model.visible_messages().size() == 1,
        "offline main-bar Enter must send once and append one local preview");
    const dhsh::ChatMessage& first = model.visible_messages().front();
    check(first.channel == 1 && first.sender == "\xE6\x9C\xAC\xE5\x9C\xB0\xE9\xA2\x84\xE8\xA7\x88",
        "local preview must use the current channel and explicit sender");
    check(first.spans.size() == 1
            && first.spans.front().kind == dhsh::ChatSpanKind::text
            && first.spans.front().text == long_text
            && first.spans.front().color == "red"
            && first.spans.front().link.empty(),
        "local preview text mismatch: expected_bytes=" + std::to_string(long_text.size())
            + " actual_bytes=" + (first.spans.empty() ? std::string("0")
                : std::to_string(first.spans.front().text.size())));
    check(edit->text().empty(), "offline main-bar Enter must clear the edit");

    auto* combo = static_cast<dhsh::ComboBox*>(
        window.behavior_for("bar_txtlstchanel"));
    check(combo != nullptr && combo->select(4), "world channel was not selectable");
    bus.dispatch({"bar_txtlstchanel", "FSM_COMBOBOX_SELECTED", -1,
        "OnChannelSel", "bar.scp"});
    window.handle_event(text_event("world"));
    enter();
    check(sink.sends.size() == 2 && sink.sends.back().first == 5
            && model.visible_messages().size() == 2
            && model.visible_messages().back().channel == 5
            && model.visible_messages().back().spans.front().text == "world"
            && bar.selected_channel() == 5,
        "world-channel preview must use and retain the selected channel");
    enter();
    check(sink.sends.size() == 2 && model.visible_messages().size() == 2,
        "empty Enter after a preview must not duplicate the last message");
}

void test_detached_chat_offline_preview_uses_real_enter_path() {
    MapResources resources;
    dhsh::ChatModel model;
    RecordingSendSink sink;
    auto window = make_chat_window(resources, model, sink, 60, 60, 549, 590, true);
    window->set_attached(true);
    auto* edit = static_cast<dhsh::RichEdit*>(
        window->ui()->behavior_for("chatmain_input_mes"));
    auto* view = static_cast<dhsh::ListViewEx*>(
        window->ui()->behavior_for("chatmain_txtlst_msg"));
    check(edit != nullptr && view != nullptr,
        "offline detached chat input or shared list was not registered");
    click_client(window->handle(), 100, 545);
    SendMessageW(window->handle(), WM_KEYDOWN, VK_RETURN, 0);
    check(sink.sends.empty() && model.visible_messages().empty() && view->rows().empty(),
        "empty detached Enter must neither send nor append a preview");

    const std::string long_text(120, 'D');
    for (const char value : long_text) {
        SendMessageW(window->handle(), WM_CHAR,
            static_cast<unsigned char>(value), 0);
    }
    SendMessageW(window->handle(), WM_KEYDOWN, VK_RETURN, 0);
    check(sink.sends.size() == 1 && model.visible_messages().size() == 1
            && sink.sends.front().second == long_text
            && model.visible_messages().front().sender == "\xE6\x9C\xAC\xE5\x9C\xB0\xE9\xA2\x84\xE8\xA7\x88"
            && model.visible_messages().front().spans.front().text == long_text
            && edit->text().empty(),
        "detached offline Enter must preserve the complete long text");
    check(!view->rows().empty(),
        "detached offline preview did not update the shared ListViewEx rows");

    auto* combo = static_cast<dhsh::ComboBox*>(
        window->ui()->behavior_for("chatmain_txtlstchanel"));
    check(combo != nullptr && combo->select(4), "detached world channel was not selectable");
    window->messages().dispatch({"chatmain_txtlstchanel", "FSM_COMBOBOX_SELECTED",
        -1, "OnChannelSel", "chatmain.scp"});
    SendMessageW(window->handle(), WM_CHAR, L'W', 0);
    SendMessageW(window->handle(), WM_KEYDOWN, VK_RETURN, 0);
    check(sink.sends.size() == 2 && sink.sends.back().first == 5
            && model.visible_messages().size() == 2
            && model.visible_messages().back().channel == 5
            && model.visible_messages().back().spans.front().text == "W"
            && window->selected_channel() == 5 && view->rows().size() >= 2,
        "detached world preview must use the selected channel and remain visible");
}

void test_toolbar_hover_zoom_layout_formula() {
    using Host = dhsh::MainToolbarHost;
    check(Host::hovered_slot_index(400) == -1
            && Host::hovered_slot_index(437) == 0
            && Host::hovered_slot_index(499) == 2
            && Host::hovered_slot_index(778) == -1,
        "hovered_slot_index does not match 31px slots from x=437");
    check(Host::hover_scale_for_distance(0) == 192
            && Host::hover_scale_for_distance(96) == 128
            && Host::hover_scale_for_distance(-48) == 144
            && Host::scaled_icon_size(128) == 32
            && Host::scaled_icon_size(144) == 36
            && Host::scaled_icon_size(192) == 48,
        "R=96 Q8.8 hover scale formula mismatch");

    const dhsh::ScpNode dummy_node;
    dhsh::Widget scaled_button(&dummy_node, "toolbar.scp", {437, 568, 31, 32}, true);
    dhsh::Image icon;
    icon.width = icon.height = 64;
    icon.rgba.assign(64U * 64U * 4U, std::byte{0xff});
    scaled_button.set_image(icon);
    scaled_button.set_render_scale(128);
    check(scaled_button.hit_bounds() == dhsh::LogicalRect{437, 568, 32, 32},
        "32px scaled button must sit at y=568 with bottom edge 600");
    scaled_button.set_render_scale(192);
    check(scaled_button.hit_bounds() == dhsh::LogicalRect{429, 552, 48, 48},
        "48px scaled button must sit at y=552 with bottom edge 600 and centered x");
    scaled_button.set_render_scale(170);
    check(scaled_button.hit_bounds() == dhsh::LogicalRect{432, 558, 42, 42},
        "42px scaled button must sit at y=558 with bottom edge 600");
    // Parent/child draw-left-edge parity at middle scales: hovered main
    // buttons and submenu children both use the scaled width as their bounds
    // width, so both hit rects share x exactly (covers scale values like
    // 143/151/168 that slot-confined hover cannot reach while the menu
    // stays open).
    for (std::uint32_t scale : {143U, 151U, 168U}) {
        const int w = static_cast<int>(Host::scaled_icon_size(scale));
        dhsh::Widget parent_button(&dummy_node, "toolbar.scp",
            {437, 568, w, 32}, true);
        parent_button.set_image(icon);
        parent_button.set_render_scale(scale);
        dhsh::Widget child_button(&dummy_node, "toolbar.scp",
            {437, 536, w, 32}, true);
        child_button.set_image(icon);
        child_button.set_render_scale(scale);
        const dhsh::LogicalRect parent_hit = parent_button.hit_bounds();
        const dhsh::LogicalRect child_hit = child_button.hit_bounds();
        check(parent_hit == dhsh::LogicalRect{437, 600 - w, w, w}
                && child_hit.x == parent_hit.x && child_hit.width == w
                && child_hit.height == w && child_hit.y + w == 568,
            "parent/child must share the same draw left edge at middle scales");
    }

    const auto idle = Host::compute_toolbar_layout(400);
    for (int i = 0; i < 11; ++i) {
        check(idle[i].x == 437 + 31 * i && idle[i].width == 31 && idle[i].scale == 128,
            "idle toolbar slots must sit at 437+31*i with scale 128");
    }

    // Every slot derives scale from d=abs(cursor_x-cx_i), cx_i=452+31*i.
    // Only the slot whose center equals cursor_x reaches 192.
    const auto clan = Host::compute_toolbar_layout(669);
    check(clan[7].x == 646 && clan[7].width == 48 && clan[7].scale == 192,
        "clan center hover must reach 192 without a +11 coordinate offset");
    for (int i = 0; i < 11; ++i) {
        const auto expected = Host::hover_scale_for_distance(669 - (452 + 31 * i));
        check(clan[i].scale == expected
                && clan[i].width == static_cast<int>(Host::scaled_icon_size(expected)),
            "each slot scale/width must come from its base-center distance");
        if (i > 0) {
            check(clan[i].x == clan[i - 1].x + clan[i - 1].width,
                "right neighbors must accumulate adjacent scaled widths");
        }
    }
    check(clan[6].scale == Host::hover_scale_for_distance(31)
            && clan[8].scale == Host::hover_scale_for_distance(31)
            && clan[6].scale == clan[8].scale,
        "symmetric neighbors at d=31 must share the same bump scale");

    // Moving inside the same slot updates scale instead of sticking at 192.
    const auto clan_off = Host::compute_toolbar_layout(655);
    check(clan_off[7].scale == Host::hover_scale_for_distance(14)
            && clan_off[7].scale < 192 && clan_off[7].scale > 128,
        "off-center move inside clan slot must lower its scale below 192");
    int forced_192 = 0;
    for (const auto& slot : clan_off) {
        if (slot.scale == 192) ++forced_192;
    }
    check(forced_192 == 0, "no slot may be hardcoded to 192 off-center");

    // Crossing the slot 2/3 boundary must be continuous from either side.
    const auto left_edge = Host::compute_toolbar_layout(529);
    const auto right_edge = Host::compute_toolbar_layout(530);
    for (int i = 0; i < 11; ++i) {
        check(left_edge[i].width == right_edge[i].width
                && std::abs(left_edge[i].x - right_edge[i].x) <= 1,
            "crossing a 31px slot boundary must not jump the horizontal bump");
    }
    // Sweeping across the boundary lets both adjacent buttons reach 192 at
    // their own centers while the neighbor stays below 192.
    const auto star = Host::compute_toolbar_layout(514);
    const auto pop = Host::compute_toolbar_layout(545);
    check(star[2].scale == 192 && star[3].scale < 192
            && pop[3].scale == 192 && pop[2].scale < 192,
        "adjacent buttons on both sides of a boundary must each reach 192 at center");

    int prev_peak = -1;
    for (int x = 437; x < 778; ++x) {
        const auto sweep = Host::compute_toolbar_layout(x);
        int peak = 0;
        for (int i = 1; i < 11; ++i) {
            if (sweep[i].scale > sweep[peak].scale) peak = i;
        }
        check(peak == Host::hovered_slot_index(x),
            "horizontal sweep peak must follow the cursor slot");
        if (prev_peak >= 0) {
            check(std::abs(peak - prev_peak) <= 1,
                "sweep peak must move continuously across adjacent slots");
        }
        prev_peak = peak;
    }
    const auto reset = Host::compute_toolbar_layout(400);
    for (int i = 0; i < 11; ++i) {
        check(reset[i].x == 437 + 31 * i && reset[i].width == 31 && reset[i].scale == 128,
            "leaving the toolbar must reset every slot to scale 128");
    }
}

void test_hover_tooltip_renders_multiline_and_color_prefix() {
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME = "root"
 RECT = 0,0,200,200
 WINDOW TYPE=BUTTON
  NAME = "tip_button"
  RECT = 100,100,32,32
  BMPPATH = "ui/test/tip"
  TIPS = "魔星降世 #red当前可进行时运卜卦"
 END
 WINDOW TYPE=BUTTON
  NAME = "tip_multiline"
  RECT = 10,150,32,32
  BMPPATH = "ui/test/tip"
  TIPS = "物品\n快捷键：ALT-E"
 END
 WINDOW TYPE=BUTTON
  NAME = "tip_long"
  RECT = 760,100,32,32
  BMPPATH = "ui/test/tip"
  TIPS = "您需要在星神附体中装备任意一个突破4级的金卡或红卡，并消耗任意一张10级金卡及1080副本积分，方可解锁星主功能。"
 END
END
)SCP";
    MapResources resources;
    resources.add("ui/test/tip/default.tga", "x");
    const auto decoder = [](std::string_view, std::span<const std::byte>) {
        dhsh::Image image;
        image.width = image.height = 32;
        image.rgba.assign(32U * 32U * 4U, std::byte{0xff});
        return image;
    };
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(dhsh::ScpParser::parse(bytes(source), "tips.scp"),
        resources, bus, decoder);
    const auto fill_white = [](dhsh::SoftwareRenderer& renderer) {
        dhsh::Image white;
        white.width = 800;
        white.height = 600;
        white.rgba.assign(800U * 600U * 4U, std::byte{255});
        renderer.draw(white, 0, 0);
    };
    const auto pixel_at = [](const dhsh::SoftwareRenderer& renderer, int x, int y) {
        const std::size_t offset = (static_cast<std::size_t>(y) * 800 + x) * 4;
        return std::array<int, 4>{
            std::to_integer<int>(renderer.target().rgba[offset]),
            std::to_integer<int>(renderer.target().rgba[offset + 1]),
            std::to_integer<int>(renderer.target().rgba[offset + 2]),
            std::to_integer<int>(renderer.target().rgba[offset + 3])};
    };

    check(!window.hovered_tooltip().has_value(),
        "tooltip must be empty before any hover");
    window.handle_event(mouse_event(dhsh::WindowEvent::Type::mouse_move, {116, 116}));
    check(window.hovered_tooltip()
            == std::optional<std::string>{"魔星降世 #red当前可进行时运卜卦"},
        "hovering a TIPS button did not expose its inline-color tooltip text");
    dhsh::SoftwareRenderer renderer(800, 600);
    fill_white(renderer);
    check(window.render_popups(renderer),
        "render_popups did not draw the hovered tooltip");
    // RealTipMgr mode 1: 1 line -> box_w = text_w + 6, box_h = 15 + 4 = 19.
    // Box starts at (116, 97) with NO border; padding is x+3 / y+2.
    check(pixel_at(renderer, 116, 97) == std::array<int, 4>{124, 124, 124, 255}
            && pixel_at(renderer, 118, 98) == std::array<int, 4>{124, 124, 124, 255},
        "borderless tooltip corner/padding must be 50% black (alpha 131) over white");
    bool found_efefef_text = false;
    bool found_glyph_shadow = false;
    bool found_inline_red_text = false;
    for (int y = 97; y < 116; ++y) {
        for (int x = 116; x < 360; ++x) {
            const auto p = pixel_at(renderer, x, y);
            if (p[0] >= 235 && p[0] <= 243 && p[1] == p[0] && p[2] == p[0]) {
                found_efefef_text = true;
            }
            if (p[0] < 40 && p[1] < 40 && p[2] < 40) {
                found_glyph_shadow = true;
            }
            if (p[0] > 200 && p[1] < 40 && p[2] < 60 && x > 175) {
                found_inline_red_text = true;
            }
        }
    }
    check(found_efefef_text && found_glyph_shadow,
        "tooltip must draw #EFEFEF glyphs with a dark glyph shadow");
    check(found_inline_red_text,
        "tooltip must support mid-string #red spans alongside #EFEFEF text");

    window.handle_event(mouse_event(dhsh::WindowEvent::Type::mouse_move, {26, 166}));
    check(window.hovered_tooltip() == std::optional<std::string>{"物品\n快捷键：ALT-E"},
        "multi-line TIPS text was not preserved");
    dhsh::SoftwareRenderer multi(800, 600);
    fill_white(multi);
    check(window.render_popups(multi), "multi-line tooltip did not render");
    // 2 lines -> box_h = 30 + 4 = 34; box rows 132..165, borderless.
    check(pixel_at(multi, 26, 132) == std::array<int, 4>{124, 124, 124, 255}
            && pixel_at(multi, 27, 133) == std::array<int, 4>{124, 124, 124, 255}
            && pixel_at(multi, 26, 166) == std::array<int, 4>{255, 255, 255, 255},
        "two-line borderless tooltip must use 15px pitch with y+2 padding");

    window.handle_event(mouse_event(dhsh::WindowEvent::Type::mouse_move, {770, 116}));
    dhsh::SoftwareRenderer clamped(800, 600);
    fill_white(clamped);
    check(window.render_popups(clamped), "long tooltip did not render");
    // MeasureText wraps at 324px and caps box width at 330px: 770 + 330 > 800
    // flips the box to the left of the cursor instead of clipping at x=799.
    check(pixel_at(clamped, 799, 100) == std::array<int, 4>{255, 255, 255, 255}
            && pixel_at(clamped, 769, 100) != std::array<int, 4>{255, 255, 255, 255}
            && pixel_at(clamped, 770, 100) == std::array<int, 4>{255, 255, 255, 255},
        "324px wrap / 330px box cap must keep long tooltips inside the viewport");
    check(pixel_at(clamped, 769, 83) == std::array<int, 4>{124, 124, 124, 255}
            && pixel_at(clamped, 769, 81) == std::array<int, 4>{255, 255, 255, 255}
            && pixel_at(clamped, 771, 83) == std::array<int, 4>{255, 255, 255, 255}
            && pixel_at(clamped, 769, 116) == std::array<int, 4>{255, 255, 255, 255},
        "0x16 long tooltip must wrap at 324px into 2 lines (box_h=34, top y=82)");

    window.handle_event(mouse_event(dhsh::WindowEvent::Type::mouse_move, {500, 300}));
    check(!window.hovered_tooltip().has_value(),
        "moving off the button did not clear the tooltip");
    dhsh::SoftwareRenderer cleared(800, 600);
    check(!window.render_popups(cleared),
        "tooltip kept drawing after the hover ended");
}

void test_real_app_main_toolbar_buttons_and_hover_submenus(const std::string& shdata) {
    RealAppChatFixture app(shdata);
    const dhsh::Widget* toolbar = real_app_widget(app, "barwnd_toolbar");
    const dhsh::Widget* bar_bg = real_app_widget(app, "barwnd_toolbar_bg");
    check(toolbar != nullptr && toolbar->bounds() == dhsh::LogicalRect{426, 568, 374, 32},
        "WBarWnd root must be (426,568,374,32)");
    check(bar_bg != nullptr && bar_bg->bounds() == dhsh::LogicalRect{426, 582, 376, 24}
            && bar_bg->image() != nullptr && bar_bg->image()->width == 376
            && bar_bg->image()->height == 24,
        "bkbmp_800 must draw at native 376x24 aligned to (426,582)");
    check(real_app_widget(app, "barwnd_toolbar_submenu_bg") == nullptr,
        "vertical submenus must not have a horizontal blue background");

    struct ExpectedMain {
        const char* name;
        const char* tips;
    };
    constexpr ExpectedMain kMain[] = {
        {"barwnd_toolbar_attr", "人物状态\n快捷键：ALT-W"},
        {"barwnd_toolbar_pocket", "物品\n快捷键：ALT-E"},
        {"barwnd_toolbar_starpalace", "星宫图鉴"},
        {"barwnd_toolbar_pop1", nullptr},
        {"barwnd_toolbar_magic", "魔星降世 #red当前可进行时运卜卦"},
        {"barwnd_toolbar_team", "组队\n快捷键：ALT-T"},
        {"barwnd_toolbar_task", "任务\n快捷键：ALT-Q"},
        {"barwnd_toolbar_clan", "家族\n快捷键：ALT-J"},
        {"barwnd_toolbar_friend", "好友\n快捷键：ALT-F"},
        {"barwnd_toolbar_shop", "元宝商店"},
        {"barwnd_toolbar_mail", "信箱\n快捷键：ALT-L"},
    };
    for (std::size_t index = 0; index < std::size(kMain); ++index) {
        const dhsh::Widget* button = real_app_widget(app, kMain[index].name);
        const dhsh::LogicalRect expected{437 + static_cast<int>(index) * 31, 568, 31, 32};
        check(button != nullptr && button->visible() && button->supported()
                && button->bounds() == expected && button->render_scale() == 128,
            std::string("bottom toolbar button slot mismatch: ") + kMain[index].name);
        for (const auto state : {dhsh::WidgetImageState::normal,
                 dhsh::WidgetImageState::hover, dhsh::WidgetImageState::pressed}) {
            const dhsh::Image* image = button->image(state);
            check(image != nullptr && image->width == 64 && image->height == 64,
                std::string("toolbar button must keep native 64x64 source for zoom: ")
                    + kMain[index].name);
        }
        if (kMain[index].tips != nullptr) {
            check(button->node().property("TIPS") != nullptr
                    && dhsh::scp_unquote(*button->node().property("TIPS")) == kMain[index].tips,
                std::string("bottom toolbar tooltip mismatch: ") + kMain[index].name);
        } else {
            check(button->node().property("TIPS") == nullptr,
                "pop1 must keep its empty native tooltip");
        }
    }

    struct ExpectedSubmenu {
        const char* parent;
        std::vector<std::pair<const char*, const char*>> children;
    };
    const std::vector<ExpectedSubmenu> submenus = {
        {"barwnd_toolbar_starpalace",
            {{"barwnd_toolbar_starlegend", "星宿传说"},
                {"barwnd_toolbar_stargod", "星神降临"},
                {"barwnd_toolbar_starmoon",
                    "您需要在星神附体中装备任意一个突破4级的金卡或红卡，并消耗任意一张10级金卡及1080副本积分，方可解锁星主功能。"},
                {"barwnd_toolbar_xingpan", "星盘"}}},
        {"barwnd_toolbar_pop1",
            {{"barwnd_toolbar_trade", "交易\n快捷键：ALT-X"},
                {"barwnd_toolbar_give", "给予\n快捷键：ALT-G"}}},
        {"barwnd_toolbar_magic", {{"barwnd_toolbar_xingmingjuan", "星命卷"}}},
        {"barwnd_toolbar_task", {{"barwnd_toolbar_dailytask", "今日任务"}}},
        {"barwnd_toolbar_clan",
            {{"barwnd_toolbar_faction", "帮派\n快捷键：ALT-B"}, {"barwnd_toolbar_camp", "阵营"}}},
        {"barwnd_toolbar_friend", {{"barwnd_toolbar_home", "家园"}}},
        {"barwnd_toolbar_shop", {{"barwnd_toolbar_changwantequan", "畅玩特权"}}},
    };
    const std::size_t window_count = app.windows.size();
    for (const ExpectedSubmenu& menu : submenus) {
        const dhsh::Widget* parent = real_app_widget(app, menu.parent);
        check(parent != nullptr, std::string("missing submenu parent: ") + menu.parent);
        for (const auto& [child_name, tip] : menu.children) {
            const dhsh::Widget* child = real_app_widget(app, child_name);
            check(child != nullptr && !child->visible(),
                std::string("submenu button must start hidden: ") + child_name);
        }
        const dhsh::LogicalRect slot = parent->bounds();
        check(parent->hit_bounds() == dhsh::LogicalRect{slot.x, 568, 32, 32},
            std::string("resting 32px button hit rect must sit at y=568: ") + menu.parent);
        app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move,
            {slot.x + slot.width / 2, slot.y + 16}));
        check(parent->render_scale() == 192
                && parent->hit_bounds() == dhsh::LogicalRect{slot.x - 8, 552, 48, 48},
            std::string("hovered 48px button hit rect must sit at y=552 with bottom 600: ")
                + menu.parent);
        const int parent_x = parent->bounds().x;
        for (std::size_t index = 0; index < menu.children.size(); ++index) {
            const dhsh::Widget* child = real_app_widget(app, menu.children[index].first);
            const dhsh::LogicalRect hit = child != nullptr ? child->hit_bounds() : dhsh::LogicalRect{};
            check(child != nullptr && child->visible() && child->supported()
                    && child->render_scale() == 192
                    && child->bounds().x == parent_x
                    && child->bounds().width == parent->bounds().width
                    && child->bounds().y == 528 - 40 * static_cast<int>(index)
                    && hit == dhsh::LogicalRect{parent_x,
                        512 - 40 * static_cast<int>(index), 48, 48}
                    && hit.x == parent->hit_bounds().x
                    && dhsh::scp_unquote(*child->node().property("TIPS"))
                        == menu.children[index].second,
                std::string("vertical submenu child bottom-aligned hit mismatch: ")
                    + menu.children[index].first);
        }
        // Parent and children must stay in lock-step at every scale: same
        // base address, same scaled width (identical draw left edge), same
        // render scale, and the dynamic (slot_h + scaled_h) / 2 Y step.
        const auto check_sync = [&](int distance) {
            app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move,
                {slot.x + slot.width / 2 - distance, slot.y + 16}));
            const std::uint32_t expected = dhsh::MainToolbarHost::hover_scale_for_distance(distance);
            const int h = static_cast<int>(dhsh::MainToolbarHost::scaled_icon_size(expected));
            const int step_y = (32 + h) / 2;
            const dhsh::LogicalRect parent_hit = parent->hit_bounds();
            check(parent->render_scale() == expected && parent_hit.height == h
                    && parent_hit.y + parent_hit.height == 600,
                std::string("parent scale/height mismatch at d=")
                    + std::to_string(distance) + ": " + menu.parent);
            for (std::size_t index = 0; index < menu.children.size(); ++index) {
                const dhsh::Widget* child = real_app_widget(app, menu.children[index].first);
                const dhsh::LogicalRect child_hit = child->hit_bounds();
                check(child->visible() && child->render_scale() == expected
                        && child->bounds().x == parent->bounds().x
                        && child->bounds().width == parent->bounds().width
                        && child_hit.x == parent_hit.x
                        && child_hit.width == parent_hit.width
                        && child_hit.height == h
                        && child_hit.y + child_hit.height
                            == 600 - step_y * static_cast<int>(index + 1),
                    std::string("submenu sync mismatch (child ")
                        + menu.children[index].first + ") at d="
                        + std::to_string(distance));
            }
            return h;
        };
        // Sliding in from the left edge keeps parent/children in lock-step at
        // every scale and grows the child column monotonically.
        int previous_h = 0;
        int growth_steps = 0;
        for (int distance = 15; distance >= 1; --distance) {
            const int h = check_sync(distance);
            check(h >= previous_h,
                std::string("sliding toward the center must not shrink the submenu: ")
                    + menu.parent);
            if (h > previous_h) ++growth_steps;
            previous_h = h;
        }
        check(growth_steps >= 3,
            std::string("sliding toward the center must grow the submenu in steps: ")
                + menu.parent);
        // Back to the exact center (48px appears immediately when jumped to).
        app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move,
            {slot.x + slot.width / 2, slot.y + 16}));
        check(parent->render_scale() == 192
                && real_app_widget(app, menu.children[0].first)->hit_bounds().height == 48,
            std::string("jumping straight to center must show the full 48px stack: ")
                + menu.parent);
        // Moving onto a child keeps the whole stack and main-button zoom alive.
        const dhsh::LogicalRect first_hit = real_app_widget(app, menu.children[0].first)->hit_bounds();
        app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move,
            {first_hit.x + 24, first_hit.y + 24}));
        check(parent->render_scale() == 192, "moving into child dropped main-button zoom");
        for (const auto& [child_name, tip] : menu.children) {
            check(real_app_widget(app, child_name)->visible(),
                std::string("moving into the vertical stack hid a sibling: ") + child_name);
        }
        if (std::string_view(menu.parent) == "barwnd_toolbar_pop1") {
            real_app_click(app, "barwnd_toolbar_pop1");
            check(real_app_widget(app, "teamlist_map") == nullptr
                    && real_app_widget(app, "team_worldteam") == nullptr
                    && app.windows.size() == window_count,
                "pop1 click must not open any panel");
        }
        // Moving straight onto another main button switches immediately.
        const dhsh::Widget* attr = real_app_widget(app, "barwnd_toolbar_attr");
        app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move, {452, 584}));
        check(attr->render_scale() == 192,
            "moving to another main button must zoom that button immediately");
        for (const auto& [child_name, tip] : menu.children) {
            check(!real_app_widget(app, child_name)->visible(),
                std::string("switching main buttons must hide previous children: ") + child_name);
        }
        // Leaving both the main button and the stack hides and resets to 128.
        app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move, {400, 300}));
        for (std::size_t index = 0; index < std::size(kMain); ++index) {
            const dhsh::Widget* button = real_app_widget(app, kMain[index].name);
            check(button->render_scale() == 128
                    && button->bounds() == dhsh::LogicalRect{
                        437 + static_cast<int>(index) * 31, 568, 31, 32},
                "leaving the toolbar did not reset all main buttons to 128");
        }
        for (const auto& [child_name, tip] : menu.children) {
            check(!real_app_widget(app, child_name)->visible(),
                std::string("leaving the toolbar did not hide submenu child: ") + child_name);
        }
    }
    // Clicking a hover-only container must not pin its submenu open.
    app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move, {545, 584}));
    real_app_click(app, "barwnd_toolbar_pop1");
    app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move, {545, 300}));
    check(!real_app_widget(app, "barwnd_toolbar_trade")->visible()
            && !real_app_widget(app, "barwnd_toolbar_give")->visible(),
        "clicking pop1 must not pin its submenu after the cursor leaves");

    real_app_expect_toggle(app, "barwnd_toolbar_team", "teamlist_map");
}

void test_real_app_toolbar_notification_flash_and_stop(const std::string& shdata) {
    RealAppChatFixture app(shdata);
    auto& host = *app.main_toolbar_host;
    check(host.notification_enabled("barwnd_toolbar_task")
            && host.notification_enabled("barwnd_toolbar_friend"),
        "offline default must enable task and friend notifications");
    for (const char* other : {"barwnd_toolbar_team", "barwnd_toolbar_shop",
             "barwnd_toolbar_mail", "barwnd_toolbar_clan", "barwnd_toolbar_magic"}) {
        check(!host.notification_enabled(other),
            std::string("notification must not default on without evidence: ") + other);
    }
    const dhsh::Widget* task = real_app_widget(app, "barwnd_toolbar_task");
    const dhsh::Widget* friend_btn = real_app_widget(app, "barwnd_toolbar_friend");
    check(task->image(dhsh::WidgetImageState::notify) != nullptr
            && task->image(dhsh::WidgetImageState::notify)->width == 64
            && friend_btn->image(dhsh::WidgetImageState::notify) != nullptr,
        "task and friend must load real mouseon2.tga into the notify slot");

    // 500ms phase toggle driven purely by advance(), with no mouse movement.
    check(task->notification_phase(), "notification starts on mouseon2 phase");
    check(!host.advance(250.0) && task->notification_phase(),
        "250ms must not flip the 500ms notification phase");
    check(host.advance(250.0) && !task->notification_phase()
            && !friend_btn->notification_phase(),
        "500ms tick must flip task and friend to the default phase");
    dhsh::SoftwareRenderer star_off(800, 600);
    app.render(star_off);
    check(host.advance(500.0) && task->notification_phase(),
        "1000ms tick must flip task and friend back to mouseon2");
    dhsh::SoftwareRenderer star_on(800, 600);
    app.render(star_on);
    const dhsh::LogicalRect task_bounds = task->bounds();
    bool star_diff = false;
    for (int y = task_bounds.y; y < task_bounds.y + task_bounds.height; ++y) {
        for (int x = task_bounds.x; x < task_bounds.x + task_bounds.width; ++x) {
            const std::size_t off = (static_cast<std::size_t>(y) * 800 + x) * 4;
            if (star_on.target().rgba[off] != star_off.target().rgba[off]
                || star_on.target().rgba[off + 1] != star_off.target().rgba[off + 1]) {
                star_diff = true;
            }
        }
    }
    check(star_diff, "500ms advance must repaint the yellow-star pixels inside the button rect");

    // Hover is independent: zoom/hover wins visually while phase keeps ticking.
    app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move, {638, 580}));
    check(task->render_scale() == 192, "task must zoom on hover");
    check(host.advance(500.0) && !task->notification_phase()
            && task->render_scale() == 192,
        "hover must not pause or reset the notification phase");
    app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move, {400, 300}));

    // Opening the corresponding panel stops that button's notification.
    real_app_click(app, "barwnd_toolbar_task");
    check(!host.notification_enabled("barwnd_toolbar_task")
            && !task->notification_phase() && !task->notification_enabled(),
        "opening task must stop its notification");
    real_app_click(app, "barwnd_toolbar_friend");
    check(!host.notification_enabled("barwnd_toolbar_friend"),
        "opening friend must stop its notification");
    check(!host.advance(600.0), "no active notifications should report no visual change");

    // Other buttons can opt in, and opening team stops it while toggling teamlist_map.
    host.set_notification("barwnd_toolbar_team", true);
    check(host.notification_enabled("barwnd_toolbar_team") && host.advance(500.0),
        "set_notification must enable reusable 500ms flash on other buttons");
    app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move, {638, 580}));
    const dhsh::LogicalRect team_hit = real_app_widget(app, "barwnd_toolbar_team")->hit_bounds();
    const auto team_scale = dhsh::MainToolbarHost::hover_scale_for_distance(31);
    const int team_h = static_cast<int>(dhsh::MainToolbarHost::scaled_icon_size(team_scale));
    check(team_hit.height == team_h && team_hit.y + team_hit.height == 600
            && team_hit.y < 568,
        "scaled neighbor team button must stay bottom-aligned at y=600");
    dhsh::SoftwareRenderer team_phase_a(800, 600);
    app.render(team_phase_a);
    host.advance(500.0);
    dhsh::SoftwareRenderer team_phase_b(800, 600);
    app.render(team_phase_b);
    bool team_star_diff = false;
    for (int y = team_hit.y; y < team_hit.y + team_hit.height && !team_star_diff; ++y) {
        for (int x = team_hit.x; x < team_hit.x + team_hit.width; ++x) {
            const std::size_t off = (static_cast<std::size_t>(y) * 800 + x) * 4;
            if (team_phase_a.target().rgba[off] != team_phase_b.target().rgba[off]
                || team_phase_a.target().rgba[off + 1] != team_phase_b.target().rgba[off + 1]) {
                team_star_diff = true;
                break;
            }
        }
    }
    check(team_star_diff, "scaled neighbor notification must repaint yellow-star pixels");
    app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move, {400, 300}));
    real_app_expect_toggle(app, "barwnd_toolbar_team", "teamlist_map");
    check(!host.notification_enabled("barwnd_toolbar_team"),
        "opening team preview must stop the team notification");
}

void test_real_app_minimap_rows_layout_and_func_shortcut_toggle(const std::string& shdata) {
    RealAppChatFixture app(shdata);
    struct ExpectedRow1 {
        const char* name;
        dhsh::LogicalRect bounds;
    };
    constexpr ExpectedRow1 kRow1[] = {
        {"redenvelopebtn_btn", {629, 130, 32, 32}},
        {"honeymoonbtn_open", {669, 130, 32, 24}},
        {"Btn_PetSmashEggBtn", {704, 130, 32, 24}},
        {"reparetipbar", {730, 129, 32, 32}},
        {"rankbtn_open", {760, 130, 32, 24}},
    };
    for (const ExpectedRow1& item : kRow1) {
        const dhsh::Widget* widget = real_app_widget(app, item.name);
        check(widget != nullptr && widget->visible() && widget->supported()
                && widget->bounds() == item.bounds && widget->image() != nullptr,
            std::string("minimap-bottom row 1 button mismatch: ") + item.name);
    }
    const dhsh::Widget* equip = real_app_widget(app, "reparetipbar");
    app.handle(mouse_event(dhsh::WindowEvent::Type::mouse_move, {746, 145}));
    bool found_equip_tip = false;
    for (const auto& window : app.windows) {
        const auto tip = window->hovered_tooltip();
        if (tip.has_value() && *tip == "#blue你的装备状态良好~") {
            found_equip_tip = true;
        }
    }
    check(found_equip_tip && equip != nullptr,
        "equipment durability control did not expose its native TIPS");

    constexpr const char* kRow2[] = {
        "seriesFestivalBtn", "nhwcBtn", "relationshipBtn", "battleRankingBtn",
        "clanActivityBtn", "crosssrvfbBtn", "activityBtn", "searchBtn",
    };
    for (std::size_t index = 0; index < std::size(kRow2); ++index) {
        const dhsh::Widget* widget = real_app_widget(app, kRow2[index]);
        check(widget != nullptr && widget->visible() && widget->supported()
                && widget->image() != nullptr
                && widget->bounds() == dhsh::LogicalRect{
                    473 + static_cast<int>(index) * 38, 162, 32, 24},
            std::string("funcbtn_shortcut row 2 button mismatch: ") + kRow2[index]);
    }

    const dhsh::Widget* functions = real_app_widget(app, "funcbtn_shortcut");
    check(functions != nullptr && functions->visible(),
        "funcbtn_shortcut should start expanded in the fixture");
    real_app_click(app, "bar_funcbtn_hide");
    for (const char* name : kRow2) {
        check(!real_app_widget(app, name)->visible(),
            std::string("collapsing funcbtn_shortcut left a visible button: ") + name);
    }
    check(real_app_widget(app, "bar_funcbtn_show")->visible()
            && !real_app_widget(app, "bar_funcbtn_hide")->visible(),
        "collapsing funcbtn_shortcut did not switch the arrow to bar_funcbtn_show");
    real_app_click(app, "bar_funcbtn_show");
    for (const char* name : kRow2) {
        check(real_app_widget(app, name)->visible(),
            std::string("expanding funcbtn_shortcut did not restore button: ") + name);
    }
}


void test_batch_panel_host_synthetic_instances_and_hit_rules() {
    FakeResources resources;
    dhsh::MessageBus bus;
    dhsh::ScpWindows windows;
    std::unordered_map<std::string, std::string> sources;
    std::unordered_map<std::string, int> loads;

    const std::vector<std::string> panel_paths = {
        "ui/task/task_main.scp", "ui/task/dailytask_main.scp",
        "ui/clan/clanmain.scp", "ui/friend/friend.scp",
        "ui/mail/mail_main.scp", "ui/ib/ib_main3.scp",
        "ui/magicstar/main.scp", "ui/stargod/palace.scp",
        "ui/stargod/Legend.scp", "ui/stargod/Main.scp",
        "ui/stargod/starmoon/starMoonMain.scp", "ui/xingpan/xingpan.scp",
    };

    sources["ui/task/task_main.scp"] = R"SCP(WINDOW TYPE=WIN
NAME="task_main"
RECT=20,20,150,110
TOPMOST="1"
WINDOW TYPE=BUTTON
NAME="task_close"
RECT=115,4,24,20
MESSAGE FSM_BTN_MSG 1 CODE "OnClose"
END
WINDOW TYPE=BUTTON
NAME="under_btn"
RECT=10,30,40,20
MESSAGE FSM_BTN_MSG 1 CODE "OnUnder"
END
WINDOW TYPE=WIN
NAME="trans_cover"
RECT=5,25,60,35
TRANSMSG="1"
MESSAGE FSM_MOUSE_UP 1 CODE "OnCoverWin"
END
WINDOW TYPE=BUTTON
NAME="z_low"
RECT=80,30,40,20
SETZORDER=1000
MESSAGE FSM_BTN_MSG 1 CODE "OnZLow"
END
WINDOW TYPE=BUTTON
NAME="z_high"
RECT=88,34,40,20
SETZORDER=1100
MESSAGE FSM_BTN_MSG 1 CODE "OnZHigh"
END
END
)SCP";
    sources["ui/task/dailytask_main.scp"] = R"SCP(WINDOW TYPE=WIN
NAME="task_main"
RECT=190,20,130,90
WINDOW TYPE=BUTTON
NAME="give_close"
RECT=96,4,24,20
MESSAGE FSM_BTN_MSG 1 CODE "OnClose"
END
END
)SCP";
    sources["ui/clan/clanmain.scp"] = R"SCP(WINDOW TYPE=WIN
NAME="clanmain"
RECT=340,20,130,90
WINDOW TYPE=BUTTON
NAME="clanmain_close"
RECT=96,4,24,20
MESSAGE FSM_MOUSE_UP -1 CODE "OnClose"
END
END
)SCP";
    sources["ui/friend/friend.scp"] = R"SCP(WINDOW TYPE=WIN
NAME="Friend"
RECT=500,20,170,130
HIDE="1"
TRANSMSG="1"
WINDOW TYPE=WIN
NAME="Friend_sub"
RECT=0,0,170,130
TRANSMSG="1"
WINDOW TYPE=BUTTON
NAME="Friend_sub_close"
RECT=130,4,24,20
MESSAGE FSM_BTN_MSG 1 CODE "OnClose"
END
WINDOW TYPE=WIN
NAME="frdgrp1"
RECT=0,0,170,120
MESSAGE FSM_MOUSE_UP 1 CODE "OnGrpWin"
END
WINDOW TYPE=BUTTON
NAME="local_show_btn"
RECT=10,90,40,20
MESSAGE FSM_BTN_MSG 1 MESSAGE "local_box" FSM_SHOW 1 "ctx"
END
WINDOW TYPE=WIN
NAME="local_box"
RECT=60,90,40,20
HIDE="1"
END
END
END
)SCP";
    sources["ui/mail/mail_main.scp"] = R"SCP(WINDOW TYPE=WIN
NAME="mail_main"
RECT=20,170,140,110
WINDOW TYPE=WIN
NAME="mail_main_receive"
RECT=0,0,140,110
WINDOW TYPE=BUTTON
NAME="mail_main_receive_close"
RECT=105,4,24,20
MESSAGE FSM_BTN_MSG 1 CODE "OnClose"
END
END
WINDOW TYPE=WIN
NAME="mail_main_send"
RECT=0,0,140,110
WINDOW TYPE=BUTTON
NAME="mail_main_send_close"
RECT=105,4,24,20
MESSAGE FSM_BTN_MSG 1 CODE "OnClose"
END
END
END
)SCP";
    sources["ui/ib/ib_main3.scp"] = R"SCP(WINDOW TYPE=WIN
NAME="ib_main"
RECT=180,170,160,110
TOPMOST="1"
WINDOW TYPE=BUTTON
NAME="ib_main_close"
RECT=120,4,24,20
MESSAGE FSM_BTN_MSG 1 CODE "OnClose"
END
END
)SCP";
    sources["ui/magicstar/main.scp"] = R"SCP(WINDOW TYPE=WIN
NAME="nagicstar_main"
RECT=360,170,130,110
WINDOW TYPE=BUTTON
NAME="main_close"
RECT=96,4,24,20
SETZORDER=1100
MESSAGE FSM_BTN_MSG 1 CODE "OnClose"
END
WINDOW TYPE=WIN
NAME="magicstar_bg"
RECT=0,0,130,110
END
END
)SCP";
    sources["ui/stargod/palace.scp"] = R"SCP(WINDOW TYPE=WIN
NAME="StarPalace"
RECT=20,300,140,110
PUREZORDER=TRUE
WINDOW TYPE=BUTTON
RECT=105,4,24,20
MESSAGE FSM_BTN_MSG 1 CODE "OnClose"
END
END
)SCP";
    sources["ui/stargod/Legend.scp"] = R"SCP(WINDOW TYPE=WIN
NAME="StarLegendMain"
RECT=180,300,140,110
WINDOW TYPE=BUTTON
RECT=105,4,24,20
MESSAGE FSM_BTN_MSG 1 CODE "OnClose"
END
END
)SCP";
    sources["ui/stargod/Main.scp"] = R"SCP(WINDOW TYPE=WIN
NAME="FSStarGodMain"
RECT=340,300,140,110
WINDOW TYPE=BUTTON
NAME="BtnClose"
RECT=105,4,24,20
MESSAGE FSM_BTN_MSG 1 CODE "OnClose"
END
END
)SCP";
    sources["ui/stargod/starmoon/starMoonMain.scp"] = R"SCP(WINDOW TYPE=WIN
NAME="main"
RECT=500,170,130,110
WINDOW TYPE=BUTTON
NAME="btn_close"
RECT=96,4,24,20
MESSAGE FSM_BTN_MSG 1 CODE "OnClose"
END
END
)SCP";
    sources["ui/xingpan/xingpan.scp"] = R"SCP(WINDOW TYPE=WIN
NAME="xingpan"
RECT=500,300,130,110
WINDOW TYPE=BUTTON
NAME="btn_Close"
RECT=96,4,24,20
MESSAGE FSM_BTN_MSG 1 CODE "OnClose"
END
END
)SCP";

    // Synthetic toolbar strip of the 12 toolbar buttons at y=560.
    std::string toolbar_scp = "WINDOW TYPE=WIN\nNAME=\"barwnd_toolbar\"\nRECT=0,550,800,40\n";
    const std::vector<std::pair<std::string, std::string>> openers = {
        {"barwnd_toolbar_task", "OnToolbarTask"},
        {"barwnd_toolbar_dailytask", "OnToolbarDailyTask"},
        {"barwnd_toolbar_clan", "OnToolbarClan"},
        {"barwnd_toolbar_friend", "OnToolbarFriend"},
        {"barwnd_toolbar_mail", "OnToolbarMail"},
        {"barwnd_toolbar_shop", "OnToolbarShop"},
        {"barwnd_toolbar_magic", "OnToolbarMagic"},
        {"barwnd_toolbar_starpalace", "OnToolbarStarPalace"},
        {"barwnd_toolbar_starlegend", "OnToolbarStarLegend"},
        {"barwnd_toolbar_stargod", "OnToolbarStarGod"},
        {"barwnd_toolbar_starmoon", "OnToolbarStarMoon"},
        {"barwnd_toolbar_xingpan", "OnToolbarXingPan"},
    };
    for (std::size_t i = 0; i < openers.size(); ++i) {
        toolbar_scp += "WINDOW TYPE=BUTTON\nNAME=\"" + openers[i].first
            + "\"\nRECT=" + std::to_string(4 + static_cast<int>(i) * 34)
            + ",4,28,24\nMESSAGE FSM_BTN_MSG 1 CODE \"" + openers[i].second + "\"\nEND\n";
    }
    toolbar_scp += "END\n";
    windows.push_back(std::make_unique<dhsh::ScpWindow>(
        dhsh::ScpParser::parse(bytes(toolbar_scp), "synthetic_toolbar.scp"),
        resources, bus));
    dhsh::ScpWindow* toolbar_win = windows.front().get();

    int under_count = 0, cover_count = 0, zlow_count = 0, zhigh_count = 0, grp_count = 0;
    bus.subscribe("under_btn", "FSM_BTN_MSG", [&](const dhsh::UiMessage&) { ++under_count; });
    bus.subscribe("trans_cover", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) { ++cover_count; });
    bus.subscribe("z_low", "FSM_BTN_MSG", [&](const dhsh::UiMessage&) { ++zlow_count; });
    bus.subscribe("z_high", "FSM_BTN_MSG", [&](const dhsh::UiMessage&) { ++zhigh_count; });
    bus.subscribe("frdgrp1", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) { ++grp_count; });
    int local_show_bus_count = 0;
    bus.subscribe("local_box", "FSM_SHOW", [&](const dhsh::UiMessage&) { ++local_show_bus_count; });

    const auto click_pt = [&](dhsh::LogicalPoint pt) {
        dhsh::handle_scp_event(windows, mouse_event(dhsh::WindowEvent::Type::mouse_move, pt));
        dhsh::handle_scp_event(windows, mouse_event(dhsh::WindowEvent::Type::left_button_down, pt));
        dhsh::handle_scp_event(windows, mouse_event(dhsh::WindowEvent::Type::left_button_up, pt));
    };
    const auto click_widget = [&](dhsh::ScpWindow& owner, std::string_view name) {
        dhsh::Widget* w = owner.find_widget(name);
        check(w != nullptr, "synthetic widget missing: " + std::string(name));
        const auto r = w->hit_bounds();
        click_pt({r.x + r.width / 2, r.y + r.height / 2});
    };

    const std::size_t initial_windows = windows.size();
    {
        dhsh::MainPanelHost host(windows, bus, resources,
            [&](std::string_view path) {
                const std::string key(path);
                ++loads[key];
                const auto it = sources.find(key);
                check(it != sources.end(), "unexpected loader path: " + key);
                return std::make_unique<dhsh::ScpWindow>(
                    dhsh::ScpParser::parse(bytes(it->second), key), resources, bus);
            });

        check(windows.size() == initial_windows, "MainPanelHost preloaded batch panels at startup");

        // Open task only: dailytask must not be loaded or touched.
        click_widget(*toolbar_win, "barwnd_toolbar_task");
        const std::string task_src = "ui/task/task_main.scp";
        const std::string daily_src = "ui/task/dailytask_main.scp";
        dhsh::ScpWindow* task_win = host.batch_panel_window(task_src);
        dhsh::Widget* task_root_ptr = task_win != nullptr ? task_win->widget_at(0) : nullptr;
        check(task_win != nullptr && host.batch_panel_visible(task_src)
                && task_win->widgets().front().name() == "task_main",
            "task toolbar open failed");
        check(host.batch_panel_window(daily_src) == nullptr && loads[daily_src] == 0,
            "opening task also loaded dailytask");

        // TRANSMSG=1 covering WIN and root TOPMOST do not block inner buttons.
        click_widget(*task_win, "under_btn");
        check(under_count == 1 && cover_count == 0,
            "TRANSMSG WIN intercepted click from underlying sibling button");
        // SETZORDER priority beats sibling order.
        {
            const auto r_lo = task_win->find_widget("z_low")->hit_bounds();
            const auto r_hi = task_win->find_widget("z_high")->hit_bounds();
            const int lx = std::max(r_lo.x, r_hi.x), ly = std::max(r_lo.y, r_hi.y);
            const int rx = std::min(r_lo.x + r_lo.width, r_hi.x + r_hi.width);
            const int by = std::min(r_lo.y + r_lo.height, r_hi.y + r_hi.height);
            click_pt({lx + (rx - lx) / 2, ly + (by - ly) / 2});
        }
        check(zhigh_count == 1 && zlow_count == 0,
            "SETZORDER=1100 button did not beat SETZORDER=1000 overlapping sibling");

        // Open dailytask: root NAME is also "task_main" but instance differs.
        click_widget(*toolbar_win, "barwnd_toolbar_dailytask");
        dhsh::ScpWindow* daily_win = host.batch_panel_window(daily_src);
        check(daily_win != nullptr && daily_win != task_win
                && host.batch_panel_visible(daily_src)
                && daily_win->widgets().front().name() == "task_main"
                && task_win->widgets().front().name() == "task_main",
            "dailytask did not create an independent same-name root instance");

        // Close task via its own internal close button: dailytask stays open.
        click_widget(*task_win, "task_close");
        check(!host.batch_panel_visible(task_src) && !task_win->root_visible()
                && host.batch_panel_visible(daily_src),
            "task internal close also closed dailytask with same root NAME");

        // Close dailytask via give_close, then reopen task repeatedly.
        click_widget(*daily_win, "give_close");
        check(!host.batch_panel_visible(daily_src), "give_close did not close dailytask");
        const std::size_t windows_after_both_loaded = windows.size();
        for (int round = 0; round < 3; ++round) {
            click_widget(*toolbar_win, "barwnd_toolbar_task");
            check(host.batch_panel_visible(task_src) == (round % 2 == 0),
                "task toolbar toggle alternation failed");
        }
        check(host.batch_panel_window(task_src) == task_win
                && task_win->widget_at(0) == task_root_ptr
                && loads[task_src] == 1 && host.batch_panel_load_count(task_src) == 1
                && windows.size() == windows_after_both_loaded,
            "repeated task open created duplicate instances or reloaded SCP");

        // Remaining 10 panels: toolbar open -> initial visibility -> close button close.
        const std::vector<std::pair<std::string, std::string>> remaining = {
            {openers[2].first, "ui/clan/clanmain.scp"},
            {openers[3].first, "ui/friend/friend.scp"},
            {openers[4].first, "ui/mail/mail_main.scp"},
            {openers[5].first, "ui/ib/ib_main3.scp"},
            {openers[6].first, "ui/magicstar/main.scp"},
            {openers[7].first, "ui/stargod/palace.scp"},
            {openers[8].first, "ui/stargod/Legend.scp"},
            {openers[9].first, "ui/stargod/Main.scp"},
            {openers[10].first, "ui/stargod/starmoon/starMoonMain.scp"},
            {openers[11].first, "ui/xingpan/xingpan.scp"},
        };
        for (const auto& [opener_name, source] : remaining) {
            click_widget(*toolbar_win, opener_name);
            check(host.batch_panel_visible(source),
                "synthetic batch panel failed to open: " + source);
            dhsh::ScpWindow* win = host.batch_panel_window(source);
            dhsh::SoftwareRenderer renderer(800, 600);
            win->render(renderer);
            if (source == "ui/mail/mail_main.scp") {
                check(win->find_widget("mail_main_receive")->visible()
                        && !win->find_widget("mail_main_send")->visible(),
                    "mail initial page visibility did not hide mail_main_send");
            }
            const auto close_rects = host.batch_close_rects(source);
            check(!close_rects.empty(), "no close rect for " + source);
            const auto r = close_rects.front();
            click_pt({r.x + r.width / 2, r.y + r.height / 2});
            check(!host.batch_panel_visible(source),
                "internal close click did not close panel: " + source);
            if (source == "ui/stargod/palace.scp" || source == "ui/stargod/Legend.scp") {
                bool found_unnamed_close = false;
                for (const auto& w : win->widgets()) {
                    if (w.name().rfind("<unnamed:", 0) == 0 && !w.name().empty()
                        && w.name()[0] == '<' && w.type() == dhsh::WidgetType::button) {
                        found_unnamed_close = true;
                    }
                }
                check(found_unnamed_close, "expected unnamed close button in " + source);
            }
            if (source == "ui/friend/friend.scp") {
                // Reopen friend and exercise native local FSM_SHOW without closing root.
                click_widget(*toolbar_win, "barwnd_toolbar_friend");
                check(host.batch_panel_visible(source), "friend reopen for local FSM_SHOW failed");
                click_widget(*win, "local_show_btn");
                check(win->find_widget("local_box")->visible() && host.batch_panel_visible(source)
                        && local_show_bus_count == 0,
                    "native local FSM_SHOW leaked to bus or closed root window");
                click_widget(*win, "Friend_sub_close");
                check(!host.batch_panel_visible(source), "friend re-close failed");
            }
        }
        check(grp_count == 0, "covered group container consumed close click unexpectedly");
    }
    // Destructor unsubscribed all tokens; dispatching after host death must not touch it.
    check(bus.diagnostics().empty(), "batch synthetic test left bus diagnostics");
}

struct BatchRealTarget {
    const char* source;
    const char* main_toolbar;
    const char* child_toolbar;
    const char* close_name;
    const char* root_name;
};

void test_real_app_batch1_toolbar_popups_open_render_close_reopen(const std::string& shdata) {
    RealAppChatFixture app(shdata);
    dhsh::ScpWindow* toolbar = nullptr;
    for (const auto& w : app.windows) {
        if (!w->widgets().empty() && w->widgets().front().name() == "barwnd_toolbar"
            && w->find_widget("barwnd_toolbar_task") != nullptr) {
            toolbar = w.get();
        }
    }
    check(toolbar != nullptr && app.main_panel_host.has_value(),
        "batch1 real test missing toolbar or MainPanelHost");

    const std::vector<BatchRealTarget> targets = {
        {"ui/task/task_main.scp", "barwnd_toolbar_task", nullptr, "task_close", "task_main"},
        {"ui/task/dailytask_main.scp", "barwnd_toolbar_task", "barwnd_toolbar_dailytask", "give_close", "task_main"},
        {"ui/clan/clanmain.scp", "barwnd_toolbar_clan", nullptr, "clanmain_close", "clanmain"},
        {"ui/friend/friend.scp", "barwnd_toolbar_friend", nullptr, "Friend_sub_close", "Friend"},
        {"ui/mail/mail_main.scp", "barwnd_toolbar_mail", nullptr, "mail_main_receive_close", "mail_main"},
        {"ui/ib/ib_main3.scp", "barwnd_toolbar_shop", nullptr, "ib_main_close", "ib_main"},
        {"ui/magicstar/main.scp", "barwnd_toolbar_magic", nullptr, "main_close", "nagicstar_main"},
        {"ui/stargod/palace.scp", "barwnd_toolbar_starpalace", nullptr, "", "StarPalace"},
        {"ui/stargod/Legend.scp", "barwnd_toolbar_starpalace", "barwnd_toolbar_starlegend", "", "StarLegendMain"},
        {"ui/stargod/Main.scp", "barwnd_toolbar_starpalace", "barwnd_toolbar_stargod", "BtnClose", "FSStarGodMain"},
        {"ui/stargod/starmoon/starMoonMain.scp", "barwnd_toolbar_starpalace", "barwnd_toolbar_starmoon", "btn_close", "main"},
        {"ui/xingpan/xingpan.scp", "barwnd_toolbar_starpalace", "barwnd_toolbar_xingpan", "btn_Close", "xingpan"},
    };

    using Type = dhsh::WindowEvent::Type;
    const auto click_point = [&](dhsh::LogicalPoint p) {
        app.handle(mouse_event(Type::left_button_down, p));
        app.handle(mouse_event(Type::left_button_up, p));
    };
    const auto reset_hover = [&]() {
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
    };
    const auto toolbar_real_point = [&](const BatchRealTarget& t) -> dhsh::LogicalPoint {
        reset_hover();
        dhsh::Widget* main_w = toolbar->find_widget(t.main_toolbar);
        check(main_w != nullptr, "main toolbar button missing");
        dhsh::LogicalRect mb = main_w->hit_bounds();
        app.handle(mouse_event(Type::mouse_move, {mb.x + mb.width / 2, mb.y + mb.height / 2}));
        if (t.child_toolbar != nullptr) {
            dhsh::Widget* child = toolbar->find_widget(t.child_toolbar);
            check(child != nullptr && child->visible(),
                std::string("submenu button not visible after hover: ") + t.child_toolbar);
            dhsh::LogicalRect cb = child->hit_bounds();
            dhsh::LogicalPoint cp{cb.x + cb.width / 2, cb.y + cb.height / 2};
            app.handle(mouse_event(Type::mouse_move, cp));
            check(child->visible(), "submenu button hid before click");
            cb = child->hit_bounds();
            return {cb.x + cb.width / 2, cb.y + cb.height / 2};
        }
        mb = main_w->hit_bounds();
        return {mb.x + mb.width / 2, mb.y + mb.height / 2};
    };
    const auto click_toolbar_real = [&](const BatchRealTarget& t) {
        const dhsh::LogicalPoint cp = toolbar_real_point(t);
        click_point(cp);
        reset_hover();
    };
    const auto render_all = [&]() {
        dhsh::SoftwareRenderer renderer(800, 600);
        app.render(renderer);
        return renderer.target();
    };
    const auto pixel_diff_count = [](const dhsh::Image& a, const dhsh::Image& b) {
        std::size_t diff = 0;
        for (std::size_t i = 0; i < a.rgba.size(); i += 4) {
            if (a.rgba[i] != b.rgba[i] || a.rgba[i + 1] != b.rgba[i + 1]
                || a.rgba[i + 2] != b.rgba[i + 2]) ++diff;
        }
        return diff;
    };
    const auto find_close_widget = [](dhsh::ScpWindow& win,
        const dhsh::MainPanelHost& host, const BatchRealTarget& t) -> const dhsh::Widget* {
        if (t.close_name != nullptr && t.close_name[0] != '\0') {
            return win.find_widget(t.close_name);
        }
        const auto decls = win.message_declarations();
        for (const auto& d : decls) {
            if (d.code == "OnClose" && d.type == "FSM_BTN_MSG"
                && d.local_action == dhsh::UiLocalAction::none && d.source_widget != nullptr
                && d.control.rfind("<unnamed:", 0) == 0) {
                return d.source_widget;
            }
        }
        (void)host;
        return nullptr;
    };

    for (const BatchRealTarget& t : targets) {
        reset_hover();
        const dhsh::Image base_frame = render_all();
        const std::size_t windows_before = app.windows.size();

        click_toolbar_real(t);
        auto& host = *app.main_panel_host;
        check(host.batch_panel_visible(t.source),
            std::string("real toolbar open failed: ") + t.source);
        dhsh::ScpWindow* win = host.batch_panel_window(t.source);
        dhsh::Widget* first_root_widget = win != nullptr ? win->widget_at(0) : nullptr;
        check(win != nullptr && win->diagnostics().empty()
                && win->widgets().front().name() == t.root_name && win->root_visible(),
            std::string("opened window root/diagnostics mismatch: ") + t.source);
        const dhsh::Image open_frame = render_all();
        const std::size_t diff_px = pixel_diff_count(base_frame, open_frame);
        check(diff_px > 200, std::string("open render did not change visible pixels: ") + t.source);

        if (std::string(t.source) == "ui/mail/mail_main.scp") {
            check(win->find_widget("mail_main_receive")->visible()
                    && !win->find_widget("mail_main_send")->visible(),
                "real mail open did not normalize initial receive/send visibility");
        }

        const dhsh::Widget* close_widget = find_close_widget(*win, host, t);
        check(close_widget != nullptr && close_widget->visible(),
            std::string("close widget missing/hidden: ") + t.source);
        if (t.close_name == nullptr || t.close_name[0] == '\0') {
            check(close_widget->name().rfind("<unnamed:", 0) == 0,
                "palace/Legend close button should be unnamed");
        }
        const auto cr = close_widget->hit_bounds();
        click_point({cr.x + cr.width / 2, cr.y + cr.height / 2});
        check(!host.batch_panel_visible(t.source) && !win->root_visible(),
            std::string("real internal close click failed: ") + t.source);

        // Reopen via toolbar: same instance, same root widget, no extra load/window.
        click_toolbar_real(t);
        check(host.batch_panel_window(t.source) == win
                && win->widget_at(0) == first_root_widget
                && host.batch_panel_visible(t.source)
                && host.batch_panel_load_count(t.source) == 1
                && app.load_counts[t.source] == 1
                && app.windows.size() == windows_before + 1,
            std::string("reopen recreated instance or reloaded: ") + t.source);
        const dhsh::Image reopen_frame = render_all();
        check(reopen_frame.rgba == open_frame.rgba,
            std::string("reopen frame differs from first open frame: ") + t.source);

        // Popups stack above toolbar/HUD and newly opened/reopened popups are
        // last in app.windows (painted last, hit-tested first).
        const auto pos_of = [&](const dhsh::ScpWindow* target) {
            return static_cast<long>(std::find_if(app.windows.begin(), app.windows.end(),
                [&](const std::unique_ptr<dhsh::ScpWindow>& w) { return w.get() == target; })
                - app.windows.begin());
        };
        check(pos_of(win) > pos_of(toolbar),
            std::string("reopened popup is not above toolbar in app.windows: ") + t.source);
        const dhsh::LogicalPoint tp = toolbar_real_point(t);
        if (win->widget_at(0)->bounds().contains(tp)) {
            // Covered toolbar point must hit the top popup rather than click
            // through to the toolbar button underneath.
            click_point(tp);
            reset_hover();
            check(host.batch_panel_visible(t.source),
                std::string("covered toolbar click passed through popup: ") + t.source);
            const auto cr2 = close_widget->hit_bounds();
            click_point({cr2.x + cr2.width / 2, cr2.y + cr2.height / 2});
            check(!host.batch_panel_visible(t.source) && !win->root_visible(),
                std::string("internal close failed after overlap click: ") + t.source);
        } else {
            reset_hover();
            click_toolbar_real(t);
            check(!host.batch_panel_visible(t.source) && !win->root_visible(),
                std::string("toolbar toggle close failed after reopen: ") + t.source);
        }
        check(app.windows.size() == windows_before + 1,
            std::string("window count grew across close cycle: ") + t.source);
        std::cout << "REAL_BATCH1 " << t.source << " root=" << t.root_name
                  << " open_close_reopen=OK diff_px=" << diff_px
                  << " instance=" << static_cast<const void*>(win) << '\n';
    }

    // Cross-wiring check: both task and dailytask roots named "task_main" open together.
    auto& host = *app.main_panel_host;
    const BatchRealTarget task_t = targets[0];
    const BatchRealTarget daily_t = targets[1];
    click_toolbar_real(task_t);
    click_toolbar_real(daily_t);
    dhsh::ScpWindow* task_win = host.batch_panel_window(task_t.source);
    dhsh::ScpWindow* daily_win = host.batch_panel_window(daily_t.source);
    check(task_win != nullptr && daily_win != nullptr && task_win != daily_win
            && task_win->widgets().front().name() == daily_win->widgets().front().name()
            && task_win->root_visible() && daily_win->root_visible(),
        "same-name task/dailytask roots were not independently visible");
    // Newer popup (dailytask, opened after task) stacks above older task popup.
    const auto pos_in_app = [&](const dhsh::ScpWindow* target) {
        return std::find_if(app.windows.begin(), app.windows.end(),
            [&](const std::unique_ptr<dhsh::ScpWindow>& w) { return w.get() == target; })
            - app.windows.begin();
    };
    check(pos_in_app(daily_win) > pos_in_app(task_win)
            && pos_in_app(task_win) > pos_in_app(toolbar),
        "newer popup did not stack above older popup and toolbar");
    dhsh::Widget* task_close = task_win->find_widget("task_close");
    const auto tcr = task_close->hit_bounds();
    // Deliver directly to task_win to verify per-instance close isolation by
    // root NAME without depending on whether dailytask covers task_close point.
    const dhsh::LogicalPoint tclose_pt{tcr.x + tcr.width / 2, tcr.y + tcr.height / 2};
    task_win->handle_event(mouse_event(Type::left_button_down, tclose_pt));
    task_win->handle_event(mouse_event(Type::left_button_up, tclose_pt));
    check(!task_win->root_visible() && daily_win->root_visible(),
        "closing task root hid dailytask root with same NAME");
    const auto dcr = host.batch_close_rects(daily_t.source).front();
    click_point({dcr.x + dcr.width / 2, dcr.y + dcr.height / 2});
    check(!daily_win->root_visible(), "closing dailytask after task close failed");

    // Native local FSM_SHOW inside real palace toggles filter window locally.
    const BatchRealTarget palace_t = targets[7];
    click_toolbar_real(palace_t);
    dhsh::ScpWindow* palace = host.batch_panel_window(palace_t.source);
    check(palace != nullptr && palace->root_visible(), "palace reopen failed");
    const dhsh::Widget* filter_toggle_src = nullptr;
    for (const auto& d : palace->message_declarations()) {
        if (d.local_action == dhsh::UiLocalAction::toggle && d.code == "win_filter_range"
            && d.source_widget != nullptr) {
            filter_toggle_src = d.source_widget;
            break;
        }
    }
    dhsh::Widget* filter_win = palace->find_widget("win_filter_range");
    check(filter_toggle_src != nullptr && filter_win != nullptr && !filter_win->visible(),
        "palace filter toggle source/target missing or already visible");
    const auto fr = filter_toggle_src->hit_bounds();
    bool toggled = false;
    for (int dy = 2; dy < fr.height - 1 && !toggled; dy += 5) {
        for (int dx = 2; dx < fr.width - 1 && !toggled; dx += 5) {
            click_point({fr.x + dx, fr.y + dy});
            if (filter_win->visible()) toggled = true;
        }
    }
    check(toggled && palace->root_visible(),
        "palace local PARSEARCHMESSAGE FSM_SWITCHSHOW did not toggle filter locally");
    const auto pcr = host.batch_close_rects(palace_t.source).front();
    click_point({pcr.x + pcr.width / 2, pcr.y + pcr.height / 2});
    check(!palace->root_visible(), "palace close after local FSM_SHOW failed");
}



void save_bmp_evidence(const std::string& path, const dhsh::Image& image) {
    const int w = static_cast<int>(image.width);
    const int h = static_cast<int>(image.height);
    const int row_size = w * 4;
    const int pixel_bytes = row_size * h;
    const int file_size = 14 + 40 + pixel_bytes;
    std::vector<unsigned char> buf(static_cast<std::size_t>(file_size), 0);
    auto put16 = [&](int off, int v) {
        buf[off] = static_cast<unsigned char>(v & 0xff);
        buf[off + 1] = static_cast<unsigned char>((v >> 8) & 0xff);
    };
    auto put32 = [&](int off, int v) {
        for (int i = 0; i < 4; ++i) {
            buf[off + i] = static_cast<unsigned char>((v >> (i * 8)) & 0xff);
        }
    };
    buf[0] = 'B'; buf[1] = 'M';
    put32(2, file_size); put32(10, 54); put32(14, 40);
    put32(18, w); put32(22, h); put16(26, 1); put16(28, 32);
    put32(34, pixel_bytes);
    for (int y = 0; y < h; ++y) {
        const int dst = 54 + (h - 1 - y) * row_size;
        for (int x = 0; x < w; ++x) {
            const std::size_t s = (static_cast<std::size_t>(y) * w + x) * 4;
            const int d = dst + x * 4;
            buf[d] = static_cast<unsigned char>(image.rgba[s + 2]);
            buf[d + 1] = static_cast<unsigned char>(image.rgba[s + 1]);
            buf[d + 2] = static_cast<unsigned char>(image.rgba[s]);
            buf[d + 3] = 255;
        }
    }
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out.write(reinterpret_cast<const char*>(buf.data()),
        static_cast<std::streamsize>(buf.size()));
}

dhsh::Image pair_vertical(const dhsh::Image& a, const dhsh::Image& b) {
    dhsh::SoftwareRenderer canvas(static_cast<int>(std::max(a.width, b.width)),
        static_cast<int>(a.height + b.height) + 6);
    canvas.draw(a, 0, 0);
    canvas.draw(b, 0, static_cast<int>(a.height) + 6);
    return canvas.target();
}

std::size_t diff_pixels_in(const dhsh::Image& a, const dhsh::Image& b, dhsh::LogicalRect clip) {
    std::size_t count = 0;
    for (int y = std::max(0, clip.y); y < std::min<int>(clip.y + clip.height, static_cast<int>(a.height)); ++y) {
        for (int x = std::max(0, clip.x); x < std::min<int>(clip.x + clip.width, static_cast<int>(a.width)); ++x) {
            const std::size_t o = (static_cast<std::size_t>(y) * a.width + x) * 4;
            if (a.rgba[o] != b.rgba[o] || a.rgba[o + 1] != b.rgba[o + 1]
                || a.rgba[o + 2] != b.rgba[o + 2]) {
                ++count;
            }
        }
    }
    return count;
}

void test_candrag_subtree_window_drag() {
    MapResources resources;
    resources.add("ui/drag/bg.tga", solid_tga_bytes(240, 180, 40, 60, 120));
    resources.add("ui/drag/inner.tga", solid_tga_bytes(120, 80, 60, 90, 140));
    resources.add("ui/drag/nested.tga", solid_tga_bytes(70, 70, 120, 80, 40));
    resources.add("ui/drag/sel.tga", solid_tga_bytes(20, 20, 240, 240, 40));
    resources.add("ui/dragbtn/default.tga", solid_tga_bytes(16, 16, 200, 30, 30));
    resources.add("ui/dragbtn/mouseon.tga", solid_tga_bytes(16, 16, 30, 200, 30));
    resources.add("ui/dragbtn/disable.tga", solid_tga_bytes(16, 16, 90, 90, 90));
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="drag_root"
 RECT=20,20,240,180
 BMP="ui/drag/bg.tga"
 CANDRAG="1"
 MESSAGE FSM_MOUSE_UP 1 CODE "OnRootUp"
 MESSAGE FSM_MOUSE_DOWN 1 CODE "OnRootDown"
 WINDOW TYPE=WIN
  NAME="inner_box"
  RECT=20,40,120,80
  BMP="ui/drag/inner.tga"
  WINDOW TYPE=BUTTON
   NAME="child_btn"
   RECT=10,10,48,24
   BMPPATH="ui/dragbtn"
   MESSAGE FSM_BTN_MSG 1 CODE "OnChildBtn"
  END
 END
 WINDOW TYPE=WIN
  NAME="nested_drag"
  RECT=150,40,70,70
  BMP="ui/drag/nested.tga"
  CANDRAG="1"
 END
 WINDOW TYPE=IMGLIST
  NAME="drag_grid"
  RECT=20,135,64,32
  CLIENTRECT=0,0,64,32
  PICRECT=0,0,20,20
  SELRECT=0,0,20,20
  SELBMP="ui/drag/sel.tga"
 END
END
)SCP";
    dhsh::MessageBus bus;
    int root_up = 0, root_down = 0, child_click = 0;
    bus.subscribe("drag_root", "FSM_MOUSE_UP", [&](const dhsh::UiMessage&) { ++root_up; });
    bus.subscribe("drag_root", "FSM_MOUSE_DOWN", [&](const dhsh::UiMessage&) { ++root_down; });
    bus.subscribe("child_btn", "FSM_BTN_MSG", [&](const dhsh::UiMessage&) { ++child_click; });
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "drag_test.scp"),
        resources, bus);
    using Type = dhsh::WindowEvent::Type;
    const auto center_of = [](const dhsh::Widget* w) {
        const auto b = w->bounds();
        return dhsh::LogicalPoint{b.x + b.width / 2, b.y + b.height / 2};
    };
    auto* root = window.find_widget("drag_root");
    auto* inner = window.find_widget("inner_box");
    auto* btn = window.find_widget("child_btn");
    auto* nested = window.find_widget("nested_drag");
    auto* grid = window.find_widget("drag_grid");
    check(root && inner && btn && nested && grid, "drag fixture widgets missing");

    const dhsh::LogicalRect r0 = root->bounds(), i0 = inner->bounds();
    const dhsh::LogicalRect b0 = btn->bounds(), n0 = nested->bounds(), g0 = grid->bounds();
    // Press on inner non-CANDRAG WIN background (away from button/grid): bubbles
    // up to outer CANDRAG root.
    const dhsh::LogicalPoint start{130, 125};
    check(window.handle_event(mouse_event(Type::left_button_down, start)),
        "CANDRAG background press should be consumed");
    check(window.window_dragging(), "CANDRAG drag did not latch on inner background");
    window.handle_event(mouse_event(Type::mouse_move, {150, 135}));
    window.handle_event(mouse_event(Type::mouse_move, {520, 440}));
    check(window.window_dragging(), "drag stopped when cursor left window");
    const auto translated = [](dhsh::LogicalRect r, int dx, int dy) {
        return dhsh::LogicalRect{r.x + dx, r.y + dy, r.width, r.height};
    };
    check(root->bounds() == translated(r0, 390, 315)
            && inner->bounds() == translated(i0, 390, 315)
            && btn->bounds() == translated(b0, 390, 315)
            && nested->bounds() == translated(n0, 390, 315)
            && grid->bounds() == translated(g0, 390, 315),
        "subtree widgets did not translate uniformly by root drag delta");
    check(window.handle_event(mouse_event(Type::left_button_up, {520, 440}))
            && !window.window_dragging(), "drag release did not end CANDRAG cleanly");
    check(root_up == 0 && root_down == 0,
        "CANDRAG drag leaked root FSM_MOUSE_UP/DOWN click messages");

    // Child button consumes press and never starts window drag.
    const dhsh::LogicalPoint bp{center_of(btn)};
    window.handle_event(mouse_event(Type::left_button_down, bp));
    check(!window.window_dragging(), "child button press started window drag");
    window.handle_event(mouse_event(Type::left_button_up, bp));
    check(child_click == 1, "child button click lost inside CANDRAG parent");

    // Nested CANDRAG window is nearest ancestor: drags itself, not outer root.
    const dhsh::LogicalRect r_before_nested = root->bounds();
    const dhsh::LogicalRect n_before_nested = nested->bounds();
    const dhsh::LogicalPoint np{center_of(nested)};
    window.handle_event(mouse_event(Type::left_button_down, np));
    check(window.window_dragging(), "nested CANDRAG press did not start drag");
    window.handle_event(mouse_event(Type::mouse_move, {np.x + 11, np.y - 7}));
    window.handle_event(mouse_event(Type::left_button_up, {np.x + 11, np.y - 7}));
    check(!window.window_dragging()
            && nested->bounds() == translated(n_before_nested, 11, -7)
            && root->bounds() == r_before_nested,
        "nested CANDRAG dragged wrong window subtree");

    // Right button does not drag.
    const dhsh::LogicalPoint root_bg2{root->bounds().x + 150, root->bounds().y + 25};
    window.handle_event(mouse_event(Type::right_button_down, root_bg2));
    check(!window.window_dragging(), "right button started CANDRAG drag");
    window.handle_event(mouse_event(Type::right_button_up, root_bg2));

    // input_cancelled stops drag and further moves do not translate.
    window.handle_event(mouse_event(Type::left_button_down, root_bg2));
    check(window.window_dragging(), "second background press did not start drag");
    { dhsh::WindowEvent cancel; cancel.type = Type::input_cancelled; window.handle_event(cancel); }
    check(!window.window_dragging(), "input_cancelled did not clear drag state");
    const dhsh::LogicalRect r_cancel = root->bounds();
    window.handle_event(mouse_event(Type::mouse_move, {260, 300}));
    check(root->bounds() == r_cancel, "move after cancel still translated window");

    // IMGLIST press/drag is not hijacked by parent CANDRAG.
    const dhsh::LogicalPoint gp{center_of(grid)};
    const dhsh::LogicalRect r_before_grid = root->bounds();
    window.handle_event(mouse_event(Type::left_button_down, gp));
    check(!window.window_dragging(), "IMGLIST press started CANDRAG window drag");
    window.handle_event(mouse_event(Type::mouse_move, {gp.x + 24, gp.y + 18}));
    window.handle_event(mouse_event(Type::left_button_up, {gp.x + 24, gp.y + 18}));
    check(root->bounds() == r_before_grid, "IMGLIST drag moved CANDRAG root window");
}

void test_local_radio_group_styles_and_scoping() {
    MapResources resources;
    add_four_state_skin(resources, "ui/r4", false);
    resources.add("ui/r2/default.tga", solid_tga_bytes(8, 8, 200, 30, 30));
    resources.add("ui/r2/mouseon.tga", solid_tga_bytes(8, 8, 30, 60, 220));
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="RGRoot"
 RECT=0,0,220,140
 WINDOW TYPE=WIN
  NAME="grpA"
  RECT=0,0,110,60
  WINDOW TYPE=BUTTON
   NAME="b0"
   RECT=10,10,20,20
   BMPPATH="ui/r4"
   MESSAGE FSM_BTN_MSG 1 CODE "OnShared"
  END
  WINDOW TYPE=BUTTON
   NAME="b1"
   RECT=40,10,20,20
   BMPPATH="ui/r4"
   MESSAGE FSM_BTN_MSG 1 CODE "OnShared"
  END
  WINDOW TYPE=BUTTON
   NAME="b2_other_code"
   RECT=70,10,20,20
   BMPPATH="ui/r4"
   MESSAGE FSM_BTN_MSG 1 CODE "OnOther"
  END
  WINDOW TYPE=CHECKBOX
   NAME="cb_same_code"
   RECT=10,35,16,16
   BMPPATH="ui/r4"
   MESSAGE FSM_BTN_MSG 1 CODE "OnShared"
  END
 END
 WINDOW TYPE=BUTTON
  NAME="root_same_code"
  RECT=130,10,20,20
  BMPPATH="ui/r4"
  MESSAGE FSM_BTN_MSG 1 CODE "OnShared"
 END
 WINDOW TYPE=BUTTON
  NAME="h0"
  RECT=10,80,20,20
  BMPPATH="ui/r2"
 END
 WINDOW TYPE=BUTTON
  NAME="h1"
  RECT=40,80,20,20
  BMPPATH="ui/r2"
 END
 WINDOW TYPE=BUTTON
  NAME="k0"
  RECT=80,80,20,20
  BMPPATH="ui/r2"
 END
 WINDOW TYPE=BUTTON
  NAME="k1"
  RECT=110,80,20,20
  BMPPATH="ui/r2"
 END
END
)SCP";
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "lradio.scp"),
        resources, bus);
    using Style = dhsh::LocalRadioGroup::Style;
    using Type = dhsh::WindowEvent::Type;
    const auto center_of = [](const dhsh::Widget* w) {
        const auto b = w->hit_bounds();
        return dhsh::LogicalPoint{b.x + b.width / 2, b.y + b.height / 2};
    };
    const auto skin_pt = [](const dhsh::Widget* w) {
        const auto b = w->bounds();
        return dhsh::LogicalPoint{b.x + 3, b.y + 3};
    };
    const auto is_color = [](dhsh::SoftwareRenderer& r, dhsh::LogicalPoint p,
                             std::array<unsigned, 3> c) {
        const auto px = render_pixel(r, p.x, p.y);
        for (int i = 0; i < 3; ++i) {
            if (px[i] + 6 < c[i] || c[i] + 6 < px[i]) return false;
        }
        return true;
    };

    auto* g = window.add_local_radio_group_by_code("grpA", "OnShared", 1);
    check(g != nullptr && g->size() == 2 && g->member(0) == window.find_widget("b0")
            && g->member(1) == window.find_widget("b1")
            && g->style() == Style::DisableSelected
            && g->selected_index() == 1,
        "by_code group did not scope to direct WINDOW buttons with matching code");
    auto* b0 = window.find_widget("b0");
    auto* b1 = window.find_widget("b1");
    check(b1->checked() && !b1->enabled() && !b0->checked() && b0->enabled()
            && window.find_widget("root_same_code")->enabled()
            && window.find_widget("b2_other_code")->enabled(),
        "DisableSelected default selection visual/enable state wrong or leaked members");

    dhsh::SoftwareRenderer r1(220, 140);
    window.render(r1);
    check(is_color(r1, skin_pt(b1), {90, 90, 90})
            && is_color(r1, skin_pt(b0), {200, 30, 30}),
        "DisableSelected did not render disabled highlight slot on selected member");

    window.handle_event(mouse_event(Type::left_button_down, center_of(b0)));
    window.handle_event(mouse_event(Type::left_button_up, center_of(b0)));
    check(g->selected_index() == 0 && b0->checked() && !b0->enabled() && b1->enabled(),
        "clicking other member did not switch DisableSelected group");
    dhsh::SoftwareRenderer r2(220, 140);
    window.render(r2);
    check(is_color(r2, skin_pt(b0), {90, 90, 90}), "DisableSelected re-render not updated");

    // Auto style falls back to HoverImage for 2-skin buttons without disable skin.
    auto* hover_grp = window.add_local_radio_group(
        {window.find_widget("h0"), window.find_widget("h1")}, 0, Style::Auto, true, true);
    check(hover_grp != nullptr && hover_grp->style() == Style::HoverImage,
        "2-skin group should Auto-resolve to HoverImage");
    auto* h0 = window.find_widget("h0");
    auto* h1 = window.find_widget("h1");
    check(h0->selected_visual() && h0->checked() && h0->enabled(), "HoverImage default state wrong");
    dhsh::SoftwareRenderer r3(220, 140);
    window.render(r3);
    check(is_color(r3, skin_pt(h0), {30, 60, 220})
            && is_color(r3, skin_pt(h1), {200, 30, 30}),
        "HoverImage selected member did not render mouseon skin");

    // Hovering another member does not permanently clobber selected_visual.
    window.handle_event(mouse_event(Type::mouse_move, center_of(h1)));
    window.handle_event(mouse_event(Type::mouse_move, {200, 130}));
    check(hover_grp->selected_index() == 0 && h0->selected_visual(),
        "hover move changed selected member");
    dhsh::SoftwareRenderer r4(220, 140);
    window.render(r4);
    check(is_color(r4, skin_pt(h0), {30, 60, 220}),
        "selected HoverImage member lost mouseon visual after hover elsewhere");

    // select_on_press=true switches on LButtonDown before release.
    window.handle_event(mouse_event(Type::left_button_down, center_of(h1)));
    check(hover_grp->selected_index() == 1 && h1->selected_visual(),
        "select_on_press group did not select on button down");
    window.handle_event(mouse_event(Type::left_button_up, center_of(h1)));
    check(hover_grp->selected_index() == 1, "selection lost on release");

    // allow_uncheck=true + click on already-selected clears selection to -1.
    window.handle_event(mouse_event(Type::left_button_down, center_of(h1)));
    window.handle_event(mouse_event(Type::left_button_up, center_of(h1)));
    check(hover_grp->selected_index() == -1 && !h1->selected_visual(),
        "allow_uncheck click on selected did not uncheck");

    // select_on_press=false switches on LButtonUp when pressed==hit.
    auto* press_up_grp = window.add_local_radio_group(
        {window.find_widget("k0"), window.find_widget("k1")}, 0,
        Style::HoverImage, false, false);
    auto* k1 = window.find_widget("k1");
    window.handle_event(mouse_event(Type::left_button_down, center_of(k1)));
    check(press_up_grp->selected_index() == 0, "select_on_press=false selected on down");
    window.handle_event(mouse_event(Type::left_button_up, center_of(k1)));
    check(press_up_grp->selected_index() == 1 ,
        "select_on_press=false did not select on up");
}

void test_real_general_window_and_radio_increment(const std::string& shdata) {
    dhsh::PakResourceProvider resources(shdata, {"800config.pak", "config.pak", "ui.pak"});
    dhsh::MessageBus bus;
    using Type = dhsh::WindowEvent::Type;
    const char* ev_dir = std::getenv("DHSH_BATCH_EVIDENCE_DIR");
    const std::string evidence_dir = ev_dir != nullptr ? ev_dir : "";

    // 1. Real task_main CANDRAG subtree drag from a hit-tested background point.
    {
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/task/task_main.scp"),
            resources, bus);
        window.set_root_visible(true);
        auto* root = window.widget_at(0);
        auto* close_btn = window.find_widget("task_close");
        check(root != nullptr && close_btn != nullptr && window.root_visible(),
            "real task_main root/close missing");
        dhsh::SoftwareRenderer before_r(800, 600);
        window.render(before_r);
        const dhsh::LogicalRect rb0 = root->bounds();
        const dhsh::LogicalRect cb0 = close_btn->bounds();
        bool started = false;
        dhsh::LogicalPoint anchor{0, 0};
        for (int dy = 6; dy < rb0.height - 6 && !started; dy += 7) {
            for (int dx = 6; dx < rb0.width - 6 && !started; dx += 7) {
                const dhsh::LogicalPoint cand{rb0.x + dx, rb0.y + dy};
                window.handle_event(mouse_event(Type::left_button_down, cand));
                if (window.window_dragging()) {
                    started = true;
                    anchor = cand;
                    break;
                }
                window.handle_event(mouse_event(Type::left_button_up, cand));
            }
        }
        check(started, "real task_main CANDRAG root never entered drag on background");
        window.handle_event(mouse_event(Type::mouse_move, {anchor.x + 35, anchor.y - 10}));
        window.handle_event(mouse_event(Type::mouse_move, {anchor.x + 60, anchor.y + 8}));
        check(window.window_dragging()
                && root->bounds() == dhsh::LogicalRect{rb0.x + 60, rb0.y + 8, rb0.width, rb0.height}
                && close_btn->bounds() == dhsh::LogicalRect{cb0.x + 60, cb0.y + 8, cb0.width, cb0.height},
            "real task_main CANDRAG did not move close button with root");
        window.handle_event(mouse_event(Type::left_button_up, {anchor.x + 60, anchor.y + 8}));
        check(!window.window_dragging(), "real task_main drag did not stop on LButtonUp");
        dhsh::SoftwareRenderer after_r(800, 600);
        window.render(after_r);
        if (!evidence_dir.empty()) {
            save_bmp_evidence(evidence_dir + "/candrag_task_pair.bmp",
                pair_vertical(before_r.target(), after_r.target()));
        }
        std::cout << "REAL_GENERAL task CANDRAG delta=60,8 root_after="
                  << root->bounds().x << ',' << root->bounds().y << '\n';
    }

    // 2. Real palace APG hit bounds + C++-style LocalRadioGroup on right 4 and win_0 top 2.
    {
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/stargod/palace.scp"),
            resources, bus);
        auto* t0 = window.find_widget("tab_0");
        auto* t2 = window.find_widget("tab_2");
        auto* tt00 = window.find_widget("tab_0_0");
        auto* tt01 = window.find_widget("tab_0_1");
        check(t0 && t2 && tt00 && tt01, "palace tab widgets missing");
        const auto hb0 = t0->hit_bounds();
        check(hb0.width == 32 && hb0.height == 88 && hb0.x == t0->bounds().x
                && hb0.y == t0->bounds().y,
            "palace tab_0 hit_bounds should equal drawn 32x88 image area");

        auto* grp = window.add_local_radio_group_by_code("StarPalace", "OnSwitchTab0", 0);
        check(grp != nullptr && grp->size() == 4
                && grp->style() == dhsh::LocalRadioGroup::Style::DisableSelected
                && grp->selected_index() == 0
                && t0->checked() && !t0->enabled(),
            "palace right 4 group default or DisableSelected style failed");
        dhsh::SoftwareRenderer before_r(800, 600);
        window.render(before_r);

        // Click inside tab_2 drawn image at y+70 (outside old RECT height 33).
        const dhsh::LogicalPoint deep_click{hb0.x + 16, t2->hit_bounds().y + 70};
        window.handle_event(mouse_event(Type::left_button_down, deep_click));
        window.handle_event(mouse_event(Type::left_button_up, deep_click));
        check(grp->selected_index() == 2 && t2->checked() && !t2->enabled()
                && t0->enabled() && !t0->checked(),
            "palace tab_2 click at lower part of 32x88 image did not switch group");
        dhsh::SoftwareRenderer after_r(800, 600);
        window.render(after_r);
        const auto hb2 = t2->hit_bounds();
        check(diff_pixels_in(before_r.target(), after_r.target(), hb2) > 20,
            "palace tab_2 selected art not visibly rendered after click");
        if (!evidence_dir.empty()) {
            save_bmp_evidence(evidence_dir + "/palace_radio_pair.bmp",
                pair_vertical(before_r.target(), after_r.target()));
        }

        // Raw palace SCP leaves win_0..win_3 all visible (overlapping x/y);
        // native host switch 0x674c60 calls ShowWindow(win_i, i==selected).
        check(window.find_widget("win_1")->visible(),
            "expected raw palace win_1 to start visible in SCP");
        window.set_widget_subtree_visible("win_1", false);
        window.set_widget_subtree_visible("win_2", false);
        window.set_widget_subtree_visible("win_3", false);
        auto* top = window.add_local_radio_group_by_code("win_0", "OnSwitchTab1", 0);
        check(top != nullptr && top->size() == 2 && top->member(0) == tt00
                && top->member(1) == tt01 && top->selected_index() == 0
                && tt00->checked() && !tt00->enabled() && tt01->enabled(),
            "palace win_0 top-2 by_code group scope or default failed");
        const auto thb = tt00->hit_bounds();
        check(thb.width == 120 && thb.height == 40,
            "palace top tab_0_0 hit_bounds should equal drawn 120x40 image");
        const dhsh::LogicalPoint p1{tt01->hit_bounds().x + 60, tt01->hit_bounds().y + 20};
        window.handle_event(mouse_event(Type::left_button_down, p1));
        window.handle_event(mouse_event(Type::left_button_up, p1));
        check(top->selected_index() == 1 && tt01->checked() && !tt01->enabled(),
            "palace win_0 top-2 click did not select second tab");
        std::cout << "REAL_GENERAL palace right4 hit=" << hb0.width << 'x' << hb0.height
                  << " tab2_deep_click_ok top2_size=" << top->size() << '\n';
    }

    // 3. Real ib_main3 RADIOGROUP mutex + SETZORDER/NONEWIN visible radio dot.
    {
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/ib/ib_main3.scp"),
            resources, bus);
        window.set_root_visible(true);
        auto* gold = window.find_widget("ib_main_rg_gold");
        auto* silver = window.find_widget("ib_main_rg_silver");
        check(gold && silver && gold->checked() && !silver->checked(),
            "ib_main3 initial gold radio checked state unexpected");
        dhsh::SoftwareRenderer before_r(800, 600);
        window.render(before_r);
        const dhsh::LogicalRect sb = silver->hit_bounds();
        const dhsh::LogicalPoint sp{sb.x + sb.width / 2, sb.y + sb.height / 2};
        window.handle_event(mouse_event(Type::left_button_down, sp));
        window.handle_event(mouse_event(Type::left_button_up, sp));
        check(silver->checked() && !gold->checked(),
            "ib_main3 silver radio click did not mutex-switch from gold");
        dhsh::SoftwareRenderer after_r(800, 600);
        window.render(after_r);
        const std::size_t changed = diff_pixels_in(before_r.target(), after_r.target(), sb);
        check(changed > 0,
            "ib_main3 silver radio checked visual is occluded by goldbg or not painted");
        if (!evidence_dir.empty()) {
            save_bmp_evidence(evidence_dir + "/ib_radio_pair.bmp",
                pair_vertical(before_r.target(), after_r.target()));
        }
        std::cout << "REAL_GENERAL ib radio silver selected pixel_change=" << changed << '\n';
    }

    // 4. task top 7 explicit local group with select_on_press (different CODEs).
    {
        dhsh::ScpWindow window(dhsh::ScpParser::load(resources, "ui/task/task_main.scp"),
            resources, bus);
        window.set_root_visible(true);
        const char* names[] = {"task_current", "task_gut", "task_daily", "task_home",
            "task_faction", "task_camp", "task_effort"};
        std::vector<dhsh::Widget*> members;
        for (const char* n : names) {
            dhsh::Widget* w = window.find_widget(n);
            check(w != nullptr, std::string("task member missing: ") + n);
            members.push_back(w);
        }
        int daily_down = 0;
        bus.subscribe("task_daily", "FSM_MOUSE_DOWN", [&](const dhsh::UiMessage&) { ++daily_down; });
        auto* tg = window.add_local_radio_group(members, 0,
            dhsh::LocalRadioGroup::Style::HoverImage, false, true);
        auto* cur = members[0];
        auto* daily = members[2];
        check(tg != nullptr && tg->size() == 7 && tg->selected_index() == 0
                && cur->checked() && cur->selected_visual() && cur->enabled(),
            "task top-7 local group default 当前 failed");
        const dhsh::LogicalRect db = daily->hit_bounds();
        const dhsh::LogicalPoint dp{db.x + db.width / 2, db.y + db.height / 2};
        window.handle_event(mouse_event(Type::left_button_down, dp));
        check(tg->selected_index() == 2 && daily->selected_visual() && !cur->selected_visual(),
            "task select_on_press group did not switch on press");
        window.handle_event(mouse_event(Type::left_button_up, dp));
        check(tg->selected_index() == 2 && daily_down == 1,
            "task local radio swallowed original FSM_MOUSE_DOWN message");
        std::cout << "REAL_GENERAL task local group press-select ok daily_down=" << daily_down << '\n';
    }

    // 5. Host-level stacking above toolbar, newest above older, reopen to front.
    {
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* toolbar = nullptr;
        for (const auto& w : app.windows) {
            if (!w->widgets().empty() && w->widgets().front().name() == "barwnd_toolbar"
                && w->find_widget("barwnd_toolbar_task") != nullptr) {
                toolbar = w.get();
            }
        }
        check(toolbar != nullptr && app.main_panel_host.has_value(),
            "stacking fixture missing toolbar/host");
        const auto click_toolbar_btn = [&](const char* name) {
            app.handle(mouse_event(Type::mouse_move, {5, 5}));
            dhsh::Widget* w = toolbar->find_widget(name);
            check(w != nullptr && w->visible(), std::string("toolbar button hidden: ") + name);
            const auto b = w->hit_bounds();
            const dhsh::LogicalPoint p{b.x + b.width / 2, b.y + b.height / 2};
            app.handle(mouse_event(Type::mouse_move, p));
            const auto b2 = w->hit_bounds();
            const dhsh::LogicalPoint p2{b2.x + b2.width / 2, b2.y + b2.height / 2};
            app.handle(mouse_event(Type::left_button_down, p2));
            app.handle(mouse_event(Type::left_button_up, p2));
            app.handle(mouse_event(Type::mouse_move, {5, 5}));
        };
        auto& host = *app.main_panel_host;
        click_toolbar_btn("barwnd_toolbar_task");
        check(host.batch_panel_visible("ui/task/task_main.scp"), "stacking test task open failed");
        click_toolbar_btn("barwnd_toolbar_shop");
        check(host.batch_panel_visible("ui/ib/ib_main3.scp"), "stacking test shop open failed");
        dhsh::ScpWindow* task_win = host.batch_panel_window("ui/task/task_main.scp");
        dhsh::ScpWindow* shop_win = host.batch_panel_window("ui/ib/ib_main3.scp");
        const auto pos_of = [&](const dhsh::ScpWindow* target) {
            return std::find_if(app.windows.begin(), app.windows.end(),
                [&](const std::unique_ptr<dhsh::ScpWindow>& w) { return w.get() == target; })
                - app.windows.begin();
        };
        check(app.windows.back().get() == shop_win && pos_of(shop_win) > pos_of(task_win)
                && pos_of(task_win) > pos_of(toolbar),
            "newest shop popup is not above older task popup and toolbar");

        // Toolbar shop click position covered by shop must not click-through.
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        const dhsh::LogicalRect tbr = toolbar->find_widget("barwnd_toolbar_shop")->hit_bounds();
        const dhsh::LogicalPoint tp{tbr.x + tbr.width / 2, tbr.y + tbr.height / 2};
        if (shop_win->widget_at(0)->bounds().contains(tp)) {
            app.handle(mouse_event(Type::left_button_down, tp));
            app.handle(mouse_event(Type::left_button_up, tp));
            check(host.batch_panel_visible("ui/ib/ib_main3.scp"),
                "covered toolbar shop click closed topmost shop popup");
        }
        dhsh::SoftwareRenderer sr(800, 600);
        app.render(sr);
        if (!evidence_dir.empty()) {
            save_bmp_evidence(evidence_dir + "/stacking_shop_over_task_toolbar.bmp", sr.target());
        }

        // Close shop with internal close, then reopen: still returns to back().
        const auto sc = shop_win->find_widget("ib_main_close")->hit_bounds();
        const dhsh::LogicalPoint scp{sc.x + sc.width / 2, sc.y + sc.height / 2};
        app.handle(mouse_event(Type::left_button_down, scp));
        app.handle(mouse_event(Type::left_button_up, scp));
        check(!host.batch_panel_visible("ui/ib/ib_main3.scp"), "stacking shop internal close failed");
        click_toolbar_btn("barwnd_toolbar_shop");
        check(host.batch_panel_visible("ui/ib/ib_main3.scp")
                && app.windows.back().get() == shop_win,
            "reopened shop did not return to top of windows_");
        std::cout << "REAL_GENERAL stacking newest_above_older and reopen_to_top ok\n";
    }
}


dhsh::Widget* fix2_widget_under(dhsh::ScpWindow& window,
    std::string_view parent_name, std::string_view child_name) {
    std::function<const dhsh::ScpNode*(const dhsh::ScpNode&)> find_node =
        [&](const dhsh::ScpNode& node) -> const dhsh::ScpNode* {
            if (const std::string* np = node.property("NAME")) {
                if (dhsh::scp_unquote(*np) == parent_name) {
                    return &node;
                }
            }
            for (const auto& child : node.children) {
                if (const auto* hit = find_node(child)) {
                    return hit;
                }
            }
            return nullptr;
        };
    const dhsh::ScpNode* parent = nullptr;
    for (const auto& root : window.document().windows) {
        if ((parent = find_node(root)) != nullptr) {
            break;
        }
    }
    if (parent == nullptr) {
        return nullptr;
    }
    for (const auto& child : parent->children) {
        if (const std::string* np = child.property("NAME")) {
            if (dhsh::scp_unquote(*np) == child_name) {
                for (std::size_t i = 0; i < window.widgets().size(); ++i) {
                    if (window.widget_at(i) != nullptr
                        && &window.widget_at(i)->node() == &child) {
                        return window.widget_at(i);
                    }
                }
            }
        }
    }
    return nullptr;
}

int fix2_expected_tab3_count(const dhsh::Widget* tab2_widget) {
    if (tab2_widget == nullptr) {
        return -1;
    }
    for (const auto& [key, raw] : tab2_widget->node().properties) {
        if (key != "USERPARAM") {
            continue;
        }
        const std::string line = dhsh::scp_unquote(raw);
        const std::size_t eq = line.find('=');
        if (eq == std::string::npos || line.substr(0, eq) != "tab3") {
            continue;
        }
        const std::string val = line.substr(eq + 1);
        int count = 0;
        bool non_empty = false;
        for (char ch : val) {
            if (ch == ';') {
                if (non_empty) ++count;
                non_empty = false;
            } else if (ch != ' ' && ch != '\t') {
                non_empty = true;
            }
        }
        if (non_empty) ++count;
        return count;
    }
    return 0;
}

void fix2_save_shot(const std::string& dir, const std::string& name,
    const dhsh::Image& img) {
    if (!dir.empty()) {
        save_bmp_evidence(dir + "/" + name + ".bmp", img);
    }
}

void test_local_radio_on_changed_and_centered_text() {
    MapResources resources;
    resources.add("ui/cb_v/default.tga", solid_tga_bytes(8, 8, 200, 30, 30));
    resources.add("ui/cb_v/disable.tga", solid_tga_bytes(8, 8, 90, 90, 90));
    const std::string source = R"SCP(WINDOW TYPE=WIN
 NAME="CBRoot"
 RECT=0,0,200,100
 WINDOW TYPE=BUTTON
  NAME="cb_a"
  RECT=10,10,20,20
  BMPPATH="ui/cb_v"
 END
 WINDOW TYPE=BUTTON
  NAME="cb_b"
  RECT=40,10,20,20
  BMPPATH="ui/cb_v"
 END
END
)SCP";
    dhsh::MessageBus bus;
    dhsh::ScpWindow window(dhsh::ScpParser::parse(::bytes(source), "cb.scp"),
        resources, bus);
    auto* g = window.add_local_radio_group(
        {window.find_widget("cb_a"), window.find_widget("cb_b")}, 0,
        dhsh::LocalRadioGroup::Style::DisableSelected, false, false);
    check(g != nullptr && g->selected_index() == 0, "group default index 0 missing");
    std::vector<int> events;
    g->set_on_changed([&](int sel) { events.push_back(sel); });
    check(!g->select(0, false) && events.empty(),
        "select same index must not fire on_changed");
    check(g->select(1, false) && events.size() == 1 && events[0] == 1,
        "select new index did not fire on_changed with new index");

    const dhsh::LogicalRect tb{20, 50, 100, 20};
    const auto left_img = dhsh::rasterize_text_image("1 / 1", tb, tb, RGB(0, 0, 0), false);
    const auto ctr_img = dhsh::rasterize_text_image("1 / 1", tb, tb, RGB(0, 0, 0), true);
    auto alpha_stats = [](const dhsh::Image& im) {
        std::size_t count = 0;
        long long sum_x = 0;
        for (std::uint32_t y = 0; y < im.height; ++y) {
            for (std::uint32_t x = 0; x < im.width; ++x) {
                const unsigned a = std::to_integer<unsigned>(
                    im.rgba[(static_cast<std::size_t>(y) * im.width + x) * 4 + 3]);
                if (a > 40) {
                    ++count;
                    sum_x += static_cast<long long>(x);
                }
            }
        }
        return std::pair<std::size_t, double>(count, count ? static_cast<double>(sum_x) / count : 0.0);
    };
    const auto ls = alpha_stats(left_img);
    const auto cs = alpha_stats(ctr_img);
    const double local_mid = tb.width / 2.0;
    check(ls.first > 10 && cs.first > 10
            && cs.second > ls.second + 15
            && std::abs(cs.second - local_mid) < 4.0,
        "rasterize_text_image centered coverage centroid wrong");
}

void test_real_batch_fix2_three_local_groups(const std::string& shdata) {
    using Type = dhsh::WindowEvent::Type;
    const char* env_dir = std::getenv("DHSH_FIX2_EVIDENCE_DIR");
    const std::string ev_dir = env_dir != nullptr ? env_dir : "";

    const auto find_toolbar = [](RealAppChatFixture& app) -> dhsh::ScpWindow* {
        for (const auto& w : app.windows) {
            if (!w->widgets().empty() && w->widgets().front().name() == "barwnd_toolbar"
                && w->find_widget("barwnd_toolbar_task") != nullptr) {
                return w.get();
            }
        }
        return nullptr;
    };
    struct ToolbarTarget { const char* source; const char* main_btn; const char* sub_btn; };
    const auto click_toolbar_target = [&](RealAppChatFixture& app, dhsh::ScpWindow* toolbar,
        const ToolbarTarget& t) {
        const auto click_point = [&](dhsh::LogicalPoint p) {
            app.handle(mouse_event(Type::left_button_down, p));
            app.handle(mouse_event(Type::left_button_up, p));
        };
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        dhsh::Widget* main_w = toolbar->find_widget(t.main_btn);
        check(main_w != nullptr, "toolbar main button missing");
        dhsh::LogicalRect mb = main_w->hit_bounds();
        app.handle(mouse_event(Type::mouse_move, {mb.x + mb.width / 2, mb.y + mb.height / 2}));
        if (t.sub_btn != nullptr) {
            dhsh::Widget* child = toolbar->find_widget(t.sub_btn);
            check(child != nullptr && child->visible(), "submenu button not visible");
            dhsh::LogicalRect cb = child->hit_bounds();
            dhsh::LogicalPoint cp{cb.x + cb.width / 2, cb.y + cb.height / 2};
            app.handle(mouse_event(Type::mouse_move, cp));
            cb = child->hit_bounds();
            cp = {cb.x + cb.width / 2, cb.y + cb.height / 2};
            click_point(cp);
        } else {
            mb = main_w->hit_bounds();
            click_point({mb.x + mb.width / 2, mb.y + mb.height / 2});
        }
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
    };
    const auto render_window_only = [](dhsh::ScpWindow& win) {
        dhsh::SoftwareRenderer r(800, 600);
        win.render(r);
        return r.target();
    };
    const auto render_raw_scp = [&](const std::string& path) {
        dhsh::PakResourceProvider raw_res(shdata, {"800config.pak", "config.pak", "ui.pak"});
        dhsh::MessageBus raw_bus;
        dhsh::ScpWindow raw(dhsh::ScpParser::load(raw_res, path), raw_res, raw_bus);
        raw.set_root_visible(true);
        return render_window_only(raw);
    };
    const auto click_widget = [&](RealAppChatFixture& app, dhsh::Widget* w) {
        check(w != nullptr && w->hit_bounds().width > 0, "click target invalid");
        const auto b = w->hit_bounds();
        const dhsh::LogicalPoint pt{b.x + b.width / 2, b.y + b.height / 2};
        app.handle(mouse_event(Type::left_button_down, pt));
        app.handle(mouse_event(Type::left_button_up, pt));
    };
    const auto close_and_check = [&](RealAppChatFixture& app, const std::string& source) {
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window(source);
        const auto rects = host.batch_close_rects(source);
        check(win != nullptr && !rects.empty(), "batch close target missing: " + source);
        const auto r = rects.front();
        const dhsh::LogicalPoint pt{r.x + r.width / 2, r.y + r.height / 2};
        app.handle(mouse_event(Type::left_button_down, pt));
        app.handle(mouse_event(Type::left_button_up, pt));
        check(!host.batch_panel_visible(source), "panel failed to close: " + source);
    };

    // ---------- 1. palace (item 2) ----------
    {
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* tb = find_toolbar(app);
        click_toolbar_target(app, tb, {"ui/stargod/palace.scp", "barwnd_toolbar_starpalace", nullptr});
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window("ui/stargod/palace.scp");
        check(win != nullptr && host.batch_panel_visible("ui/stargod/palace.scp"),
            "fix2 palace open failed");
        auto* t0 = win->find_widget("tab_0");
        auto* t2 = win->find_widget("tab_2");
        auto* tt00 = win->find_widget("tab_0_0");
        auto* tt01 = win->find_widget("tab_0_1");
        check(t0 && t2 && tt00 && tt01, "palace tab widgets missing");
        check(t0->checked() && !t0->enabled() && tt00->checked() && !tt00->enabled(),
            "palace default outer/inner index 0 not selected");
        check(win->find_widget("wndTitle0")->visible()
                && !win->find_widget("wndTitle1")->visible()
                && !win->find_widget("wndTitle2")->visible()
                && !win->find_widget("wndTitle3")->visible(),
            "palace default wndTitle visibility wrong (must show only title0)");
        check(win->find_widget("win_0")->visible() && win->find_widget("win_0_0")->visible()
                && !win->find_widget("win_0_1")->visible()
                && !win->find_widget("win_1")->visible()
                && !win->find_widget("win_2")->visible()
                && !win->find_widget("win_3")->visible(),
            "palace default win_0/win_0_0 visibility wrong");

        fix2_save_shot(ev_dir, "palace_before_raw", render_raw_scp("ui/stargod/palace.scp"));
        fix2_save_shot(ev_dir, "palace_after_default", render_window_only(*win));

        click_widget(app, t2);
        check(t2->checked() && !t2->enabled() && t0->enabled() && !t0->checked(),
            "palace right tab_2 click did not switch DisableSelected group");
        check(win->find_widget("wndTitle2")->visible() && !win->find_widget("wndTitle0")->visible()
                && win->find_widget("win_2")->visible() && !win->find_widget("win_0")->visible()
                && win->find_widget("win_2_0")->visible(),
            "palace outer switch did not sync title/win/inner-0 visibility");
        fix2_save_shot(ev_dir, "palace_after_outer2_switch", render_window_only(*win));

        // Switch to outer tab_1 (OnSwitchTab1 inner groups under win_1).
        auto* t1 = win->find_widget("tab_1");
        click_widget(app, t1);
        check(win->find_widget("wndTitle1")->visible() && win->find_widget("win_1")->visible()
                && win->find_widget("win_1_0")->visible(),
            "palace outer tab_1 switch failed");
        fix2_save_shot(ev_dir, "palace_after_outer1_switch", render_window_only(*win));

        click_widget(app, t0);
        click_widget(app, tt01);
        check(tt01->checked() && !tt01->enabled() && tt00->enabled()
                && win->find_widget("win_0_1")->visible() && !win->find_widget("win_0_0")->visible()
                && win->find_widget("wndTitle0")->visible(),
            "palace inner OnSwitchTab1 click did not switch inner page and keep title0");
        fix2_save_shot(ev_dir, "palace_after_inner1_switch", render_window_only(*win));

        close_and_check(app, "ui/stargod/palace.scp");
        click_toolbar_target(app, tb, {"ui/stargod/palace.scp", "barwnd_toolbar_starpalace", nullptr});
        check(t0->checked() && win->find_widget("wndTitle0")->visible()
                && win->find_widget("win_0_0")->visible(),
            "palace reopen did not reset to default index 0");
        std::cout << "FIX2_GROUP palace default title0/inner0, switches and reopen OK" << std::endl;
    }

    // ---------- 2. task (item 9) ----------
    {
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* tb = find_toolbar(app);
        click_toolbar_target(app, tb, {"ui/task/task_main.scp", "barwnd_toolbar_task", nullptr});
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window("ui/task/task_main.scp");
        check(win != nullptr && host.batch_panel_visible("ui/task/task_main.scp"),
            "fix2 task open failed");
        dhsh::Widget* cur = fix2_widget_under(*win, "task_main", "task_current");
        dhsh::Widget* daily = fix2_widget_under(*win, "task_main", "task_daily");
        check(cur && daily && cur->checked() && cur->selected_visual() && cur->enabled(),
            "task default current selected HoverImage state failed");
        fix2_save_shot(ev_dir, "task_before_raw", render_raw_scp("ui/task/task_main.scp"));
        fix2_save_shot(ev_dir, "task_after_default", render_window_only(*win));

        int daily_down_msgs = 0;
        app.bus.subscribe("task_daily", "FSM_MOUSE_DOWN", [&](const dhsh::UiMessage&) { ++daily_down_msgs; });
        const auto db = daily->hit_bounds();
        const dhsh::LogicalPoint dp{db.x + db.width / 2, db.y + db.height / 2};
        app.handle(mouse_event(Type::left_button_down, dp));
        check(daily->checked() && daily->selected_visual() && !cur->selected_visual(),
            "task select_on_press did not switch on button down");
        app.handle(mouse_event(Type::left_button_up, dp));
        check(daily->checked() && daily_down_msgs == 1,
            "task original FSM_MOUSE_DOWN message not preserved");
        fix2_save_shot(ev_dir, "task_after_switch_daily", render_window_only(*win));
        std::cout << "FIX2_GROUP task default current and press-switch msg=1 OK" << std::endl;
    }

    // ---------- 3. ib_main3 shop (item 12 subset) ----------
    {
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* tb = find_toolbar(app);
        click_toolbar_target(app, tb, {"ui/ib/ib_main3.scp", "barwnd_toolbar_shop", nullptr});
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window("ui/ib/ib_main3.scp");
        check(win != nullptr && host.batch_panel_visible("ui/ib/ib_main3.scp"),
            "fix2 shop open failed");

        auto* gold_top = win->find_widget("ib_main_gold");
        auto* vip_top = win->find_widget("ib_main_vip");
        auto* bind_top = win->find_widget("ib_main_bindyb");
        check(gold_top->checked() && !gold_top->enabled() && vip_top->enabled()
                && win->find_widget("ib_main_tab2grp1")->visible()
                && !win->find_widget("ib_main_tab2grp2")->visible()
                && !win->find_widget("ib_main_tab2grp3")->visible(),
            "shop top3 default index 0 or tab2grp1 visibility failed");

        dhsh::Widget* g1_t2_1 = fix2_widget_under(*win, "ib_main_tab2grp1", "tab2_1");
        dhsh::Widget* g1_t2_2 = fix2_widget_under(*win, "ib_main_tab2grp1", "tab2_2");
        check(g1_t2_1 && g1_t2_2 && g1_t2_1->visible() && g1_t2_1->checked() && !g1_t2_1->enabled(),
            "shop tab2grp1 default tab2_1 selected failed");
        const int expected_tab3 = fix2_expected_tab3_count(g1_t2_1);
        int visible_tab3 = 0;
        for (int i = 1; i <= 12; ++i) {
            dhsh::Widget* tb3 = fix2_widget_under(*win, "ib_main_tab3grp", "tab3_" + std::to_string(i));
            if (tb3 != nullptr && tb3->visible()) ++visible_tab3;
        }
        check(visible_tab3 == std::min(expected_tab3, 11) + 1,
            "shop visible left tab3 filter count does not match tab3= token count + tab3_12");

        // Verify left skins changed from SCP default tab3_hot skin (original PAK APG skins loaded).
        dhsh::PakResourceProvider skin_res(shdata, {"800config.pak", "config.pak", "ui.pak"});
        dhsh::MessageBus raw_bus;
        dhsh::ScpWindow raw_win(dhsh::ScpParser::load(skin_res, "ui/ib/ib_main3.scp"), skin_res, raw_bus);
        raw_win.set_root_visible(true);
        raw_win.set_widget_subtree_visible("ib_main_tab2grp1", true);
        for (int i = 1; i <= 11; ++i) {
            raw_win.set_widget_subtree_visible("tab3_" + std::to_string(i), true);
        }
        dhsh::Widget* raw_tab3_12 = fix2_widget_under(raw_win, "ib_main_tab3grp", "tab3_12");
        dhsh::Widget* host_tab3_12 = fix2_widget_under(*win, "ib_main_tab3grp", "tab3_12");
        check(raw_tab3_12 && host_tab3_12 && host_tab3_12->visible()
                && host_tab3_12->image()->rgba != raw_tab3_12->image()->rgba,
            "tab3_recent.apg skin was not applied to tab3_12");

        fix2_save_shot(ev_dir, "shop_before_raw", render_window_only(raw_win));
        fix2_save_shot(ev_dir, "shop_after_default", render_window_only(*win));

        // Centered page number pixel check.
        {
            dhsh::SoftwareRenderer sr(800, 600);
            win->render(sr);
            const auto pb = win->find_widget("ib_main_whichpage")->bounds();
            long long sum_x = 0;
            std::size_t cnt = 0;
            for (int y = pb.y; y < pb.y + pb.height; ++y) {
                for (int x = pb.x; x < pb.x + pb.width; ++x) {
                    const auto px = render_pixel(sr, x, y);
                    if (px[0] < 70 && px[1] < 70 && px[2] < 70) {
                        ++cnt; sum_x += x;
                    }
                }
            }
            const double mid = pb.x + pb.width / 2.0;
            check(cnt > 5 && std::abs(static_cast<double>(sum_x) / cnt - mid) < 4.0,
                "ib_main_whichpage text is not centered in page bounds");
        }

        // Left filter click local single-select (no goods business).
        dhsh::Widget* left2 = fix2_widget_under(*win, "ib_main_tab3grp", "tab3_2");
        dhsh::Widget* left1 = fix2_widget_under(*win, "ib_main_tab3grp", "tab3_1");
        if (expected_tab3 >= 2 && left2 != nullptr) {
            click_widget(app, left2);
            check(left2->checked() && !left2->enabled() && left1->enabled() && !left1->checked(),
                "shop left filter local single-select failed");
            fix2_save_shot(ev_dir, "shop_after_left_filter_switch", render_window_only(*win));
        }

        // tab2 big icon click changes left tab3 skins/list per tab3= param.
        click_widget(app, g1_t2_2);
        check(g1_t2_2->checked() && !g1_t2_2->enabled() && g1_t2_1->enabled(),
            "shop tab2 big icon local single-select failed");
        const int expected_after_t2 = fix2_expected_tab3_count(g1_t2_2);
        int visible_after_t2 = 0;
        for (int i = 1; i <= 12; ++i) {
            dhsh::Widget* tb3 = fix2_widget_under(*win, "ib_main_tab3grp", "tab3_" + std::to_string(i));
            if (tb3 != nullptr && tb3->visible()) ++visible_after_t2;
        }
        check(visible_after_t2 == std::min(expected_after_t2, 11) + 1,
            "shop tab2 click did not relink left filter count");
        fix2_save_shot(ev_dir, "shop_after_tab2_bigicon_switch", render_window_only(*win));

        // Top tab switch to VIP shows tab2grp2; top 2 (绑定元宝) shows tab2grp3.
        click_widget(app, vip_top);
        check(vip_top->checked() && !vip_top->enabled() && gold_top->enabled()
                && win->find_widget("ib_main_tab2grp2")->visible()
                && !win->find_widget("ib_main_tab2grp1")->visible()
                && !win->find_widget("ib_main_tab2grp3")->visible(),
            "shop top VIP switch did not switch tab2grp2");
        fix2_save_shot(ev_dir, "shop_after_top_vip_switch", render_window_only(*win));

        click_widget(app, bind_top);
        check(win->find_widget("ib_main_tab2grp3")->visible()
                && !win->find_widget("ib_main_tab2grp2")->visible(),
            "shop bind top switch did not show tab2grp3");
        fix2_save_shot(ev_dir, "shop_after_top_bind_switch", render_window_only(*win));

        // Left native RADIOGROUP still works when visible (tab1 != 2).
        click_widget(app, gold_top);
        auto* rg_gold = win->find_widget("ib_main_rg_gold");
        auto* rg_silver = win->find_widget("ib_main_rg_silver");
        check(rg_gold->checked() && !rg_silver->checked(), "gold radio initial state after top return unexpected");
        click_widget(app, rg_silver);
        check(rg_silver->checked() && !rg_gold->checked(),
            "shop native gold/silver RadioGroup broken after changes");
        std::cout << "FIX2_GROUP shop top3/tab2grp/tab3 linkage, centered page, radio OK" << std::endl;
    }
}

void test_real_fix3_xingpan_and_magicstar(const std::string& shdata) {
    using Type = dhsh::WindowEvent::Type;
    const char* env_dir = std::getenv("DHSH_FIX3_EVIDENCE_DIR");
    const std::string ev_dir = env_dir != nullptr ? env_dir : "";

    const auto find_toolbar = [](RealAppChatFixture& app) -> dhsh::ScpWindow* {
        for (const auto& w : app.windows) {
            if (!w->widgets().empty() && w->widgets().front().name() == "barwnd_toolbar"
                && w->find_widget("barwnd_toolbar_task") != nullptr) {
                return w.get();
            }
        }
        return nullptr;
    };
    struct Target { const char* source; const char* main_btn; const char* sub_btn; };
    const auto click_toolbar_target = [&](RealAppChatFixture& app, dhsh::ScpWindow* toolbar,
        const Target& t) {
        const auto click_pt = [&](dhsh::LogicalPoint pt) {
            app.handle(mouse_event(Type::left_button_down, pt));
            app.handle(mouse_event(Type::left_button_up, pt));
        };
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        dhsh::Widget* main_w = toolbar->find_widget(t.main_btn);
        check(main_w != nullptr, "fix3 toolbar main button missing");
        dhsh::LogicalRect mb = main_w->hit_bounds();
        app.handle(mouse_event(Type::mouse_move, {mb.x + mb.width / 2, mb.y + mb.height / 2}));
        if (t.sub_btn != nullptr) {
            dhsh::Widget* child = toolbar->find_widget(t.sub_btn);
            check(child != nullptr && child->visible(), "fix3 submenu button not visible");
            dhsh::LogicalRect cb = child->hit_bounds();
            dhsh::LogicalPoint cp{cb.x + cb.width / 2, cb.y + cb.height / 2};
            app.handle(mouse_event(Type::mouse_move, cp));
            cb = child->hit_bounds();
            cp = {cb.x + cb.width / 2, cb.y + cb.height / 2};
            click_pt(cp);
        } else {
            mb = main_w->hit_bounds();
            click_pt({mb.x + mb.width / 2, mb.y + mb.height / 2});
        }
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
    };
    const auto render_win = [](dhsh::ScpWindow& win) {
        dhsh::SoftwareRenderer r(800, 600);
        win.render(r);
        return r.target();
    };
    const auto render_raw = [&](const std::string& path) {
        dhsh::PakResourceProvider raw_res(shdata, {"800config.pak", "config.pak", "ui.pak"});
        dhsh::MessageBus raw_bus;
        dhsh::ScpWindow raw(dhsh::ScpParser::load(raw_res, path), raw_res, raw_bus);
        raw.set_root_visible(true);
        return render_win(raw);
    };
    const auto click_widget = [&](RealAppChatFixture& app, dhsh::Widget* w) {
        check(w != nullptr && w->hit_bounds().width > 0, "fix3 click widget invalid");
        const auto b = w->hit_bounds();
        const dhsh::LogicalPoint pt{b.x + b.width / 2, b.y + b.height / 2};
        app.handle(mouse_event(Type::left_button_down, pt));
        app.handle(mouse_event(Type::left_button_up, pt));
    };
    const auto close_panel = [&](RealAppChatFixture& app, const std::string& source) {
        auto& host = *app.main_panel_host;
        const auto rects = host.batch_close_rects(source);
        check(!rects.empty(), "fix3 close rects missing: " + source);
        const auto r = rects.front();
        const dhsh::LogicalPoint pt{r.x + r.width / 2, r.y + r.height / 2};
        app.handle(mouse_event(Type::left_button_down, pt));
        app.handle(mouse_event(Type::left_button_up, pt));
        check(!host.batch_panel_visible(source), "fix3 close failed: " + source);
    };
    const auto save_shot = [&](const std::string& name, const dhsh::Image& img) {
        if (!ev_dir.empty()) {
            save_bmp_evidence(ev_dir + "/" + name + ".bmp", img);
        }
    };
    const auto diff_count = [](const dhsh::Image& a, const dhsh::Image& b) {
        std::size_t cnt = 0;
        for (std::size_t i = 0; i < a.rgba.size(); i += 4) {
            if (a.rgba[i] != b.rgba[i] || a.rgba[i + 1] != b.rgba[i + 1]
                || a.rgba[i + 2] != b.rgba[i + 2]) ++cnt;
        }
        return cnt;
    };

    // ---------- magicstar ----------
    {
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* tb = find_toolbar(app);
        click_toolbar_target(app, tb, {"ui/magicstar/main.scp", "barwnd_toolbar_magic", nullptr});
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window("ui/magicstar/main.scp");
        check(win != nullptr && host.batch_panel_visible("ui/magicstar/main.scp"),
            "fix3 magicstar open failed");
        auto* ms1 = win->find_widget("magicstar_1");
        check(ms1 != nullptr && ms1->image() != nullptr && ms1->image()->width == 392,
            "magicstar_1 native bg_1 image not loaded");
        check(!win->find_widget("noname")->visible()
                && !win->find_widget("btn_1")->visible(),
            "magicstar noname subtree not hidden");
        check(ms1->visible() && !win->find_widget("magicstar_2")->visible()
                && !win->find_widget("magicstar_3")->visible()
                && !win->find_widget("magicstar_4")->visible()
                && win->find_widget("title_1")->visible()
                && !win->find_widget("title_2")->visible(),
            "magicstar default magicstar_1/title_1 visibility wrong");
        check(!win->find_widget("Tab0")->visible()
                && win->find_widget("Tab1")->visible()
                && win->find_widget("Tab2")->visible()
                && win->find_widget("Tab3")->visible()
                && win->find_widget("Tab0")->checked()
                && !win->find_widget("Tab1")->checked(),
            "magicstar default Tab0 local mutex / native ShowWindow state wrong");
        const auto ms1_b = ms1->bounds();
        const auto pi_b = win->find_widget("prayItem")->bounds();
        check(pi_b.x - ms1_b.x == 18 && pi_b.y - ms1_b.y == 270
                && win->find_widget("prayItem")->visible(),
            "magicstar bg_oblation native A16 header offset placement wrong");

        save_shot("magicstar_before_raw", render_raw("ui/magicstar/main.scp"));
        const dhsh::Image def_img = render_win(*win);
        save_shot("magicstar_after_default", def_img);

        click_widget(app, win->find_widget("Tab1"));
        check(win->find_widget("magicstar_2")->visible() && !ms1->visible()
                && win->find_widget("title_2")->visible()
                && win->find_widget("Tab1")->checked()
                && !win->find_widget("Tab0")->checked()
                && !win->find_widget("Tab1")->visible()
                && win->find_widget("Tab0")->visible()
                && !win->find_widget("noname")->visible(),
            "magicstar Tab1 click local mutex/page switch failed");
        save_shot("magicstar_after_tab1_switch", render_win(*win));

        // Tab3 has no SCP MESSAGE: local group must still handle it.
        click_widget(app, win->find_widget("Tab3"));
        check(win->find_widget("magicstar_4")->visible()
                && win->find_widget("title_4")->visible()
                && !win->find_widget("Tab3")->visible()
                && win->find_widget("Tab0")->visible()
                && win->find_widget("Tab3")->checked(),
            "magicstar Tab3 (no MESSAGE) local switch failed");
        save_shot("magicstar_after_tab3_switch", render_win(*win));

        close_panel(app, "ui/magicstar/main.scp");
        click_toolbar_target(app, tb, {"ui/magicstar/main.scp", "barwnd_toolbar_magic", nullptr});
        const dhsh::Image reopen_img = render_win(*win);
        check(reopen_img.rgba == def_img.rgba && pi_b == win->find_widget("prayItem")->bounds(),
            "magicstar reopen did not restore identical default frame/geometry");
        save_shot("magicstar_reopen_default", reopen_img);
        std::cout << "FIX3_ITEM magicstar default Tab0, native bg skins, switches and reopen OK" << std::endl;
    }

    // ---------- xingpan ----------
    {
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* tb = find_toolbar(app);
        click_toolbar_target(app, tb, {"ui/xingpan/xingpan.scp", "barwnd_toolbar_starpalace", "barwnd_toolbar_xingpan"});
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window("ui/xingpan/xingpan.scp");
        check(win != nullptr && host.batch_panel_visible("ui/xingpan/xingpan.scp"),
            "fix3 xingpan open failed");
        auto* pan = win->find_widget("bg_xingpan");
        auto* tu = win->find_widget("bg_xingtu");
        auto* yuan = win->find_widget("bg_xingyuan");
        auto* tujian = win->find_widget("bg_tujian");
        auto* tab0 = win->find_widget("btn_title_xingpan");
        auto* tab1 = win->find_widget("btn_title_xingyuan");
        auto* tab2 = win->find_widget("btn_title_TJ");
        check(pan && tu && yuan && tujian && tab0 && tab1 && tab2, "xingpan widgets missing");
        check(pan->visible() && tu->visible() && !yuan->visible() && !tujian->visible()
                && !win->find_widget("bg_XYBB")->visible()
                && !win->find_widget("bg_XYCN")->visible(),
            "xingpan default bg_xingpan+bg_xingtu combination failed");
        for (int i = 1; i <= 6; ++i) {
            dhsh::Widget* lock = win->find_widget("lock_pos" + std::to_string(i));
            check(lock != nullptr && lock->visible(), "xingpan lock node not visible");
        }
        check(tab0->checked() && !tab0->enabled() && tab1->enabled() && !tab1->checked(),
            "xingpan right tab default DisableSelected failed");
        const auto pb = pan->bounds(), tub = tu->bounds();
        const auto lb = win->find_widget("lock_pos1")->bounds();
        check(tub.x - pb.x == 10 && tub.y - pb.y == 8
                && lb.x - tub.x == 48 && lb.y - tub.y == 45,
            "xingpan A16 relative draw offsets mismatch reference");
        check(win->find_widget("txt_SX1") != nullptr
                && win->find_widget("txt_SX1")->text().empty(),
            "xingpan lucktxt placeholder should be empty in local preview");

        save_shot("xingpan_before_raw", render_raw("ui/xingpan/xingpan.scp"));
        const dhsh::Image def_img = render_win(*win);
        save_shot("xingpan_after_default", def_img);

        click_widget(app, tab1);
        check(tab1->checked() && !tab1->enabled() && tab0->enabled()
                && yuan->visible() && tu->visible() && !pan->visible() && !tujian->visible(),
            "xingpan xingyuan page switch combination wrong");
        const dhsh::Image yuan_img = render_win(*win);
        check(diff_count(def_img, yuan_img) > 500, "xingpan xingyuan switch no pixel change");
        save_shot("xingpan_after_xingyuan_switch", yuan_img);

        click_widget(app, tab2);
        check(tab2->checked() && !tab2->enabled()
                && tujian->visible() && !tu->visible() && !pan->visible() && !yuan->visible(),
            "xingpan tujian page switch combination wrong");
        save_shot("xingpan_after_tujian_switch", render_win(*win));

        close_panel(app, "ui/xingpan/xingpan.scp");
        click_toolbar_target(app, tb, {"ui/xingpan/xingpan.scp", "barwnd_toolbar_starpalace", "barwnd_toolbar_xingpan"});
        check(render_win(*win).rgba == def_img.rgba,
            "xingpan reopen did not restore identical default frame");
        std::cout << "FIX3_ITEM xingpan default combo/offsets, 3 tab switches and reopen OK" << std::endl;
    }
}

void test_real_fix4_dailytask_and_mail(const std::string& shdata) {
    using Type = dhsh::WindowEvent::Type;
    const char* env_dir = std::getenv("DHSH_FIX4_EVIDENCE_DIR");
    const std::string ev_dir = env_dir != nullptr ? env_dir : "";

    const auto find_toolbar = [](RealAppChatFixture& app) -> dhsh::ScpWindow* {
        for (const auto& w : app.windows) {
            if (!w->widgets().empty() && w->widgets().front().name() == "barwnd_toolbar"
                && w->find_widget("barwnd_toolbar_task") != nullptr) {
                return w.get();
            }
        }
        return nullptr;
    };
    struct Target { const char* source; const char* main_btn; const char* sub_btn; };
    const auto click_toolbar_target = [&](RealAppChatFixture& app, dhsh::ScpWindow* toolbar,
        const Target& t) {
        const auto click_pt = [&](dhsh::LogicalPoint pt) {
            app.handle(mouse_event(Type::left_button_down, pt));
            app.handle(mouse_event(Type::left_button_up, pt));
        };
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        dhsh::Widget* main_w = toolbar->find_widget(t.main_btn);
        check(main_w != nullptr, "fix4 toolbar main button missing");
        dhsh::LogicalRect mb = main_w->hit_bounds();
        app.handle(mouse_event(Type::mouse_move, {mb.x + mb.width / 2, mb.y + mb.height / 2}));
        if (t.sub_btn != nullptr) {
            dhsh::Widget* child = toolbar->find_widget(t.sub_btn);
            check(child != nullptr && child->visible(), "fix4 submenu button not visible");
            dhsh::LogicalRect cb = child->hit_bounds();
            dhsh::LogicalPoint cp{cb.x + cb.width / 2, cb.y + cb.height / 2};
            app.handle(mouse_event(Type::mouse_move, cp));
            cb = child->hit_bounds();
            cp = {cb.x + cb.width / 2, cb.y + cb.height / 2};
            click_pt(cp);
        } else {
            mb = main_w->hit_bounds();
            click_pt({mb.x + mb.width / 2, mb.y + mb.height / 2});
        }
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
    };
    const auto render_win = [](dhsh::ScpWindow& win) {
        dhsh::SoftwareRenderer r(800, 600);
        win.render(r);
        return r.target();
    };
    const auto render_raw = [&](const std::string& path) {
        dhsh::PakResourceProvider raw_res(shdata, {"800config.pak", "config.pak", "ui.pak"});
        dhsh::MessageBus raw_bus;
        dhsh::ScpWindow raw(dhsh::ScpParser::load(raw_res, path), raw_res, raw_bus);
        raw.set_root_visible(true);
        return render_win(raw);
    };
    const auto click_widget = [&](RealAppChatFixture& app, dhsh::Widget* w) {
        check(w != nullptr && w->hit_bounds().width > 0, "fix4 click widget invalid");
        const auto b = w->hit_bounds();
        const dhsh::LogicalPoint pt{b.x + b.width / 2, b.y + b.height / 2};
        app.handle(mouse_event(Type::left_button_down, pt));
        app.handle(mouse_event(Type::left_button_up, pt));
    };
    const auto save_shot = [&](const std::string& name, const dhsh::Image& img) {
        if (!ev_dir.empty()) {
            save_bmp_evidence(ev_dir + "/" + name + ".bmp", img);
        }
    };

    // ---------- dailytask (item 10) ----------
    {
        const std::string src = "ui/task/dailytask_main.scp";
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* tb = find_toolbar(app);
        click_toolbar_target(app, tb, {src.c_str(), "barwnd_toolbar_task", "barwnd_toolbar_dailytask"});
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window(src);
        check(win != nullptr && host.batch_panel_visible(src), "fix4 dailytask open failed");

        auto* root = win->widget_at(0);
        auto* close_w = win->find_widget("give_close");
        auto* c1 = win->find_widget("task_card1");
        auto* c2 = win->find_widget("task_card2");
        auto* c3 = win->find_widget("task_card3");
        check(root != nullptr && close_w != nullptr && c1 != nullptr && c2 != nullptr && c3 != nullptr,
            "dailytask root/close/cards missing");
        const auto rb = root->bounds();
        check(rb.width == 584 && rb.height == 448, "dailytask root size not 584x448");
        check(c1->image() != nullptr && c2->image() != nullptr && c3->image() != nullptr
                && c1->image()->rgba == c2->image()->rgba
                && c1->image()->rgba == c3->image()->rgba
                && c1->image()->width == 168 && c1->image()->height == 208,
            "dailytask 3 cards do not share native cardup deep-blue skin 168x208");

        dhsh::PakResourceProvider raw_res(shdata, {"800config.pak", "config.pak", "ui.pak"});
        dhsh::MessageBus raw_bus;
        dhsh::ScpWindow raw_win(dhsh::ScpParser::load(raw_res, src), raw_res, raw_bus);
        raw_win.set_root_visible(true);
        check(c1->image()->rgba != raw_win.find_widget("task_card1")->image()->rgba,
            "dailytask card1 still uses succeed.a16 completion stamp");

        const auto b1 = c1->bounds(), b2 = c2->bounds(), b3 = c3->bounds();
        check(b1.x - rb.x == 37 && b1.y - rb.y == 122
                && b2.x - rb.x == 213 && b2.y - rb.y == 122
                && b3.x - rb.x == 389 && b3.y - rb.y == 122,
            "dailytask card positions relative to root mismatch (37/213/389,122)");
        const auto cl = close_w->bounds();
        check(close_w->visible() && close_w->image() != nullptr
                && cl.x - rb.x == 540 && cl.y - rb.y == 87
                && cl.width == 32 && cl.height == 24,
            "dailytask give_close not aligned over baked X at (540,87) with close3 skin");
        for (int i = 1; i <= 3; ++i) {
            const std::string s = std::to_string(i);
            check(!win->find_widget("task_card" + s + "_title")->visible()
                    && !win->find_widget("task_card" + s + "_dec")->visible()
                    && !win->find_widget("task_card" + s + "_item")->visible()
                    && !win->find_widget("succeed_icon_" + s)->visible()
                    && win->find_widget("btn_give_up_" + s)->visible(),
                "dailytask InitChild placeholder visibility rule failed");
            const auto gb = win->find_widget("btn_give_up_" + s)->bounds();
            check(gb.x - rb.x == 77 + (i - 1) * 176 && gb.y - rb.y == 339,
                "dailytask giveup button relative y mismatch (339)");
        }
        check(win->find_widget("task_succeed_week")->visible()
                && win->find_widget("week_count")->text() == "0/21",
            "dailytask week card icon or 0/21 static counter text mismatch");

        save_shot("dailytask_before_raw", render_raw(src));
        const dhsh::Image def_img = render_win(*win);
        save_shot("dailytask_after_default", def_img);

        // Close by clicking the actual aligned give_close X center.
        click_widget(app, close_w);
        check(!host.batch_panel_visible(src), "dailytask aligned give_close click did not close");
        click_toolbar_target(app, tb, {src.c_str(), "barwnd_toolbar_task", "barwnd_toolbar_dailytask"});
        check(host.batch_panel_visible(src) && root->bounds() == rb
                && close_w->bounds() == cl && c1->bounds() == b1
                && render_win(*win).rgba == def_img.rgba,
            "dailytask reopen did not restore identical default geometry/frame");
        save_shot("dailytask_reopen_default", render_win(*win));
        std::cout << "FIX4_ITEM dailytask root/closeX/cardup/cards/placeholders/close-reopen OK" << std::endl;
    }

    // ---------- mail (item 13) ----------
    {
        const std::string src = "ui/mail/mail_main.scp";
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* tb = find_toolbar(app);
        click_toolbar_target(app, tb, {src.c_str(), "barwnd_toolbar_mail", nullptr});
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window(src);
        check(win != nullptr && host.batch_panel_visible(src), "fix4 mail open failed");
        auto* pi = win->find_widget("mail_main_receive_pageinfo");
        auto* pu = win->find_widget("mail_main_receive_pageup");
        auto* ra = win->find_widget("mail_main_receive_receiveall");
        auto* mc = win->find_widget("mail_main_receive_close");
        check(pi != nullptr && pu != nullptr && ra != nullptr && mc != nullptr,
            "mail pageinfo/navigation/close widgets missing");
        check(win->find_widget("mail_main_receive")->visible()
                && !win->find_widget("mail_main_send")->visible(),
            "mail default receive page visibility wrong");
        const auto pib = pi->bounds(), pub = pu->bounds(), rab = ra->bounds();
        check(pi->visible() && pi->text() == "1 / 1" && pi->text_centered()
                && pib.x >= pub.x + pub.width
                && pib.x + pib.width <= rab.x
                && pib.x < rab.x,
            "mail pageinfo format/centered/between pageup and left of receiveall failed");

        save_shot("mail_before_raw", render_raw(src));
        const dhsh::Image def_img = render_win(*win);
        save_shot("mail_after_default", def_img);

        click_widget(app, mc);
        check(!host.batch_panel_visible(src), "mail close button click did not close");
        click_toolbar_target(app, tb, {src.c_str(), "barwnd_toolbar_mail", nullptr});
        check(host.batch_panel_visible(src)
                && pi->bounds() == pib && pi->text() == "1 / 1"
                && render_win(*win).rgba == def_img.rgba,
            "mail reopen did not restore identical default pageinfo/frame");
        save_shot("mail_reopen_default", render_win(*win));
        std::cout << "FIX4_ITEM mail %d / %d pageinfo centered left of receiveall and reopen OK" << std::endl;
    }
}

void test_real_fix5_stargod_starmoon_and_weekcolor(const std::string& shdata) {
    using Type = dhsh::WindowEvent::Type;
    const char* env_dir = std::getenv("DHSH_FIX5_EVIDENCE_DIR");
    const std::string ev_dir = env_dir != nullptr ? env_dir : "";

    const auto find_toolbar = [](RealAppChatFixture& app) -> dhsh::ScpWindow* {
        for (const auto& w : app.windows) {
            if (!w->widgets().empty() && w->widgets().front().name() == "barwnd_toolbar"
                && w->find_widget("barwnd_toolbar_task") != nullptr) {
                return w.get();
            }
        }
        return nullptr;
    };
    struct Target { const char* source; const char* main_btn; const char* sub_btn; };
    const auto click_toolbar_target = [&](RealAppChatFixture& app, dhsh::ScpWindow* toolbar,
        const Target& t) {
        const auto click_pt = [&](dhsh::LogicalPoint pt) {
            app.handle(mouse_event(Type::left_button_down, pt));
            app.handle(mouse_event(Type::left_button_up, pt));
        };
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        dhsh::Widget* main_w = toolbar->find_widget(t.main_btn);
        check(main_w != nullptr, "fix5 toolbar main button missing");
        dhsh::LogicalRect mb = main_w->hit_bounds();
        app.handle(mouse_event(Type::mouse_move, {mb.x + mb.width / 2, mb.y + mb.height / 2}));
        if (t.sub_btn != nullptr) {
            dhsh::Widget* child = toolbar->find_widget(t.sub_btn);
            check(child != nullptr && child->visible(), "fix5 submenu button not visible");
            dhsh::LogicalRect cb = child->hit_bounds();
            dhsh::LogicalPoint cp{cb.x + cb.width / 2, cb.y + cb.height / 2};
            app.handle(mouse_event(Type::mouse_move, cp));
            cb = child->hit_bounds();
            cp = {cb.x + cb.width / 2, cb.y + cb.height / 2};
            click_pt(cp);
        } else {
            mb = main_w->hit_bounds();
            click_pt({mb.x + mb.width / 2, mb.y + mb.height / 2});
        }
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
    };
    const auto render_win = [](dhsh::ScpWindow& win) {
        dhsh::SoftwareRenderer r(800, 600);
        win.render(r);
        return r.target();
    };
    const auto render_raw = [&](const std::string& path) {
        dhsh::PakResourceProvider raw_res(shdata, {"800config.pak", "config.pak", "ui.pak"});
        dhsh::MessageBus raw_bus;
        dhsh::ScpWindow raw(dhsh::ScpParser::load(raw_res, path), raw_res, raw_bus);
        raw.set_root_visible(true);
        return render_win(raw);
    };
    const auto click_widget = [&](RealAppChatFixture& app, dhsh::Widget* w) {
        check(w != nullptr && w->hit_bounds().width > 0, "fix5 click widget invalid");
        const auto b = w->hit_bounds();
        const dhsh::LogicalPoint pt{b.x + b.width / 2, b.y + b.height / 2};
        app.handle(mouse_event(Type::left_button_down, pt));
        app.handle(mouse_event(Type::left_button_up, pt));
    };
    const auto save_shot = [&](const std::string& name, const dhsh::Image& img) {
        if (!ev_dir.empty()) {
            save_bmp_evidence(ev_dir + "/" + name + ".bmp", img);
        }
    };

    // ---------- dailytask week_count black color ----------
    {
        const std::string src = "ui/task/dailytask_main.scp";
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* tb = find_toolbar(app);
        click_toolbar_target(app, tb, {src.c_str(), "barwnd_toolbar_task", "barwnd_toolbar_dailytask"});
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window(src);
        check(win != nullptr && host.batch_panel_visible(src), "fix5 dailytask open failed");
        auto* root = win->widget_at(0);
        auto* wc = win->find_widget("week_count");
        check(root != nullptr && wc != nullptr, "dailytask root/week_count missing");
        const auto rb = root->bounds(), wb = wc->bounds();
        check(wb.x - rb.x == 505 && wb.y - rb.y == 421 && wb.width == 38 && wb.height == 16
                && wc->text() == "0/21",
            "dailytask week_count position or 0/21 text changed");
        const dhsh::Image img = render_win(*win);
        int dark_text_px = 0;
        for (int y = wb.y; y < wb.y + wb.height; ++y) {
            for (int x = wb.x; x < wb.x + wb.width; ++x) {
                if (x < 0 || y < 0 || x >= img.width || y >= img.height) continue;
                const std::size_t o = (static_cast<std::size_t>(y) * img.width + x) * 4;
                if (std::to_integer<int>(img.rgba[o]) < 60
                    && std::to_integer<int>(img.rgba[o + 1]) < 60
                    && std::to_integer<int>(img.rgba[o + 2]) < 60
                    && std::to_integer<int>(img.rgba[o + 3]) == 255) {
                    ++dark_text_px;
                }
            }
        }
        check(dark_text_px >= 15, "dailytask week_count not rendered with black text");
        save_shot("dailytask_week_black", img);
        std::cout << "FIX5_ITEM dailytask week_count black glyph pixels=" << dark_text_px << std::endl;
    }

    // ---------- stargod/Main ----------
    {
        const std::string src = "ui/stargod/Main.scp";
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* tb = find_toolbar(app);
        click_toolbar_target(app, tb, {src.c_str(), "barwnd_toolbar_starpalace", "barwnd_toolbar_stargod"});
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window(src);
        check(win != nullptr && host.batch_panel_visible(src), "fix5 stargod open failed");
        auto* root = win->widget_at(0);
        const char* rbtns[] = {"BtnTabUsed", "BtnTabList", "BtnTabPray", "BtnTabAdvent", "BtnTabGeneral"};
        const char* pages[] = {"TabPageUsed", "TabPageList", "TabPagePray", "adventure_main", "TabPageGeneral"};
        auto* close_w = win->find_widget("BtnClose");
        check(root != nullptr && close_w != nullptr, "stargod root/close missing");
        check(root->bounds().width == 640 && root->bounds().height == 504 && root->image() != nullptr,
            "stargod root background missing or size wrong");

        auto check_right = [&](int sel, const char* msg) {
            bool ok = root->image() != nullptr;
            for (int i = 0; i < 5; ++i) {
                auto* bw = win->find_widget(rbtns[i]);
                auto* pw = win->find_widget(pages[i]);
                ok = ok && bw != nullptr && pw != nullptr
                    && bw->checked() == (i == sel)
                    && bw->enabled() == (i != sel)
                    && (pw->visible() == (i == sel));
            }
            check(ok, msg);
        };
        check_right(0, "stargod default right page 0 (星神附体/Used) combination wrong");
        const std::vector<std::byte> default_root_rgba = root->image()->rgba;
        const dhsh::Image def_img = render_win(*win);
        save_shot("stargod_before_raw", render_raw(src));
        save_shot("stargod_after_default_used", def_img);

        click_widget(app, win->find_widget("BtnTabList"));
        check_right(1, "stargod switch to BtnTabList failed");
        check(root->image()->rgba != default_root_rgba, "stargod List root BG did not change");
        save_shot("stargod_switch_right_list", render_win(*win));

        click_widget(app, win->find_widget("BtnTabPray"));
        check_right(2, "stargod switch to BtnTabPray failed");
        check(win->find_widget("TabPagePray_star")->visible()
                && !win->find_widget("TabPagePray_general")->visible(),
            "stargod Pray default star subpage visibility wrong");
        save_shot("stargod_switch_right_pray", render_win(*win));

        click_widget(app, win->find_widget("BtnTabGeneral"));
        check_right(4, "stargod switch to BtnTabGeneral failed");
        save_shot("stargod_switch_right_general", render_win(*win));

        click_widget(app, win->find_widget("BtnTabAdvent"));
        check_right(3, "stargod switch to BtnTabAdvent failed");
        auto* tt0 = win->find_widget("tab_task");
        auto* tt1 = win->find_widget("tab_davids");
        auto* tt2 = win->find_widget("tab_achievement");
        check(tt0 && tt1 && tt2 && tt0->checked() && !tt0->enabled() && tt1->enabled() && tt2->enabled()
                && win->find_widget("advent_task_win")->visible()
                && !win->find_widget("advent_details_win")->visible()
                && !win->find_widget("advent_achievement_win")->visible(),
            "stargod adventure native default top task sub-page wrong");
        save_shot("stargod_advent_default_task", render_win(*win));

        click_widget(app, tt1);
        check(tt1->checked() && !tt1->enabled() && tt0->enabled() && tt2->enabled()
                && win->find_widget("advent_details_win")->visible()
                && !win->find_widget("advent_task_win")->visible()
                && !win->find_widget("advent_achievement_win")->visible(),
            "stargod top switch tab_davids failed");
        save_shot("stargod_switch_top_davids", render_win(*win));

        click_widget(app, tt2);
        check(tt2->checked() && !tt2->enabled() && tt0->enabled() && tt1->enabled()
                && win->find_widget("advent_achievement_win")->visible()
                && !win->find_widget("advent_task_win")->visible()
                && !win->find_widget("advent_details_win")->visible(),
            "stargod top switch tab_achievement failed");
        save_shot("stargod_switch_top_achievement", render_win(*win));

        click_widget(app, close_w);
        check(!host.batch_panel_visible(src), "stargod close click failed");
        click_toolbar_target(app, tb, {src.c_str(), "barwnd_toolbar_starpalace", "barwnd_toolbar_stargod"});
        check(host.batch_panel_visible(src) && root->image() != nullptr
                && root->image()->rgba == default_root_rgba
                && render_win(*win).rgba == def_img.rgba,
            "stargod reopen did not restore identical default frame");
        std::cout << "FIX5_ITEM stargod root BG, default Used, right5 and top mutex switches and reopen OK" << std::endl;
    }

    // ---------- starMoonMain ----------
    {
        const std::string src = "ui/stargod/starmoon/starMoonMain.scp";
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* tb = find_toolbar(app);
        click_toolbar_target(app, tb, {src.c_str(), "barwnd_toolbar_starpalace", "barwnd_toolbar_starmoon"});
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window(src);
        check(win != nullptr && host.batch_panel_visible(src), "fix5 starmoon open failed");
        auto* root = win->widget_at(0);
        auto* p0 = win->find_widget("page_0");
        auto* p1 = win->find_widget("page_1");
        auto* p2 = win->find_widget("page_2");
        auto* t0 = win->find_widget("tab_0");
        auto* t1 = win->find_widget("tab_1");
        auto* t2 = win->find_widget("tab_2");
        auto* bc = win->find_widget("btn_close");
        auto* filter = win->find_widget("BtnOpenFilter");
        auto* owned = win->find_widget("ownedStarCard");
        const dhsh::Widget* cineng = nullptr;
        for (const auto& w : win->widgets()) {
            if (const std::string* bp = w.node().property("BMPPATH")) {
                if (bp->find("btn_cineng") != std::string::npos) { cineng = &w; break; }
            }
        }
        check(root && p0 && p1 && p2 && t0 && t1 && t2 && bc && filter && owned && cineng,
            "starmoon required widgets missing");
        const auto rb = root->bounds();
        check(p0->bounds().width == 600 && p0->bounds().height == 456,
            "starmoon page_0 bounds not natural 600x456");
        const auto bb = bc->bounds(), fb = filter->bounds(), cb = cineng->bounds(), ob = owned->bounds();
        check(bb.x - rb.x == 568 && bb.y - rb.y == 3 && bc->visible() && bc->image() != nullptr,
            "starmoon btn_close not aligned at (568,3) relative root");
        check(fb.x - rb.x == 225 && fb.y - rb.y == 36 && cb.x - rb.x == 519 && cb.y - rb.y == 36,
            "starmoon 拥有/赐能 positions mismatch native (225,36)/(519,36)");
        check(ob.x - fb.x == 36 && ob.y - fb.y == 4,
            "starmoon ownedStarCard offset relative 拥有 button changed");

        auto check_tab = [&](int sel, const char* msg) {
            dhsh::Widget* ts[] = {t0, t1, t2};
            dhsh::Widget* ps[] = {p0, p1, p2};
            bool ok = true;
            for (int i = 0; i < 3; ++i) {
                ok = ok && ps[i]->visible() == (i == sel)
                    && ts[i]->visible() == (i != sel)
                    && ts[i]->checked() == (i == sel);
            }
            check(ok, msg);
        };
        check_tab(0, "starmoon default tab 0 (星主附体/page_0) wrong");
        const dhsh::Image def_img = render_win(*win);
        save_shot("starmoon_before_raw", render_raw(src));
        save_shot("starmoon_after_default", def_img);

        click_widget(app, t1);
        check_tab(1, "starmoon switch to tab_1 (星主共鸣/page_1) failed");
        const dhsh::Image tab1_img = render_win(*win);
        check(tab1_img.rgba != def_img.rgba, "starmoon tab_1 frame did not change");
        save_shot("starmoon_switch_tab1_gongming", tab1_img);

        click_widget(app, t2);
        check_tab(2, "starmoon switch to tab_2 (雪莲花/page_2) failed");
        save_shot("starmoon_switch_tab2_xuelianhua", render_win(*win));

        click_widget(app, bc);
        check(!host.batch_panel_visible(src), "starmoon aligned btn_close click did not close");
        click_toolbar_target(app, tb, {src.c_str(), "barwnd_toolbar_starpalace", "barwnd_toolbar_starmoon"});
        check(host.batch_panel_visible(src) && root->bounds() == rb && bc->bounds() == bb
                && render_win(*win).rgba == def_img.rgba,
            "starmoon reopen did not restore identical default frame/geometry");
        std::cout << "FIX5_ITEM starmoon default page0, 3 tab mutex, close/拥有/赐能 align and reopen OK" << std::endl;
    }
}

void test_real_fix6_friend_local_rules(const std::string& shdata) {
    using Type = dhsh::WindowEvent::Type;
    const char* env_dir = std::getenv("DHSH_FIX6_EVIDENCE_DIR");
    const std::string ev_dir = env_dir != nullptr ? env_dir : "";

    const auto find_toolbar = [](RealAppChatFixture& app) -> dhsh::ScpWindow* {
        for (const auto& w : app.windows) {
            if (!w->widgets().empty() && w->widgets().front().name() == "barwnd_toolbar"
                && w->find_widget("barwnd_toolbar_task") != nullptr) {
                return w.get();
            }
        }
        return nullptr;
    };
    const auto click_toolbar_target = [&](RealAppChatFixture& app, dhsh::ScpWindow* toolbar,
        const char* main_btn) {
        const auto click_pt = [&](dhsh::LogicalPoint pt) {
            app.handle(mouse_event(Type::left_button_down, pt));
            app.handle(mouse_event(Type::left_button_up, pt));
        };
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        dhsh::Widget* main_w = toolbar->find_widget(main_btn);
        check(main_w != nullptr, "fix6 toolbar main button missing");
        dhsh::LogicalRect mb = main_w->hit_bounds();
        app.handle(mouse_event(Type::mouse_move, {mb.x + mb.width / 2, mb.y + mb.height / 2}));
        mb = main_w->hit_bounds();
        click_pt({mb.x + mb.width / 2, mb.y + mb.height / 2});
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
    };
    const auto render_win = [](dhsh::ScpWindow& win) {
        dhsh::SoftwareRenderer r(800, 600);
        win.render(r);
        return r.target();
    };
    const auto render_raw = [&](const std::string& path) {
        dhsh::PakResourceProvider raw_res(shdata, {"800config.pak", "config.pak", "ui.pak"});
        dhsh::MessageBus raw_bus;
        dhsh::ScpWindow raw(dhsh::ScpParser::load(raw_res, path), raw_res, raw_bus);
        raw.set_root_visible(true);
        return render_win(raw);
    };
    const auto click_widget = [&](RealAppChatFixture& app, dhsh::Widget* w) {
        check(w != nullptr && w->hit_bounds().width > 0, "fix6 click widget invalid");
        const auto b = w->hit_bounds();
        const dhsh::LogicalPoint pt{b.x + b.width / 2, b.y + b.height / 2};
        app.handle(mouse_event(Type::left_button_down, pt));
        app.handle(mouse_event(Type::left_button_up, pt));
    };
    const auto save_shot = [&](const std::string& name, const dhsh::Image& img) {
        if (!ev_dir.empty()) {
            save_bmp_evidence(ev_dir + "/" + name + ".bmp", img);
        }
    };
    const auto child_bar = [](dhsh::ScpWindow& win, int grp_idx, int bar_idx) -> dhsh::Widget* {
        dhsh::Widget* grp = win.find_widget("frdgrp" + std::to_string(grp_idx));
        if (grp == nullptr) return nullptr;
        const std::string target = "Friend_Grp" + std::to_string(bar_idx);
        for (const dhsh::ScpNode& child : grp->node().children) {
            if (child.property("NAME") != nullptr) {
                std::string nm = *child.property("NAME");
                if (nm.size() >= 2 && nm.front() == '"') nm = nm.substr(1, nm.size() - 2);
                if (nm == target) {
                    for (auto& w : win.widgets()) {
                        if (&w.node() == &child) return const_cast<dhsh::Widget*>(&w);
                    }
                }
            }
        }
        return nullptr;
    };
    const auto top_frdnum_btn = [](dhsh::ScpWindow& win) -> dhsh::Widget* {
        dhsh::Widget* sub = win.find_widget("Friend_sub");
        if (sub == nullptr) return nullptr;
        for (const dhsh::ScpNode& child : sub->node().children) {
            for (auto& w : win.widgets()) {
                if (&w.node() == &child && w.name() == "Friend_frdnum") {
                    return const_cast<dhsh::Widget*>(&w);
                }
            }
        }
        return nullptr;
    };

    const std::string src = "ui/friend/friend.scp";
    RealAppChatFixture app(shdata);
    dhsh::ScpWindow* tb = find_toolbar(app);
    click_toolbar_target(app, tb, "barwnd_toolbar_friend");
    auto& host = *app.main_panel_host;
    dhsh::ScpWindow* win = host.batch_panel_window(src);
    check(win != nullptr && host.batch_panel_visible(src), "fix6 friend open failed");

    auto* root = win->widget_at(0);
    auto* sub = win->find_widget("Friend_sub");
    auto* bl = win->find_widget("Friend_blacklist");
    auto* bl_tab = win->find_widget("Friend_sub_blacklist");
    auto* fr_tab = win->find_widget("Friend_blacklist_friend");
    auto* close_w = win->find_widget("Friend_sub_close");
    auto* def_bar = win->find_widget("Friend_DefBottomBar");
    auto* trust_bar = win->find_widget("Friend_TrustBottomBar");
    check(root && sub && bl && bl_tab && fr_tab && close_w && def_bar && trust_bar,
        "friend core widgets missing");
    const auto rb = root->bounds();

    auto check_default_friend_view = [&](const char* msg) {
        bool ok = sub->visible() && !bl->visible()
            && def_bar->visible() && !trust_bar->visible()
            && bl_tab->visible() && bl_tab->enabled() && !bl_tab->checked()
            && fr_tab->checked() && !fr_tab->enabled();
        for (int g = 1; g <= 5; ++g) {
            ok = ok && (win->find_widget("frdgrp" + std::to_string(g))->visible() == (g == 1));
        }
        check(ok, msg);
    };
    check_default_friend_view("friend default tab/group/bottom-bar visibility or LocalRadioGroup state wrong");

    auto* fg1 = child_bar(*win, 1, 1);
    auto* fg2 = child_bar(*win, 1, 2);
    auto* fg3 = child_bar(*win, 1, 3);
    auto* fg4 = child_bar(*win, 1, 4);
    auto* fg5 = child_bar(*win, 1, 5);
    auto* fnum = top_frdnum_btn(*win);
    check(fg1 && fg2 && fg3 && fg4 && fg5 && fnum, "friend direct bar buttons not found");
    const auto g1b = win->find_widget("frdgrp1")->bounds();
    check(g1b.x - rb.x == 0 && g1b.y - rb.y == 29 && g1b.width == 240 && g1b.height == 304,
        "friend frdgrp1 background draw offset/size not native (0,29) 240x304");
    check(fnum->bounds().x - rb.x == 10 && fnum->bounds().y - rb.y == 30
            && fnum->text() == "好友数量(0/120)",
        "friend top Friend_frdnum bar position or default text changed (must not fake 5/180)");
    check(fg1->text() == "好友分组1" && fg1->bounds().x - rb.x == 10 && fg1->bounds().y - rb.y == 50
            && fg2->text() == "好友分组2" && fg2->bounds().y - rb.y == 248
            && fg3->text() == "好友分组3" && fg3->bounds().y - rb.y == 268
            && fg4->text() == "陌生人" && fg4->bounds().y - rb.y == 288
            && fg5->text() == "信任伙伴" && fg5->bounds().y - rb.y == 308
            && fg1->text_centered(),
        "friend native group bar texts or positions mismatch haoyou.png layout");
    const auto clb = close_w->bounds();
    check(clb.x - rb.x == 209 && clb.y - rb.y == 3, "friend close button not at SCP (209,3)");

    save_shot("friend_before_raw", render_raw(src));
    const dhsh::Image def_img = render_win(*win);
    save_shot("friend_after_default", def_img);
    {
        const auto fb = fnum->bounds();
        int white_px = 0;
        for (int y = fb.y + 4; y < fb.y + fb.height - 4; ++y) {
            for (int x = fb.x + 20; x < fb.x + fb.width - 20; ++x) {
                if (x < 0 || y < 0 || x >= def_img.width || y >= def_img.height) continue;
                const std::size_t o = (static_cast<std::size_t>(y) * def_img.width + x) * 4;
                if (std::to_integer<int>(def_img.rgba[o]) > 225
                    && std::to_integer<int>(def_img.rgba[o + 1]) > 225
                    && std::to_integer<int>(def_img.rgba[o + 2]) > 225) {
                    ++white_px;
                }
            }
        }
        check(white_px >= 20, "friend top count bar text not visible above frdgrp1 bg");
    }

    // Group switch via existing SCP FSM_SHOW local messages (FSM_MOUSE_DOWN 1)
    click_widget(app, fg2);
    check(!win->find_widget("frdgrp1")->visible() && win->find_widget("frdgrp2")->visible()
            && !win->find_widget("frdgrp3")->visible() && def_bar->visible() && !trust_bar->visible(),
        "friend FSM_SHOW group 1 -> group 2 switch failed");
    save_shot("friend_group2_expanded", render_win(*win));

    click_widget(app, child_bar(*win, 2, 5));
    check(win->find_widget("frdgrp5")->visible() && !win->find_widget("frdgrp2")->visible()
            && !def_bar->visible() && trust_bar->visible(),
        "friend group 5 (信任伙伴) bottom bar swap via FSM_SHOW failed");
    save_shot("friend_group5_trust_expanded", render_win(*win));

    click_widget(app, child_bar(*win, 5, 1));
    check(win->find_widget("frdgrp1")->visible() && !win->find_widget("frdgrp5")->visible()
            && def_bar->visible() && !trust_bar->visible()
            && render_win(*win).rgba == def_img.rgba,
        "friend returning to group 1 did not restore default group frame");

    // Top tab switch via LocalRadioGroup -> friend_sync_tab
    click_widget(app, bl_tab);
    check(bl->visible() && !sub->visible() && bl_tab->checked() && !fr_tab->checked() && fr_tab->enabled(),
        "friend tab switch to 屏蔽 blacklist failed");
    save_shot("friend_tab_blacklist", render_win(*win));

    click_widget(app, fr_tab);
    check(sub->visible() && !bl->visible() && fr_tab->checked() && !bl_tab->checked() && bl_tab->enabled(),
        "friend tab switch back to 好友 failed");
    save_shot("friend_tab_back_friend", render_win(*win));

    // Leave in non-default tab/group state before closing to prove reopen resets defaults
    click_widget(app, bl_tab);
    check(bl->visible(), "friend pre-close blacklist switch failed");
    click_widget(app, win->find_widget("Friend_blacklist_close"));
    check(!host.batch_panel_visible(src), "friend blacklist close button failed");

    click_toolbar_target(app, tb, "barwnd_toolbar_friend");
    check(host.batch_panel_visible(src) && root->bounds() == rb
            && render_win(*win).rgba == def_img.rgba,
        "friend reopen did not restore identical default frame/geometry");
    save_shot("friend_reopen_default", render_win(*win));
    std::cout << "FIX6_ITEM friend native bars/text/color/offsets, FSM_SHOW groups, LocalRadioGroup tabs and reopen OK" << std::endl;
}

void test_real_fix7_team_local_preview(const std::string& shdata) {
    using Type = dhsh::WindowEvent::Type;
    const char* env_dir = std::getenv("DHSH_FIX7_EVIDENCE_DIR");
    const std::string ev_dir = env_dir != nullptr ? env_dir : "";

    const auto render_win = [](dhsh::ScpWindow& win) {
        dhsh::SoftwareRenderer r(800, 600);
        win.render(r);
        return r.target();
    };
    const auto render_raw = [&](const std::string& path) {
        dhsh::PakResourceProvider raw_res(shdata, {"800config.pak", "config.pak", "ui.pak"});
        dhsh::MessageBus raw_bus;
        dhsh::ScpWindow raw(dhsh::ScpParser::load(raw_res, path), raw_res, raw_bus);
        raw.set_root_visible(true);
        return render_win(raw);
    };
    const auto click_widget = [&](RealAppChatFixture& app, dhsh::Widget* w) {
        check(w != nullptr && w->hit_bounds().width > 0, "fix7 click widget invalid");
        const auto b = w->hit_bounds();
        const dhsh::LogicalPoint pt{b.x + b.width / 2, b.y + b.height / 2};
        app.handle(mouse_event(Type::left_button_down, pt));
        app.handle(mouse_event(Type::left_button_up, pt));
    };
    const auto click_named = [&](RealAppChatFixture& app, std::string_view name) {
        for (const auto& w : app.windows) {
            if (dhsh::Widget* widget = w->find_widget(name)) {
                click_widget(app, widget);
                return;
            }
        }
        check(false, "fix7 named widget not found for click");
    };
    const auto find_window_root = [](RealAppChatFixture& app, std::string_view root_name) -> dhsh::ScpWindow* {
        for (auto& w : app.windows) {
            if (!w->widgets().empty() && w->widget_at(0) != nullptr
                && w->widget_at(0)->name() == root_name) {
                return w.get();
            }
        }
        return nullptr;
    };
    const auto save_shot = [&](const std::string& name, const dhsh::Image& img) {
        if (!ev_dir.empty()) {
            save_bmp_evidence(ev_dir + "/" + name + ".bmp", img);
        }
    };

    RealAppChatFixture app(shdata);
    // Toolbar button barwnd_toolbar_team (CODE OnFindTeam) opens team preview.
    click_named(app, "barwnd_toolbar_team");
    dhsh::ScpWindow* map_win = find_window_root(app, "teamlist_map");
    check(map_win != nullptr && map_win->root_visible(), "fix7 toolbar did not open teamlist_map ungrouped window");
    check(real_app_widget(app, "team_worldteam") == nullptr
            && app.load_counts["ui/team/team_worldteam.scp"] == 0,
        "toolbar still loaded legacy team_worldteam.scp");

    auto* map_root = map_win->widget_at(0);
    const auto mrb = map_root->bounds();
    auto* m_create = map_win->find_widget("teamlist_nearby_create");
    auto* m_apply = map_win->find_widget("teamlist_nearby_apply");
    auto* m_invite = map_win->find_widget("teamlist_nearby_invite");
    auto* m_close = map_win->find_widget("teamlist_map_close");
    check(m_create && m_apply && m_invite && m_close, "ungrouped map buttons missing");
    check(m_create->visible() && m_apply->visible() && m_invite->visible()
            && m_create->bounds().x - mrb.x == 57 && m_create->bounds().y - mrb.y == 364
            && m_apply->bounds().x - mrb.x == 139 && m_apply->bounds().y - mrb.y == 364
            && m_invite->bounds().x - mrb.x == 221 && m_invite->bounds().y - mrb.y == 364
            && m_close->bounds().x - mrb.x == 307 && m_close->bounds().y - mrb.y == 3
            && map_root->bounds().width == 344 && map_root->bounds().height == 400,
        "ungrouped teamlist_map default 3-button/close positions mismatch native/team.png TR");

    save_shot("team_map_before_raw", render_raw("ui/team/teamlist_map.scp"));
    const dhsh::Image ungrouped_def = render_win(*map_win);
    save_shot("team_ungrouped_default", ungrouped_def);

    // Local Create Team switches to grouped preview and hides ungrouped window.
    click_widget(app, m_create);
    dhsh::ScpWindow* cap_win = find_window_root(app, "teamlist_captain");
    check(cap_win != nullptr && cap_win->root_visible() && !map_win->root_visible(),
        "local create team did not switch map -> captain or windows stacked");
    auto* cap_root = cap_win->widget_at(0);
    const auto crb = cap_root->bounds();
    auto* main_page = cap_win->find_widget("teamlist_main");
    auto* near_page = cap_win->find_widget("teamlist_nearby");
    auto* t_nearby = cap_win->find_widget("teamlist_showplayerlist");
    auto* t_member = cap_win->find_widget("teamlist_showmember");
    auto* exalt = cap_win->find_widget("exalt_Btn");
    auto* kickout = cap_win->find_widget("kickout_Btn");
    auto* disband = cap_win->find_widget("disband_Btn");
    auto* setarray = cap_win->find_widget("setarray_Btn");
    check(main_page && near_page && t_nearby && t_member && exalt && kickout && disband && setarray,
        "captain subpages/tabs/buttons missing");
    check(main_page->visible() && !near_page->visible()
            && t_member->checked() && !t_member->enabled() && t_nearby->enabled() && !t_nearby->checked(),
        "grouped default subpage not native teamlist_main (队伍成员)");
    check(cap_win->find_widget("asklist_Btn") == nullptr
            && exalt->visible() && kickout->visible() && disband->visible() && setarray->visible(),
        "captain bottom buttons default visibility wrong");
    check(exalt->bounds().x - crb.x == 66 && exalt->bounds().y - crb.y == 360
            && kickout->bounds().x - crb.x == 145 && kickout->bounds().y - crb.y == 360
            && disband->bounds().x - crb.x == 224 && disband->bounds().y - crb.y == 360
            && setarray->bounds().x - crb.x == 176 && setarray->bounds().y - crb.y == 322,
        "captain bottom button positions mismatch team.png BL");
    const dhsh::Image cap_def_img = render_win(*cap_win);
    save_shot("team_grouped_default_member", cap_def_img);

    // Switch to 附近玩家 via OnShowPlayerList semantics (teamlist_showplayerlist button).
    click_widget(app, t_nearby);
    check(near_page->visible() && !main_page->visible()
            && t_nearby->checked() && !t_nearby->enabled() && t_member->visible() && t_member->enabled() && !t_member->checked()
            && !map_win->root_visible(),
        "grouped switch to 附近玩家 (OnShowPlayerList) failed");
    auto* c_create = cap_win->find_widget("teamlist_nearby_create");
    auto* c_invite = cap_win->find_widget("teamlist_nearby_invite");
    check(c_create && c_invite && c_invite->visible()
            && c_create->bounds().x - crb.x == 74 && c_create->bounds().y - crb.y == 364
            && c_invite->bounds().x - crb.x == 203 && c_invite->bounds().y - crb.y == 364
            && !c_create->enabled(),
        "captain teamlist_nearby 2-button positions/ENABLE=0 mismatch team.png TL");
    save_shot("team_grouped_tab_nearby", render_win(*cap_win));

    // Switch back to 队伍成员 via OnShowTeamInfo semantics (teamlist_showmember button).
    click_widget(app, t_member);
    app.handle(mouse_event(Type::mouse_move, {5, 5}));
    check(main_page->visible() && !near_page->visible() && t_member->checked()
            && render_win(*cap_win).rgba == cap_def_img.rgba,
        "grouped switch back to 队伍成员 (OnShowTeamInfo) did not restore default member page");

    // Local disband returns to ungrouped preview (no network, no member injection).
    click_widget(app, disband);
    app.handle(mouse_event(Type::mouse_move, {5, 5}));
    check(!cap_win->root_visible() && map_win->root_visible()
            && render_win(*map_win).rgba == ungrouped_def.rgba,
        "local disband did not restore ungrouped nearby default preview");
    save_shot("team_after_disband_ungrouped", render_win(*map_win));

    // Enter grouped again and close via captain internal give_close (SCP SHOWHIDE).
    click_widget(app, m_create);
    check(cap_win->root_visible() && !map_win->root_visible(), "second create switch failed");
    click_widget(app, cap_win->find_widget("give_close"));
    check(!cap_win->root_visible() && !map_win->root_visible(),
        "captain give_close internal SHOWHIDE did not close window");

    // Toolbar reopen after close restores default ungrouped state (native default).
    click_named(app, "barwnd_toolbar_team");
    app.handle(mouse_event(Type::mouse_move, {5, 5}));
    check(map_win->root_visible() && !cap_win->root_visible()
            && render_win(*map_win).rgba == ungrouped_def.rgba
            && map_root->bounds() == mrb,
        "toolbar reopen after close did not restore default ungrouped state");
    save_shot("team_reopen_default_ungrouped", render_win(*map_win));

    // Ungrouped internal close teamlist_map_close (OnClose) then toolbar reopen.
    click_widget(app, m_close);
    check(!map_win->root_visible(), "teamlist_map_close internal close failed");
    click_named(app, "barwnd_toolbar_team");
    app.handle(mouse_event(Type::mouse_move, {5, 5}));
    check(map_win->root_visible() && !cap_win->root_visible()
            && render_win(*map_win).rgba == ungrouped_def.rgba,
        "toolbar reopen after map close failed to restore default");

    // Toolbar click while open toggles closed (and closes again cleanly for next tests).
    click_named(app, "barwnd_toolbar_team");
    check(!map_win->root_visible() && !cap_win->root_visible(),
        "toolbar click while open did not toggle team preview closed");

    std::cout << "FIX7_ITEM team ungrouped default, local create/grouped, OnShowPlayerList/OnShowTeamInfo tabs, local disband, closes and reopen OK" << std::endl;
}

} // namespace


void test_real_fix8_legend_static_preview(const std::string& shdata) {
    using Type = dhsh::WindowEvent::Type;
    const char* env_dir = std::getenv("DHSH_FIX8_EVIDENCE_DIR");
    const std::string ev_dir = env_dir != nullptr ? env_dir : "";

    const auto find_toolbar = [](RealAppChatFixture& app) -> dhsh::ScpWindow* {
        for (const auto& w : app.windows) {
            if (!w->widgets().empty() && w->widgets().front().name() == "barwnd_toolbar"
                && w->find_widget("barwnd_toolbar_task") != nullptr) {
                return w.get();
            }
        }
        return nullptr;
    };
    const auto click_toolbar_target = [&](RealAppChatFixture& app, dhsh::ScpWindow* toolbar,
        const char* main_btn, const char* sub_btn) {
        const auto click_pt = [&](dhsh::LogicalPoint pt) {
            app.handle(mouse_event(Type::left_button_down, pt));
            app.handle(mouse_event(Type::left_button_up, pt));
        };
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        dhsh::Widget* main_w = toolbar->find_widget(main_btn);
        check(main_w != nullptr, "fix8 toolbar main button missing");
        dhsh::LogicalRect mb = main_w->hit_bounds();
        app.handle(mouse_event(Type::mouse_move, {mb.x + mb.width / 2, mb.y + mb.height / 2}));
        dhsh::Widget* child = toolbar->find_widget(sub_btn);
        check(child != nullptr && child->visible(), "fix8 submenu button not visible");
        dhsh::LogicalRect cb = child->hit_bounds();
        dhsh::LogicalPoint cp{cb.x + cb.width / 2, cb.y + cb.height / 2};
        app.handle(mouse_event(Type::mouse_move, cp));
        cb = child->hit_bounds();
        cp = {cb.x + cb.width / 2, cb.y + cb.height / 2};
        click_pt(cp);
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
    };
    const auto render_win = [](dhsh::ScpWindow& win) {
        dhsh::SoftwareRenderer r(800, 600);
        win.render(r);
        return r.target();
    };
    const auto render_raw = [&](const std::string& path) {
        dhsh::PakResourceProvider raw_res(shdata, {"800config.pak", "config.pak", "ui.pak"});
        dhsh::MessageBus raw_bus;
        dhsh::ScpWindow raw(dhsh::ScpParser::load(raw_res, path), raw_res, raw_bus);
        raw.set_root_visible(true);
        return render_win(raw);
    };
    const auto click_widget = [&](RealAppChatFixture& app, dhsh::Widget* w) {
        check(w != nullptr && w->hit_bounds().width > 0, "fix8 click widget invalid");
        const auto b = w->hit_bounds();
        const dhsh::LogicalPoint pt{b.x + b.width / 2, b.y + b.height / 2};
        app.handle(mouse_event(Type::left_button_down, pt));
        app.handle(mouse_event(Type::left_button_up, pt));
    };
    const auto save_shot = [&](const std::string& name, const dhsh::Image& img) {
        if (!ev_dir.empty()) {
            save_bmp_evidence(ev_dir + "/" + name + ".bmp", img);
        }
    };

    const char* src = "ui/stargod/Legend.scp";
    RealAppChatFixture app(shdata);
    dhsh::ScpWindow* tb = find_toolbar(app);
    check(tb != nullptr, "fix8 toolbar window missing");
    click_toolbar_target(app, tb, "barwnd_toolbar_starpalace", "barwnd_toolbar_starlegend");
    auto& host = *app.main_panel_host;
    dhsh::ScpWindow* win = host.batch_panel_window(src);
    check(win != nullptr && host.batch_panel_visible(src), "fix8 starlegend open failed");

    auto* root = win->widget_at(0);
    check(root != nullptr && root->image() != nullptr
            && root->image()->width == 480 && root->image()->height == 352,
        "fix8 legend root skin must be 480x352 LegendBG0");
    const dhsh::LogicalRect rb = root->bounds();
    std::cout << "FIX8_ROOT_POS key=win x=" << rb.x << " y=" << rb.y << std::endl;
    save_shot("legend_before_raw", render_raw(src));
    std::cout << "FIX8_ROOT_POS key=win_after_raw x=" << win->widget_at(0)->bounds().x
              << " y=" << win->widget_at(0)->bounds().y << std::endl;

    const int exp_pos[7][2] = {{70, 141}, {84, 223}, {145, 86}, {184, 158},
        {210, 223}, {285, 209}, {317, 163}};
    const int exp_line[6][4] = {{87, 155, 20, 90}, {102, 175, 105, 74},
        {160, 100, 49, 81}, {201, 178, 31, 80}, {229, 226, 76, 31}, {298, 178, 44, 58}};
    static const char* const line_names[6] = {
        "WndPhaseLine01", "WndPhaseLine12", "WndPhaseLine23",
        "WndPhaseLine34", "WndPhaseLine45", "WndPhaseLine56"};
    for (int i = 0; i < 7; ++i) {
        dhsh::Widget* w = win->find_widget("WndPhase" + std::to_string(i));
        check(w != nullptr && w->visible() && w->image() != nullptr
                && w->image()->width == 48 && w->image()->height == 48
                && w->bounds().x - rb.x == exp_pos[i][0]
                && w->bounds().y - rb.y == exp_pos[i][1]
                && w->bounds().width == 40 && w->bounds().height == 40,
            "fix8 phase node default CSV rect or x0 skin mismatch");
    }
    for (int j = 0; j < 6; ++j) {
        dhsh::Widget* l = win->find_widget(line_names[j]);
        check(l != nullptr && !l->visible()
                && l->bounds().x - rb.x == exp_line[j][0]
                && l->bounds().y - rb.y == exp_line[j][1]
                && l->bounds().width == exp_line[j][2]
                && l->bounds().height == exp_line[j][3],
            "fix8 phase line default CSV rect or hidden state mismatch");
    }
    dhsh::Widget* anim = win->find_widget("WndAnim");
    check(anim != nullptr && !anim->visible(), "fix8 WndAnim must be hidden by default");

    app.handle(mouse_event(Type::mouse_move, {5, 5}));
    const dhsh::Image def_img = render_win(*win);
    save_shot("legend_after_default", def_img);

    // Local phase preview: clicking WndPhase0 and WndPhase1 activates native
    // state-2 preview skins for phases 0/1 and shows native lines 0 and 1.
    click_widget(app, win->find_widget("WndPhase0"));
    click_widget(app, win->find_widget("WndPhase1"));
    app.handle(mouse_event(Type::mouse_move, {5, 5}));
    dhsh::Widget* l0 = win->find_widget(line_names[0]);
    dhsh::Widget* l1 = win->find_widget(line_names[1]);
    dhsh::Widget* l2 = win->find_widget(line_names[2]);
    check(l0 != nullptr && l1 != nullptr && l2 != nullptr
            && l0->visible() && l1->visible() && !l2->visible(),
        "fix8 phase line preview visibility mismatch after clicking phase 0/1");
    dhsh::Widget* p0 = win->find_widget("WndPhase0");
    dhsh::Widget* p1 = win->find_widget("WndPhase1");
    dhsh::Widget* p2 = win->find_widget("WndPhase2");
    check(p0->image() != nullptr && p0->image()->width == 40
            && p1->image() != nullptr && p1->image()->width == 40
            && p2->image() != nullptr && p2->image()->width == 48,
        "fix8 active preview skins did not switch to Phase40 1..7 icons");
    const dhsh::Image line_img = render_win(*win);
    check(line_img.rgba != def_img.rgba, "fix8 active preview render unchanged");
    save_shot("legend_after_phase_lines", line_img);

    // Internal close button (unnamed close3 at 445,3) then toolbar reopen.
    const std::vector<dhsh::LogicalRect> closes = host.batch_close_rects(src);
    check(!closes.empty(), "fix8 legend internal close rect missing");
    const dhsh::LogicalPoint cpt{closes.front().x + closes.front().width / 2,
        closes.front().y + closes.front().height / 2};
    app.handle(mouse_event(Type::left_button_down, cpt));
    app.handle(mouse_event(Type::left_button_up, cpt));
    check(!host.batch_panel_visible(src), "fix8 internal close did not hide starlegend");
    click_toolbar_target(app, tb, "barwnd_toolbar_starpalace", "barwnd_toolbar_starlegend");
    check(host.batch_panel_visible(src) && host.batch_panel_window(src) == win,
        "fix8 starlegend reopen failed or instance changed");
    app.handle(mouse_event(Type::mouse_move, {5, 5}));
    const dhsh::Image reopen_img = render_win(*win);
    check(!l0->visible() && !l1->visible() && p0->image() != nullptr
            && p0->image()->width == 48 && reopen_img.rgba == def_img.rgba,
        "fix8 legend reopen did not restore identical default state and pixels");
    save_shot("legend_reopen_default", reopen_img);
    std::cout << "FIX8_ITEM legend native LegendBG0, 7 phase CSV rects/skins, 6 PhaseLine rects/visibility, phase preview and reopen OK" << std::endl;
}


void test_real_fix9_shop_radio_and_xingpan_alignment(const std::string& shdata) {
    using Type = dhsh::WindowEvent::Type;
    const char* env_dir = std::getenv("DHSH_FIX9_EVIDENCE_DIR");
    const std::string ev_dir = env_dir != nullptr ? env_dir : "";

    const auto find_toolbar = [](RealAppChatFixture& app) -> dhsh::ScpWindow* {
        for (const auto& w : app.windows) {
            if (!w->widgets().empty() && w->widgets().front().name() == "barwnd_toolbar"
                && w->find_widget("barwnd_toolbar_task") != nullptr) {
                return w.get();
            }
        }
        return nullptr;
    };
    const auto click_toolbar_target = [&](RealAppChatFixture& app, dhsh::ScpWindow* toolbar,
        const char* main_btn, const char* sub_btn) {
        const auto click_pt = [&](dhsh::LogicalPoint pt) {
            app.handle(mouse_event(Type::left_button_down, pt));
            app.handle(mouse_event(Type::left_button_up, pt));
        };
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        dhsh::Widget* main_w = toolbar->find_widget(main_btn);
        check(main_w != nullptr, "fix9 toolbar main button missing");
        dhsh::LogicalRect mb = main_w->hit_bounds();
        app.handle(mouse_event(Type::mouse_move, {mb.x + mb.width / 2, mb.y + mb.height / 2}));
        if (sub_btn != nullptr) {
            dhsh::Widget* child = toolbar->find_widget(sub_btn);
            check(child != nullptr && child->visible(), "fix9 submenu button not visible");
            dhsh::LogicalRect cb = child->hit_bounds();
            dhsh::LogicalPoint cp{cb.x + cb.width / 2, cb.y + cb.height / 2};
            app.handle(mouse_event(Type::mouse_move, cp));
            cb = child->hit_bounds();
            cp = {cb.x + cb.width / 2, cb.y + cb.height / 2};
            click_pt(cp);
        } else {
            mb = main_w->hit_bounds();
            click_pt({mb.x + mb.width / 2, mb.y + mb.height / 2});
        }
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
    };
    const auto render_win = [](dhsh::ScpWindow& win) {
        dhsh::SoftwareRenderer r(800, 600);
        win.render(r);
        return r.target();
    };
    const auto click_widget = [&](RealAppChatFixture& app, dhsh::Widget* w) {
        check(w != nullptr && w->hit_bounds().width > 0, "fix9 click widget invalid");
        const auto b = w->hit_bounds();
        const dhsh::LogicalPoint pt{b.x + b.width / 2, b.y + b.height / 2};
        app.handle(mouse_event(Type::left_button_down, pt));
        app.handle(mouse_event(Type::left_button_up, pt));
    };
    const auto click_point = [&](RealAppChatFixture& app, dhsh::LogicalPoint pt) {
        app.handle(mouse_event(Type::left_button_down, pt));
        app.handle(mouse_event(Type::left_button_up, pt));
    };
    const auto save_shot = [&](const std::string& name, const dhsh::Image& img) {
        if (!ev_dir.empty()) {
            save_bmp_evidence(ev_dir + "/" + name + ".bmp", img);
        }
    };
    const auto check_rel_rect = [](const dhsh::Widget* w, const dhsh::LogicalRect& root_b,
        int x, int y, int width, int height, const char* what) {
        check(w != nullptr, what);
        const dhsh::LogicalRect b = w->bounds();
        check(b.x - root_b.x == x && b.y - root_b.y == y
                && b.width == width && b.height == height, what);
    };

    // ---------- 1. Shop gold/silver strip vs radio circle native alignment ----------
    {
        const char* src = "ui/ib/ib_main3.scp";
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* tb = find_toolbar(app);
        click_toolbar_target(app, tb, "barwnd_toolbar_shop", nullptr);
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window(src);
        check(win != nullptr && host.batch_panel_visible(src), "fix9 shop open failed");
        const dhsh::LogicalRect rb = win->widget_at(0)->bounds();

        const auto check_shop_geom = [&](const char* label) {
            check_rel_rect(win->find_widget("ib_main_rg_gold"), rb, 155, 508, 16, 16, label);
            check_rel_rect(win->find_widget("ib_main_rg_silver"), rb, 155, 533, 16, 16, label);
            check_rel_rect(win->find_widget("ib_main_goldbg_gold"), rb, 170, 505, 152, 24, label);
            check_rel_rect(win->find_widget("ib_main_goldbg_silver"), rb, 170, 529, 152, 24, label);
        };
        check_shop_geom("shop initial native circle/strip offsets mismatch");
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        const dhsh::Image shop_def = render_win(*win);
        save_shot("shop_after_default", shop_def);

        // Click silver radio circle center (physical-equivalent input path via app.handle)
        dhsh::Widget* silver = win->find_widget("ib_main_rg_silver");
        const dhsh::LogicalRect sb = silver->hit_bounds();
        click_point(app, {sb.x + sb.width / 2, sb.y + sb.height / 2});
        check(silver->checked() && !win->find_widget("ib_main_rg_gold")->checked(),
            "fix9 silver circle click did not check silver");
        check_shop_geom("shop strip/circle moved after silver click");
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        const dhsh::Image shop_sil = render_win(*win);
        check(shop_sil.rgba != shop_def.rgba, "fix9 silver radio skin did not change pixels");
        save_shot("shop_after_silver_select", shop_sil);
        click_widget(app, win->find_widget("ib_main_rg_gold"));
        check(win->find_widget("ib_main_rg_gold")->checked(), "fix9 gold reselect failed");

        // Top-3 switches: tab1=0 and tab1=1 keep aligned, tab1=2 hides group, back to tab1=0 unchanged
        click_widget(app, win->find_widget("ib_main_vip"));
        check(win->find_widget("ib_main_tab2grp2")->visible()
                && win->find_widget("ib_main_goldbg")->visible(),
            "fix9 shop VIP tab should show gold/silver group");
        check_shop_geom("shop VIP tab strip/circle geometry drifted");
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        save_shot("shop_after_top_vip", render_win(*win));

        click_widget(app, win->find_widget("ib_main_bindyb"));
        check(!win->find_widget("ib_main_goldbg")->visible()
                && win->find_widget("ib_main_bindYBbg")->visible(),
            "fix9 shop bind-yb tab visibility mismatch");
        save_shot("shop_after_top_bind", render_win(*win));

        click_widget(app, win->find_widget("ib_main_gold"));
        check(win->find_widget("ib_main_goldbg")->visible(), "fix9 shop back to top0 goldbg not visible");
        check_shop_geom("shop back to top0 strip/circle geometry drifted");
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        check(render_win(*win).rgba == shop_def.rgba, "fix9 shop after tab roundtrip differs from default");

        // Internal close and toolbar reopen
        const auto closes = host.batch_close_rects(src);
        check(!closes.empty(), "fix9 shop close rect missing");
        click_point(app, {closes.front().x + closes.front().width / 2,
                          closes.front().y + closes.front().height / 2});
        check(!host.batch_panel_visible(src), "fix9 shop internal close failed");
        click_toolbar_target(app, tb, "barwnd_toolbar_shop", nullptr);
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        check(host.batch_panel_visible(src) && render_win(*win).rgba == shop_def.rgba,
            "fix9 shop reopen pixel drift");
        save_shot("shop_reopen_default", render_win(*win));
        click_point(app, {closes.front().x + closes.front().width / 2,
                          closes.front().y + closes.front().height / 2});
        check(!host.batch_panel_visible(src), "fix9 shop second close failed");
        std::cout << "FIX9_ITEM shop circle/strip native header alignment, silver click, top3 visibility and reopen OK" << std::endl;
    }

    // ---------- 2. Xingpan root-level close + right 3 tabs alignment ----------
    {
        const char* src = "ui/xingpan/xingpan.scp";
        RealAppChatFixture app(shdata);
        dhsh::ScpWindow* tb = find_toolbar(app);
        click_toolbar_target(app, tb, "barwnd_toolbar_starpalace", "barwnd_toolbar_xingpan");
        auto& host = *app.main_panel_host;
        dhsh::ScpWindow* win = host.batch_panel_window(src);
        check(win != nullptr && host.batch_panel_visible(src), "fix9 xingpan open failed");
        const dhsh::LogicalRect rb = win->widget_at(0)->bounds();

        const auto check_xp_geom = [&](const char* label) {
            check_rel_rect(win->find_widget("btn_Close"), rb, 534, 40, 32, 48, label);
            check_rel_rect(win->find_widget("btn_title_xingpan"), rb, 534, 70, 32, 88, label);
            check_rel_rect(win->find_widget("btn_title_xingyuan"), rb, 534, 158, 32, 88, label);
            check_rel_rect(win->find_widget("btn_title_TJ"), rb, 534, 246, 32, 88, label);
            // Visible close X is 32x32 TGA at bounds origin; its center must be in hit_bounds.
            const dhsh::Widget* cl = win->find_widget("btn_Close");
            const dhsh::LogicalPoint icon_center{cl->bounds().x + 16, cl->bounds().y + 16};
            check(cl->hit_bounds().contains(icon_center),
                "xingpan visible close X center outside hit_bounds");
        };
        check_xp_geom("xingpan initial root-level button native alignment mismatch");
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        const dhsh::Image xp_def = render_win(*win);
        save_shot("xingpan_after_default", xp_def);

        // Three right tabs via their hit_bounds centers
        click_widget(app, win->find_widget("btn_title_xingyuan"));
        check(win->find_widget("bg_xingyuan")->visible() && win->find_widget("bg_xingtu")->visible()
                && !win->find_widget("bg_xingpan")->visible(),
            "fix9 xingpan page 2 visibility wrong");
        check_xp_geom("xingpan page 2 button positions drifted");
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        save_shot("xingpan_page2", render_win(*win));

        click_widget(app, win->find_widget("btn_title_TJ"));
        check(win->find_widget("bg_tujian")->visible() && !win->find_widget("bg_xingtu")->visible()
                && !win->find_widget("bg_xingpan")->visible() && !win->find_widget("bg_xingyuan")->visible(),
            "fix9 xingpan page 3 visibility wrong");
        check_xp_geom("xingpan page 3 button positions drifted");
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        save_shot("xingpan_page3", render_win(*win));

        // Close on page 3 using visible close X icon center point, then toolbar reopen
        const dhsh::Widget* cl = win->find_widget("btn_Close");
        click_point(app, {cl->bounds().x + 16, cl->bounds().y + 16});
        check(!host.batch_panel_visible(src), "fix9 xingpan close via visible X center failed");
        click_toolbar_target(app, tb, "barwnd_toolbar_starpalace", "barwnd_toolbar_xingpan");
        app.handle(mouse_event(Type::mouse_move, {5, 5}));
        check_xp_geom("xingpan reopen button positions drifted");
        check(render_win(*win).rgba == xp_def.rgba,
            "fix9 xingpan reopen default pixels differ");
        save_shot("xingpan_reopen_default", render_win(*win));
        click_point(app, {cl->bounds().x + 16, cl->bounds().y + 16});
        check(!host.batch_panel_visible(src), "fix9 xingpan final close failed");
        std::cout << "FIX9_ITEM xingpan right 3 tabs and close native alignment, 3 page switches, X hit and reopen OK" << std::endl;
    }
}

int main(int argc, char** argv) {
    std::vector<std::pair<std::string, std::function<void()>>> tests = {
        {"parser tree, encoding, includes and conditionals", test_parser_tree_encoding_and_conditionals},
        {"widget resources, rendering and coordinates", test_widgets_resources_render_and_coordinates},
        {"message dispatch and map input isolation", test_message_dispatch_and_input_isolation},
        {"duplicate visible button layout is unsupported", test_duplicate_visible_button_layout_is_unsupported},
        {"parser input, depth and node budgets", test_parser_input_depth_and_node_budgets},
        {"safe include expansion", test_safe_include_expansion},
        {"external FILE reference nodes are self closing", test_external_file_reference_nodes_are_self_closing},
        {"hidden ancestor and LEFTTOP layout diagnostics", test_layout_diagnostics_hidden_ancestor_and_lefttop},
        {"compound local messages, trigger values and MSG_* keys", test_local_compound_messages_and_mouse_trigger_values},
        {"CHECKBOX and TWOSTBTN four-state rendering and messages", test_checkbox_states_render_and_messages},
        {"TWOSTBTN scroll thumb routes to owning LISTVIEWEX", test_twostbtn_scroll_thumb_routes_to_listview},
        {"window budget and invalid layout subtree", test_window_budget_and_invalid_layout_subtree},
        {"text clipping and pixel budget", test_text_is_clipped_and_pixel_bounded},
        {"bounded reentrant dispatch", test_reentrant_dispatch_is_bounded},
        {"callback destroys window during dispatch", test_callback_can_destroy_window_during_dispatch},
        {"dynamic UI regions and press state", test_map_input_uses_dynamic_regions_and_ui_press_state},
        {"App callback clears a window slot", test_app_callback_can_clear_window_slot},
        {"Widget rejects null before initialization", test_widget_rejects_null_before_initialization},
        {"SCP stage diagnostics cover parser and window", test_scp_stage_diagnostics_cover_parser_and_window},
        {"child visibility survives widget vector growth", test_children_inherit_visibility_across_widget_vector_growth},
        {"chatmain declarations build supported widgets", test_chatmain_declarations_build_supported_widgets},
        {"chatmain message names cover input, list and paging", test_chatmain_message_names_cover_input_list_and_paging},
        {"chatmain paging buttons and right click dispatch by button", test_chatmain_paging_buttons_and_right_click_dispatch_by_button},
        {"richedit focus, editing, keys and input isolation", test_richedit_focus_editing_keys_and_input_isolation},
        {"richedit ime composition commit and cancel", test_richedit_ime_composition_commit_and_cancel},
        {"richedit max length and enter does not fake send", test_richedit_max_length_and_enter_does_not_fake_send},
        {"combobox items, selection, dropdown and enable", test_combobox_items_selection_dropdown_and_enable},
        {"disabled richedit declared with ENABLE=0 ignores input", test_disabled_richedit_declared_with_enable_zero_ignores_input},
        {"widget set_enabled toggles richedit and combo live", test_widget_set_enabled_toggles_richedit_and_combo_live},
        {"listview rows wrap channel colors and item links", test_listview_rows_wrap_channel_colors_and_item_links},
        {"listview scroll wheel drag range and right click", test_listview_scroll_wheel_drag_range_and_right_click},
        {"listview shares chat model read only", test_listview_shares_chat_model_read_only},
        {"win32 window emits utf8 text and ime boundaries", test_win32_window_emits_utf8_text_and_ime_boundaries},
        {"chat main layout matches native geometry at 549x590", test_chat_main_layout_matches_native_geometry_at_549x590},
        {"chat main layout second size proves absolute rows", test_chat_main_layout_second_size_proves_absolute_rows},
        {"chat window native layout skin frame and close behavior", test_chat_window_native_layout_skin_frame_and_close_behavior},
        {"chat window resize recomputes absolute layout", test_chat_window_resize_recomputes_absolute_layout},
        {"chat window shares model and filter preserves history", test_chat_window_shares_model_and_filter_preserves_history},
        {"chat window pause appends without jump and resume returns", test_chat_window_pause_appends_without_jump_and_resume_returns},
        {"chat window auto scroll reaches bottom past range span", test_chat_window_auto_scroll_reaches_bottom_past_range_span},
        {"chat window up button leaves bottom by one row", test_chat_window_up_button_leaves_bottom_by_one_row},
        {"chat window wheel steps one row off the bottom", test_chat_window_wheel_steps_one_row_off_the_bottom},
        {"chat window repeated paging steps one row", test_chat_window_repeated_paging_steps_one_row},
        {"chat window input enters through the single sink without fake success", test_chat_window_input_enters_through_the_single_sink_without_fake_success},
        {"chat window switch button toggles attached without new window", test_chat_window_switch_button_toggles_attached_without_new_window},
        {"chat window host toggle is idempotent and leaks no window", test_chat_window_host_toggle_is_idempotent_and_leaks_no_window},
        {"chat window hide show keeps runtime state", test_chat_window_hide_show_keeps_runtime_state},
        {"chatmain hidden subtree loads images when shown", test_chatmain_hidden_subtree_loads_images_when_shown},
        {"listview rows rebase into view when scrolled", test_listview_rows_rebase_into_view_when_scrolled},
        {"listview first row clamps to last visible page", test_listview_first_row_clamps_to_last_visible_page},
        {"chat window physical enter sequence leaves edit empty", test_chat_window_physical_enter_sequence_leaves_edit_empty},
        {"main chat bar enter sends through sink and clears", test_main_chat_bar_enter_sends_through_sink_and_clears},
        {"original runtime default text is small native font", test_original_runtime_default_text_is_small_native_font},
        {"original runtime TXTLIST rows are bottom anchored", test_original_runtime_txtlist_rows_are_bottom_anchored},
        {"main chat bar channel combo physical click", test_main_chat_bar_channel_combo_physical_click},
        {"main chat bar physical enter sequence leaves edit empty", test_main_chat_bar_physical_enter_sequence_leaves_edit_empty},
        {"win32 window filters control character text", test_win32_window_filters_control_character_text},
        {"generic button visual states and cross-window hover", test_generic_button_visual_states_and_cross_window_hover},
        {"TXTLIST font metrics, native skin and hit geometry", test_txtlist_font_metrics_native_skin_and_hit_geometry},
        {"SHOWHIDE toggles target without revealing hidden descendants", test_showhide_toggles_target_without_revealing_hidden_descendants},
        {"chat host restores embedded chat from real buttons", test_chat_host_restores_embedded_chat_from_real_buttons},
        {"main bar preview invalidates visible detached window", test_main_bar_preview_invalidates_visible_detached_window},
        {"main chat bar offline preview uses real Enter path", test_main_chat_bar_offline_preview_uses_real_enter_path},
        {"detached chat offline preview uses real Enter path", test_detached_chat_offline_preview_uses_real_enter_path},
        {"toolbar hover zoom layout formula", test_toolbar_hover_zoom_layout_formula},
        {"hover tooltip renders multiline and color prefix", test_hover_tooltip_renders_multiline_and_color_prefix},
        {"IMGLIST grid selection, messages and selection skin", test_imglist_grid_selection_and_item_messages},
        {"IMGLIST scroll modes, blank policy and hover tips", test_imglist_scroll_modes_and_hover_tips},
        {"LISTVIEW columns selection messages and scroll", test_listview_columns_selection_messages_and_scroll},
        {"TXTList static selection and messages", test_txtlist_static_selection_and_messages},
        {"RICHTEXT markup links and scroll", test_richtext_markup_links_and_scroll},
        {"TREEVIEW expand select and MSGMASK", test_treeview_expand_select_and_msg_mask},
        {"RADIOGROUP mutex NEEDONE and messages", test_radiogroup_mutex_needone_and_messages},
        {"SCROLL range buttons drag wheel and FSM_SCROLL", test_scroll_range_buttons_drag_wheel_messages},
        {"SCROLL linked list auto-hide and ListViewEx guard", test_scroll_linked_list_autohide_and_listviewex_guard},
        {"RATEBAR proportional render states and messages", test_ratebar_render_states_and_messages},
        {"SPIN buttons limits SHOWMODE and messages", test_spin_buttons_limits_format_and_messages},
        {"numeric #define macro messages and legal overlap Z-order", test_macro_messages_and_legal_overlap_zorder},
        {"batch panel host synthetic instances, TRANSMSG and local FSM_SHOW", test_batch_panel_host_synthetic_instances_and_hit_rules},
        {"CANDRAG subtree window drag and input capture", test_candrag_subtree_window_drag},
        {"LocalRadioGroup styles, by-code scope and local states", test_local_radio_group_styles_and_scoping},
        {"LocalRadioGroup on_changed callback and centered text", test_local_radio_on_changed_and_centered_text},
    };
    if (argc == 3 && std::string_view(argv[1]) == "--real") {
        const std::string shdata = argv[2];
        tests.emplace_back("real config.pak+ui.pak NZ chatmain.scp declarations",
            [shdata] { test_real_chatmain_declarations_from_config_pak(shdata); });
        tests.emplace_back("real chatmain attach and reopen render",
            [shdata] { test_real_chatmain_attach_and_reopen_render(shdata); });
        tests.emplace_back("real 800config bar.scp input row declarations",
            [shdata] { test_real_bar_input_row_from_800config_pak(shdata); });
        tests.emplace_back("real 800config wrapper config/ includes and FILE refs",
            [shdata] { test_real_overlay_config_includes_and_file_refs(shdata); });
        tests.emplace_back("real WP-C3/C4 target diagnostics, checkbox render and local close",
            [shdata] { test_real_wp_c3_c4_targets_and_states(shdata); });
        tests.emplace_back("real WP-C1 IMGLIST target diagnostics and resource golden",
            [shdata] { test_real_wp_c1_imglist_golden(shdata); });
        tests.emplace_back("real WP-C2 generic controls diagnostics and resource golden",
            [shdata] { test_real_wp_c2_generic_controls_golden(shdata); });
        tests.emplace_back("real phase3 tail SCROLL/RATEBAR/SPIN overlap and macro golden",
            [shdata] { test_real_tail_controls_macro_overlap_golden(shdata); });
        tests.emplace_back("real App batch1 12 toolbar popups open render close reopen",
            [shdata] { test_real_app_batch1_toolbar_popups_open_render_close_reopen(shdata); });
        tests.emplace_back("real button states, native channel skin and chat messages",
            [shdata] { test_real_button_states_native_channel_skin_and_chat_messages(shdata); });
        tests.emplace_back("real APG button states match all four decoded frames",
            [shdata] { test_real_apg_button_states_match_decoded_frames(shdata); });
        tests.emplace_back("real App main bar initial 当前 is visible",
            [shdata] { test_real_app_main_bar_initial_current_is_visible(shdata); });
        tests.emplace_back("real App main bar full window input order",
            [shdata] { test_real_app_main_bar_full_window_input_order(shdata); });
        tests.emplace_back("real App Shift+arrow full window message order",
            [shdata] { test_real_app_shift_arrow_full_window_message_order(shdata); });
        tests.emplace_back("real App profiled shortcut arrow initialization",
            [shdata] { test_real_app_profiled_shortcut_arrow_initialization(shdata); });
        tests.emplace_back("real App main chat buttons toggle native panels",
            [shdata] { test_real_app_main_chat_buttons_toggle_native_panels(shdata); });
        tests.emplace_back("real App daynight buttons toggle native panels",
            [shdata] { test_real_app_daynight_buttons_toggle_native_panels(shdata); });
        tests.emplace_back("real App internal close buttons hide and reopen native panels",
            [shdata] { test_real_app_internal_close_buttons_hide_and_reopen_panels(shdata); });
        tests.emplace_back("real App shortcut arrows toggle bars and input",
            [shdata] { test_real_app_shortcut_arrows_toggle_bars_and_input(shdata); });
        tests.emplace_back("real App main toolbar buttons and hover submenus",
            [shdata] { test_real_app_main_toolbar_buttons_and_hover_submenus(shdata); });
        tests.emplace_back("real App toolbar notification flash and stop",
            [shdata] { test_real_app_toolbar_notification_flash_and_stop(shdata); });
        tests.emplace_back("real App minimap rows layout and func shortcut toggle",
            [shdata] { test_real_app_minimap_rows_layout_and_func_shortcut_toggle(shdata); });
        tests.emplace_back("real general CANDRAG, LocalRadioGroup, APG hit bounds and stacking",
            [shdata] { test_real_general_window_and_radio_increment(shdata); });
        tests.emplace_back("real stage4 fix2 three local panel groups and screenshots",
            [shdata] { test_real_batch_fix2_three_local_groups(shdata); });
        tests.emplace_back("real stage4 fix3 xingpan and magicstar local rules",
            [shdata] { test_real_fix3_xingpan_and_magicstar(shdata); });
        tests.emplace_back("real stage4 fix4 dailytask and mail local rules",
            [shdata] { test_real_fix4_dailytask_and_mail(shdata); });
        tests.emplace_back("real stage4 fix5 stargod, starMoon and week_count color",
            [shdata] { test_real_fix5_stargod_starmoon_and_weekcolor(shdata); });
        tests.emplace_back("real stage4 fix6 friend local tabs and groups",
            [shdata] { test_real_fix6_friend_local_rules(shdata); });
        tests.emplace_back("real stage4 fix7 team local preview and mapping",
            [shdata] { test_real_fix7_team_local_preview(shdata); });
        tests.emplace_back("real stage4 fix8 legend native static preview",
            [shdata] { test_real_fix8_legend_static_preview(shdata); });
        tests.emplace_back("real stage4 fix9 shop radio and xingpan alignment",
            [shdata] { test_real_fix9_shop_radio_and_xingpan_alignment(shdata); });
    } else if (argc != 1) {
        std::cerr << "usage: dhsh_test_scp_ui [--real <shdata-directory>]\n";
        return 2;
    }
    bool passed = true;
    for (const auto& [name, test] : tests) {
        try {
            test();
            std::cout << "PASS: " << name << '\n';
        } catch (const std::exception& error) {
            std::cerr << "FAIL: " << name << ": " << error.what() << '\n';
            passed = false;
        }
    }
    return passed ? 0 : 1;
}
