#include "ui/LocalRadioGroup.h"

#include "ui/Widget.h"

namespace dhsh {

LocalRadioGroup::LocalRadioGroup(std::vector<Widget*> members, int default_index,
    Style style, bool allow_uncheck, bool select_on_press)
    : allow_uncheck_(allow_uncheck), select_on_press_(select_on_press) {
    members_.reserve(members.size());
    for (Widget* member : members) {
        if (member == nullptr) {
            continue;
        }
        members_.push_back(member);
        base_enabled_.push_back(member->enabled());
    }
    if (style == Style::Auto) {
        bool all_distinct_disabled = !members_.empty();
        for (const Widget* member : members_) {
            const Image* normal = member->image(WidgetImageState::normal);
            const Image* disabled = member->image(WidgetImageState::disabled);
            if (normal == nullptr || disabled == nullptr || disabled == normal) {
                all_distinct_disabled = false;
                break;
            }
        }
        style_ = all_distinct_disabled ? Style::DisableSelected : Style::HoverImage;
    } else {
        style_ = style;
    }
    if (members_.empty()) {
        selected_ = -1;
    } else if (default_index < 0 || default_index >= static_cast<int>(members_.size())) {
        selected_ = 0;
    } else {
        selected_ = default_index;
    }
    apply_visuals();
}

Widget* LocalRadioGroup::member(int index) const noexcept {
    return index >= 0 && index < static_cast<int>(members_.size())
        ? members_[static_cast<std::size_t>(index)] : nullptr;
}

int LocalRadioGroup::index_of(const Widget* widget) const noexcept {
    for (std::size_t i = 0; i < members_.size(); ++i) {
        if (members_[i] == widget) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void LocalRadioGroup::apply_visuals() {
    for (std::size_t i = 0; i < members_.size(); ++i) {
        Widget* widget = members_[i];
        const bool is_selected = static_cast<int>(i) == selected_;
        widget->set_checked(is_selected);
        if (style_ == Style::DisableSelected) {
            widget->set_selected_visual(false);
            widget->set_enabled(base_enabled_[i] && !is_selected);
        } else {
            widget->set_selected_visual(is_selected);
            widget->set_enabled(base_enabled_[i]);
        }
    }
}

bool LocalRadioGroup::select(int index, bool from_click) {
    if (index < 0 || index >= static_cast<int>(members_.size())) {
        return false;
    }
    if (index == selected_) {
        if (from_click && allow_uncheck_) {
            selected_ = -1;
            apply_visuals();
            if (on_changed_) {
                on_changed_(selected_);
            }
            return true;
        }
        return false;
    }
    selected_ = index;
    apply_visuals();
    if (on_changed_) {
        on_changed_(selected_);
    }
    return true;
}

} // namespace dhsh
