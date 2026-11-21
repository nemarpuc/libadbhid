// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * The mouse profile: its movement, scroll and button mutators.
 */

#include "profiles/state_support.hpp"

using namespace adb::state_build;

extern "C" {

static adbhid_result adbhid_mouse_move_impl(adbhid_node* node, const std::int32_t dx,
                                            const std::int32_t dy) {
    adb::detail::clear_error();
    const adbhid_result check = usable(node, ADBHID_PROFILE_MOUSE, "mouse.move");
    if (check != ADBHID_OK)
        return check;
    auto* mouse = state<adb::detail::MouseState>(node);
    std::int64_t next_dx = mouse->dx;
    std::int64_t next_dy = mouse->dy;
    if (!add_checked(&next_dx, dx) || !add_checked(&next_dy, dy)) {
        set_error(ADBHID_ERR_OVERFLOW, "mouse.delta",
                  "The pending relative movement overflowed int64_t.");
        return ADBHID_ERR_OVERFLOW;
    }
    mouse->dx = next_dx;
    mouse->dy = next_dy;
    node->dirty = node->dirty || dx != 0 || dy != 0;
    return ADBHID_OK;
}

static adbhid_result adbhid_mouse_scroll_impl(adbhid_node* node, const std::int32_t wheel,
                                              const std::int32_t pan) {
    adb::detail::clear_error();
    const adbhid_result check = usable(node, ADBHID_PROFILE_MOUSE, "mouse.scroll");
    if (check != ADBHID_OK)
        return check;
    auto* mouse = state<adb::detail::MouseState>(node);
    const auto* spec = config<adb::detail::MouseConfig>(node);
    if ((wheel != 0 && spec->options.enable_wheel != 1U) ||
        (pan != 0 && spec->options.enable_pan != 1U)) {
        set_error(ADBHID_ERR_UNSUPPORTED, "mouse.scroll",
                  "The requested scroll axis is absent from the spec.");
        return ADBHID_ERR_UNSUPPORTED;
    }
    std::int64_t next_wheel = mouse->wheel;
    std::int64_t next_pan = mouse->pan;
    if (!add_checked(&next_wheel, wheel) || !add_checked(&next_pan, pan)) {
        set_error(ADBHID_ERR_OVERFLOW, "mouse.scroll",
                  "The pending relative scroll overflowed int64_t.");
        return ADBHID_ERR_OVERFLOW;
    }
    mouse->wheel = next_wheel;
    mouse->pan = next_pan;
    node->dirty = node->dirty || wheel != 0 || pan != 0;
    return ADBHID_OK;
}

static adbhid_result adbhid_mouse_button_impl(adbhid_node* node, const std::uint32_t button,
                                              const std::uint32_t down) {
    adb::detail::clear_error();
    const adbhid_result check = usable(node, ADBHID_PROFILE_MOUSE, "mouse.button");
    if (check != ADBHID_OK)
        return check;
    auto* mouse = state<adb::detail::MouseState>(node);
    if (button == 0U || button > mouse->buttons.size() || !adb::detail::valid_boolean(down)) {
        set_error(ADBHID_ERR_PARAM, "mouse.button",
                  "Button is one-based and down must be zero or one.");
        return ADBHID_ERR_PARAM;
    }
    if (!transition_storage_matches(mouse->buttons, mouse->button_transitions, "mouse.button")) {
        return ADBHID_ERR_INTERNAL;
    }
    const std::size_t index = button - 1U;
    const auto value = static_cast<std::uint8_t>(down);
    const bool changed = mouse->buttons[index] != value;
    if (changed && mouse->button_transitions[index] != 0U) {
        return pending_transition("mouse.button");
    }
    if (changed) {
        mouse->buttons[index] = value;
        mouse->button_transitions[index] = 1U;
    }
    node->dirty = node->dirty || changed;
    return ADBHID_OK;
}

adbhid_result ADBHID_CALL adbhid_mouse_move(adbhid_node* node, const std::int32_t dx,
                                            const std::int32_t dy) {
    return abi_state_result(node, "mouse.move",
                            [&] { return adbhid_mouse_move_impl(node, dx, dy); });
}

adbhid_result ADBHID_CALL adbhid_mouse_scroll(adbhid_node* node, const std::int32_t wheel,
                                              const std::int32_t pan) {
    return abi_state_result(node, "mouse.scroll",
                            [&] { return adbhid_mouse_scroll_impl(node, wheel, pan); });
}

adbhid_result ADBHID_CALL adbhid_mouse_button(adbhid_node* node, const std::uint32_t button,
                                              const std::uint32_t down) {
    return abi_state_result(node, "mouse.button",
                            [&] { return adbhid_mouse_button_impl(node, button, down); });
}

} // extern "C"
