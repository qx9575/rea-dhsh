#pragma once

#include <functional>
#include <vector>

namespace dhsh {

class Widget;

// Reusable local single-choice state for button groups that are managed by C++
// in the original client rather than declared as an SCP RADIOGROUP. Purely
// local: tracks selection and applies local visual/enable state only.
class LocalRadioGroup {
public:
    enum class Style {
        // Auto-select DisableSelected when all members have a distinct disabled
        // image (e.g. 4-frame APGs where frame 3 is the highlight art), else
        // HoverImage for 2-skin BmpPath folders without a disable image.
        Auto,
        // Native palace tab switch 0x674c60 loop (0x674d70..0x674d78) calls
        // SetEnable(index != selected); slot 9 SetEnable (0x8d4d50) disables
        // the selected tab which renders its state-3 art via SetState 0x8d4340.
        DisableSelected,
        // Keeps buttons enabled and renders the selected member with its
        // state-1 (mouseon) image; native FSButton state 1 slot +0x240.
        HoverImage,
    };

    LocalRadioGroup(std::vector<Widget*> members, int default_index = 0,
        Style style = Style::Auto, bool allow_uncheck = false,
        bool select_on_press = false);

    int size() const noexcept { return static_cast<int>(members_.size()); }
    Widget* member(int index) const noexcept;
    int selected_index() const noexcept { return selected_; }
    Style style() const noexcept { return style_; }
    bool allow_uncheck() const noexcept { return allow_uncheck_; }
    bool select_on_press() const noexcept { return select_on_press_; }

    int index_of(const Widget* widget) const noexcept;
    bool select(int index, bool from_click = false);
    // Called after selected_index_ changes via select() (programmatic or user
    // click). Never fired during construction.
    void set_on_changed(std::function<void(int)> callback) {
        on_changed_ = std::move(callback);
    }

private:
    void apply_visuals();

    std::vector<Widget*> members_;
    std::vector<bool> base_enabled_;
    int selected_ = -1;
    Style style_ = Style::Auto;
    bool allow_uncheck_ = false;
    bool select_on_press_ = false;
    std::function<void(int)> on_changed_;
};

} // namespace dhsh
