#include "ui/RadioGroup.h"

#include "ui/ControlCommon.h"

namespace dhsh {
using namespace ctl_detail;

RadioGroup::RadioGroup(Widget& widget, std::vector<Widget*> checkbox_children)
    : widget_(widget) {
    for (Widget* child : checkbox_children) {
        if (child != nullptr) children_.push_back(child);
    }
    need_one_ = parse_bool_prop(widget.node(), "NEEDONE", false);
    // Native NEEDONE setter 0x8debe0: when enabling NEEDONE on a non-empty group
    // with no checked child, selects index 0 silently.
    if (need_one_ && current_checked() < 0 && !children_.empty()) {
        apply_internal_select(0);
    }
}

int RadioGroup::current_checked() const {
    for (std::size_t i = 0; i < children_.size(); ++i) {
        if (children_[i] != nullptr && children_[i]->checked()) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

void RadioGroup::set_need_one(bool value) {
    need_one_ = value;
    if (need_one_ && !children_.empty() && current_checked() < 0) {
        apply_internal_select(0);
    }
}

void RadioGroup::apply_internal_select(int index) {
    // Native helper 0x8de9f0 loop semantics:
    // - non-target children are unchecked;
    // - target child is checked unless already checked and +0x23c (allow_uncheck)
    //   toggles it off.
    if (index < 0) {
        if (need_one_) {
            const int cur = current_checked();
            if (cur >= 0) return;
            if (!children_.empty()) index = 0;
        } else {
            for (Widget* child : children_) {
                if (child != nullptr) child->set_checked(false);
            }
            return;
        }
    }
    if (index < 0 || index >= static_cast<int>(children_.size())) return;
    for (std::size_t i = 0; i < children_.size(); ++i) {
        Widget* child = children_[i];
        if (child == nullptr) continue;
        if (static_cast<int>(i) != index) {
            if (child->checked()) child->set_checked(false);
        } else {
            const bool already = child->checked();
            if (!already) {
                child->set_checked(true);
            } else if (allow_uncheck_) {
                child->set_checked(false);
            }
        }
    }
}

bool RadioGroup::select(int index) {
    const int before_mask_changed = current_checked();
    std::vector<bool> before;
    before.reserve(children_.size());
    for (const Widget* child : children_) before.push_back(child != nullptr && child->checked());
    apply_internal_select(index);
    bool changed = false;
    for (std::size_t i = 0; i < children_.size(); ++i) {
        if ((children_[i] != nullptr && children_[i]->checked()) != before[i]) {
            changed = true;
            break;
        }
    }
    (void)before_mask_changed;
    return changed;
}

bool RadioGroup::click_at(LogicalPoint point) {
    if (!widget_.visible() || !widget_.enabled()) return false;
    int hit = -1;
    // Native 0x8dee50 searches child controls from topmost (end of child list,
    // 0x8def20 decrement loop when direction flag set) down to bottom; matching
    // reverse order picks the front child in overlapping RECT strips.
    for (int i = static_cast<int>(children_.size()) - 1; i >= 0; --i) {
        Widget* child = children_[static_cast<std::size_t>(i)];
        if (child == nullptr || !child->visible() || !child->enabled()) continue;
        if (child->bounds().contains(point)) {
            hit = i;
            break;
        }
    }

    // Native 0x8def41: when no child hit and NEEDONE(+0x238) != 0, return early.
    if (hit < 0 && need_one_) return true;

    const int old_sel = current_checked();
    if (hit < 0 || hit == old_sel) {
        // Native only toggles current selection off when +0x23c (allow_uncheck)
        // is 1 and then emits FSM_RADIOGROUP (0x1b, value=0, arg3=this).
        if (allow_uncheck_ && old_sel >= 0) {
            apply_internal_select(old_sel);
            notices_.push_back({"FSM_RADIOGROUP", 0, current_checked()});
        }
        return true;
    }

    // New different child selected: FSM_RADIOCANCHANGE (0x26) carries packed
    // value (new_index << 16) | (old_index & 0xffff) (verified 0x8defa5..0x8defb8).
    const int packed = static_cast<int>(
        (static_cast<unsigned int>(hit) << 16)
        | (static_cast<unsigned int>(old_sel) & 0xffffU));
    notices_.push_back({"FSM_RADIOCANCHANGE", packed, hit});
    if (can_change_handler_ && !can_change_handler_(hit, old_sel)) {
        return true; // Owner vetoed: no selection change, no FSM_RADIOGROUP.
    }
    apply_internal_select(hit);
    notices_.push_back({"FSM_RADIOGROUP", 0, current_checked()});
    return true;
}

bool RadioGroup::on_left_down(LogicalPoint point) {
    if (!widget_.visible() || !widget_.enabled()) return false;
    pressed_ = widget_.hit_bounds().contains(point) || widget_.bounds().contains(point);
    return true;
}

bool RadioGroup::on_left_up(LogicalPoint point) {
    pressed_ = false;
    if (!widget_.enabled()) return false;
    return click_at(point);
}

std::vector<ControlNotice> RadioGroup::take_notices() {
    std::vector<ControlNotice> out;
    out.swap(notices_);
    return out;
}

} // namespace dhsh
