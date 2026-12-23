#pragma once

#include "platform/Win32Window.h"
#include "ui/Widget.h"

#include <cstddef>
#include <functional>
#include <vector>

namespace dhsh {

// Generic FSRadioGroup (RADIOGROUP) coordinating child CHECKBOX mutual
// exclusion through Widget::checked() (shared with CheckBox behavior).
// Native reference: click slot 37 (0x8dee50), selection helper (0x8de9f0),
// NEEDONE setter (0x8debe0 -> +0x238 default 0) and toggle flag (+0x23c).
class RadioGroup final : public WidgetBehavior {
public:
    RadioGroup(Widget& widget, std::vector<Widget*> checkbox_children);

    const Widget& widget() const noexcept { return widget_; }
    const Widget* owner_widget() const noexcept override { return &widget_; }

    std::size_t child_count() const noexcept { return children_.size(); }
    Widget* child(std::size_t index) const noexcept {
        return index < children_.size() ? children_[index] : nullptr;
    }

    int current_checked() const; // First checked child index or -1 (0x8de940).
    int selected_index() const { return current_checked(); }

    bool need_one() const noexcept { return need_one_; }
    void set_need_one(bool value); // Mirrors native NEEDONE setter 0x8debe0.

    bool allow_uncheck() const noexcept { return allow_uncheck_; }
    void set_allow_uncheck(bool value) noexcept { allow_uncheck_ = value; }

    // External script/owner veto hook for FSM_RADIOCANCHANGE (native Lua
    // HandleMessage bool return). Returns false to veto a change.
    using CanChangeHandler = std::function<bool(int new_index, int old_index)>;
    void set_can_change_handler(CanChangeHandler handler) {
        can_change_handler_ = std::move(handler);
    }

    bool select(int index); // Programmatic mutual exclusion, no notices.
    bool click_at(LogicalPoint point);

    bool on_left_down(LogicalPoint point) override;
    bool on_left_up(LogicalPoint point) override;
    bool on_mouse_move(LogicalPoint point) override { return false; }
    bool on_wheel(int delta) override { (void)delta; return false; }
    void on_cancelled() override { pressed_ = false; }
    bool render(SoftwareRenderer& renderer) override { (void)renderer; return false; }
    std::vector<ControlNotice> take_notices() override;

private:
    void apply_internal_select(int index);

    Widget& widget_;
    std::vector<Widget*> children_;
    bool need_one_ = false;
    bool allow_uncheck_ = false;
    bool pressed_ = false;
    CanChangeHandler can_change_handler_;
    std::vector<ControlNotice> notices_;
};

} // namespace dhsh
