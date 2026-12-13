#pragma once
#include "view_settings.hpp"
#include <lvgl.h>

extern "C" const lv_font_t map_text, map_text_10, map_text_14;

namespace monitor_ui {
struct UiPalette { uint32_t panel, border, text, label, pressed; };
inline const UiPalette& ui_palette() {
    static constexpr UiPalette light{0xf4f7f8, 0x9babb0, 0x192c35, 0x192c35, 0xd4e5f3};
    static constexpr UiPalette dark{0x101b25, 0x52636c, 0xf6f9fa, 0xf6f9fa, 0x314d67};
    return view_settings::dark() ? dark : light;
}

inline void style_button(lv_obj_t* button) {
    const auto& colors = ui_palette();
    lv_obj_set_style_bg_opa(button, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(colors.panel), 0);
    lv_obj_set_style_bg_color(button, lv_color_hex(colors.pressed), LV_STATE_PRESSED);
    lv_obj_set_style_radius(button, 5, 0);
    lv_obj_set_style_border_width(button, 1, 0);
    lv_obj_set_style_border_color(button, lv_color_hex(colors.border), 0);
    lv_obj_set_style_text_color(lv_obj_get_child(button, 0), lv_color_hex(colors.text), 0);
}

inline lv_obj_t* button_with_label(lv_obj_t* parent, int w, int h, const char* text, const lv_font_t* font = &map_text_14) {
    auto* button = lv_button_create(parent);
    lv_obj_remove_style_all(button);
    lv_obj_set_size(button, w, h);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(button, LV_OBJ_FLAG_PRESS_LOCK);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_SCROLL_CHAIN_HOR);
    lv_obj_remove_flag(button, LV_OBJ_FLAG_SCROLL_CHAIN_VER);
    lv_obj_set_ext_click_area(button, 2);
    auto* label = lv_label_create(button);
    lv_label_set_text_static(label, text);
    lv_obj_set_style_text_font(label, font, 0);
    lv_obj_center(label);
    style_button(button);
    return button;
}

} // namespace monitor_ui
