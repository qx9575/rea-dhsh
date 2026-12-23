#pragma once

#include "ui/Widget.h"

namespace dhsh {

// CHECKBOX interaction state (native FSCheckBox derives from FS2StButton).
// Checked state lives on the Widget (state bit 0) so programmatic ISCHECKED
// state and click toggling share one source. The behavior owns no messages;
// ScpWindow applies the FSM_CHECKBOX_CHECK / FSM_CHECKBOX dispatch rules after
// release() reports a click completed inside enabled bounds.
class CheckBox final : public WidgetBehavior {
public:
    explicit CheckBox(Widget& widget);

    const Widget& widget() const noexcept { return widget_; }
    bool checked() const noexcept { return widget_.checked(); }
    bool set_checked(bool value);
    bool armed() const noexcept { return armed_; }

    bool on_left_down(LogicalPoint point) override;
    bool on_left_up(LogicalPoint point) override;
    bool on_mouse_move(LogicalPoint point) override;
    bool on_wheel(int delta) override;
    void on_cancelled() override { armed_ = false; }
    // Painted by ScpWindow's two-state image pass.
    bool render(SoftwareRenderer& renderer) override { return false; }

    // Ends a press and returns whether it completed a click inside the
    // enabled widget's hit bounds.
    bool release(LogicalPoint point);

private:
    Widget& widget_;
    bool armed_ = false;
};

} // namespace dhsh
