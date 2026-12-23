#pragma once

#include <cstddef>
#include <deque>
#include <functional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace dhsh {

class Widget;

enum class UiLocalAction {
    none,
    toggle,
    show,
    hide,
};

struct UiMessage {
    std::string control;
    std::string type;
    int value = 0;
    std::string code;
    std::string source_file;
    // Exact source Widget instance (stable for the lifetime of its ScpWindow)
    // for instance-scoped routing; nullptr only for manually built messages.
    const Widget* source_widget = nullptr;
    bool show_hide = false;
    UiLocalAction local_action = UiLocalAction::none;
    bool parent_search = false;
    // Item index for item-grid messages (FSM_IMAGELIST, FSM_LIST_SELECTED,
    // FSM_IMGLISTITEMTIP); -1 when not applicable or deselect on blank.
    int item_index = -1;
    // Native HandleMessage value argument (message-filter value); equals the
    // SCP <n> filter target, e.g. selected index or FSM_TREEVIEW event code.
    int event_value = 0;
};

class MessageBus {
public:
    using Handler = std::function<void(const UiMessage&)>;
    using Subscription = std::size_t;

    explicit MessageBus(std::size_t max_messages_per_dispatch = 256)
        : max_messages_per_dispatch_(max_messages_per_dispatch) {}

    Subscription subscribe(std::string control, std::string type, Handler handler);
    void unsubscribe(Subscription token);
    bool dispatch(const UiMessage& message);

    const std::vector<std::string>& diagnostics() const noexcept {
        return diagnostics_;
    }

private:
    struct Entry {
        Subscription token = 0;
        Handler handler;
    };

    static std::string key(const std::string& control, const std::string& type);

    std::unordered_map<std::string, std::vector<Entry>> handlers_;
    std::unordered_set<Subscription> active_;
    Subscription next_subscription_ = 1;
    std::vector<std::string> diagnostics_;
    std::deque<UiMessage> queue_;
    std::size_t max_messages_per_dispatch_ = 256;
    std::size_t dispatched_ = 0;
    bool dispatching_ = false;
};

} // namespace dhsh
