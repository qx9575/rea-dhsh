#include "ui/CheckBox.h"

namespace dhsh {

CheckBox::CheckBox(Widget& widget) : widget_(widget) {}

bool CheckBox::set_checked(bool value) {
    widget_.set_checked(value);
    return true;
}

bool CheckBox::on_left_down(LogicalPoint point) {
    (void)point;
    if (!widget_.visible() || !widget_.enabled()) {
        armed_ = false;
        return false;
    }
    armed_ = true;
    return true;
}

bool CheckBox::release(LogicalPoint point) {
    const bool clicked = armed_ && widget_.visible() && widget_.enabled()
        && widget_.hit_bounds().contains(point);
    armed_ = false;
    return clicked;
}

bool CheckBox::on_left_up(LogicalPoint point) {
    return release(point);
}

bool CheckBox::on_mouse_move(LogicalPoint point) {
    (void)point;
    return false;
}

bool CheckBox::on_wheel(int delta) {
    (void)delta;
    return false;
}

} // namespace dhsh
