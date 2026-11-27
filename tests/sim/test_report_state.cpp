// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* The input calls (keys, buttons, axes, contacts, pen samples) refuse a Node
 * of another profile, a value outside its Spec and a change that would undo
 * one no report has carried yet; and once the phone is gone they report
 * NO_DEVICE without touching the state. */
#include "sim/sim_support.hpp"

#include <array>
#include <cstring>
#include <limits>

namespace {

using sim::kControlTimeoutMs;
using sim::kSendTimeoutMs;

bool field_is(const char* field) {
    const adbhid_error_detail* detail = adbhid_last_error();
    return detail->field != nullptr && std::strcmp(detail->field, field) == 0;
}

adbhid_node* open_node(adbhid_device* device, adbhid_spec* spec) {
    adbhid_node* node = nullptr;
    ADBHID_CHECK(adbhid_node_open(device, spec, separate_placement(),
                                  commit_timeouts_of(kControlTimeoutMs, 20U), &node) == ADBHID_OK);
    adbhid_spec_release(spec);
    return node;
}

template <typename Options, typename Create> adbhid_spec* make(const Options& options, Create f) {
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(f(&options, &spec) == ADBHID_OK);
    return spec;
}

struct Nodes {
    adbhid_node* keyboard{};
    adbhid_node* mouse{};
    adbhid_node* toggle{};
    adbhid_node* gamepad{};
    adbhid_node* buttons_pad{};
    adbhid_node* touchscreen{};
    adbhid_node* touchpad{};
    adbhid_node* pen{};
    adbhid_node* digitizer{};
};

constexpr std::array<std::uint16_t, 1U> kMute{0xE2U};
constexpr std::array<adbhid_usage_semantic, 1U> kOnOff{ADBHID_USAGE_ON_OFF_TOGGLE};
constexpr std::array<const char*, 1U> kKey{"EV_KEY"};
constexpr std::array<const char*, 1U> kMuteCode{"KEY_MUTE"};

Nodes open_every_profile(adbhid_device* device) {
    Nodes nodes{};
    adbhid_keyboard_options keyboard;
    adbhid_keyboard_options_init(&keyboard);
    nodes.keyboard = open_node(device, make(keyboard, adbhid_spec_create_keyboard));
    adbhid_mouse_options mouse;
    adbhid_mouse_options_init(&mouse);
    mouse.enable_pan = 0U;
    mouse.pan = {};
    nodes.mouse = open_node(device, make(mouse, adbhid_spec_create_mouse));
    adbhid_toggle_options toggle;
    adbhid_toggle_options_init(&toggle);
    toggle.allowed_usages = kMute.data();
    toggle.allowed_usage_count = kMute.size();
    toggle.usage_semantics = kOnOff.data();
    toggle.expected_linux_event_types = kKey.data();
    toggle.expected_linux_codes = kMuteCode.data();
    nodes.toggle = open_node(device, make(toggle, adbhid_spec_create_toggle));
    adbhid_gamepad_options gamepad;
    adbhid_gamepad_options_init(&gamepad);
    nodes.gamepad = open_node(device, make(gamepad, adbhid_spec_create_gamepad));
    gamepad.dpad_representation = ADBHID_DPAD_NONE;
    gamepad.hat_logical_maximum = 0;
    gamepad.hat_bit_width = 0U;
    nodes.buttons_pad = open_node(device, make(gamepad, adbhid_spec_create_gamepad));
    adbhid_touchscreen_options touchscreen;
    adbhid_touchscreen_options_init(&touchscreen);
    touchscreen.maximum_contacts = 2U;
    touchscreen.contacts_per_report = 2U;
    touchscreen.contact_count = adbhid_integer_field_make(0, 2, 2U);
    touchscreen.enable_width = 1U;
    touchscreen.width = adbhid_integer_field_make(0, 100, 8U);
    touchscreen.enable_height = 1U;
    touchscreen.height = adbhid_integer_field_make(0, 100, 8U);
    nodes.touchscreen = open_node(device, make(touchscreen, adbhid_spec_create_touchscreen));
    adbhid_touchpad_options touchpad;
    adbhid_touchpad_options_init(&touchpad);
    nodes.touchpad = open_node(device, make(touchpad, adbhid_spec_create_touchpad));
    adbhid_pen_options pen;
    adbhid_pen_options_init(&pen);
    pen.enable_tilt = 1U;
    pen.tilt_x = adbhid_integer_field_make(-90, 90, 8U);
    pen.tilt_y = pen.tilt_x;
    pen.enable_twist_target_specific = 1U;
    pen.twist = adbhid_integer_field_make(0, 359, 16U);
    nodes.pen = open_node(device, make(pen, adbhid_spec_create_pen));
    adbhid_digitizer_options digitizer;
    adbhid_digitizer_options_init(&digitizer);
    digitizer.enable_hover = 0U;
    nodes.digitizer = open_node(device, make(digitizer, adbhid_spec_create_digitizer));
    return nodes;
}

adbhid_pen_sample touching(const std::int32_t x) {
    adbhid_pen_sample sample{};
    sample.in_range = 1U;
    sample.tip = 1U;
    sample.x = x;
    sample.y = 10;
    sample.pressure = 100;
    return sample;
}

// The digitizer sample has the pen sample's fields; null stays null.
adbhid_result digitizer_update(adbhid_node* node, const adbhid_pen_sample* pen) {
    if (pen == nullptr)
        return adbhid_digitizer_update(node, nullptr);
    const adbhid_digitizer_sample sample{
        pen->in_range, pen->tip,      pen->eraser, pen->barrel_buttons, pen->x,
        pen->y,        pen->pressure, pen->tilt_x, pen->tilt_y,         pen->twist};
    return adbhid_digitizer_update(node, &sample);
}

// Each input call refuses every Node but its own profile's.
void test_wrong_profile_is_refused(const Nodes& nodes) {
    adbhid_node* other = nodes.keyboard;
    adbhid_node* typed = nodes.mouse;
    const adbhid_pen_sample sample = touching(10);
    ADBHID_CHECK(adbhid_keyboard_key(typed, 0x04U, 1U) == ADBHID_ERR_PARAM &&
                 field_is("keyboard.key"));
    ADBHID_CHECK(adbhid_mouse_move(other, 1, 1) == ADBHID_ERR_PARAM && field_is("mouse.move"));
    ADBHID_CHECK(adbhid_mouse_scroll(other, 1, 0) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_mouse_button(other, 1U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_toggle_usage(other, kMute[0], 1U) == ADBHID_ERR_PARAM &&
                 field_is("toggle"));
    ADBHID_CHECK(adbhid_gamepad_button(other, 1U, 1U) == ADBHID_ERR_PARAM &&
                 field_is("gamepad.button"));
    ADBHID_CHECK(adbhid_gamepad_axis(other, 0U, 0) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_gamepad_dpad(other, 0U, 0U, 0U, 0U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_touchscreen_contact(other, 1U, 1U, 0, 0, nullptr) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchpad, 1U, 1U, 0, 0, nullptr) ==
                 ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_touchpad_contact(nodes.touchscreen, 1U, 1U, 0, 0, nullptr) ==
                 ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_touchpad_button(other, 1U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_pen_update(nodes.digitizer, &sample) == ADBHID_ERR_PARAM &&
                 field_is("pen.update"));
    ADBHID_CHECK(digitizer_update(nodes.pen, &sample) == ADBHID_ERR_PARAM &&
                 field_is("digitizer.update"));
    ADBHID_CHECK(adbhid_battery_update(other, 1) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_keyboard_key(nullptr, 0x04U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_toggle_usage(nullptr, kMute[0], 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_touchpad_contact(nullptr, 1U, 1U, 0, 0, nullptr) == ADBHID_ERR_PARAM);
}

void test_values_outside_the_spec(const Nodes& nodes) {
    ADBHID_CHECK(adbhid_keyboard_key(nodes.keyboard, 0x04U, 2U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_mouse_button(nodes.mouse, 0U, 1U) == ADBHID_ERR_PARAM &&
                 field_is("mouse.button"));
    ADBHID_CHECK(adbhid_mouse_button(nodes.mouse, 6U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_mouse_button(nodes.mouse, 1U, 2U) == ADBHID_ERR_PARAM);
    // Pan is absent from this Spec; wheel is present.
    ADBHID_CHECK(adbhid_mouse_scroll(nodes.mouse, 0, 1) == ADBHID_ERR_UNSUPPORTED &&
                 field_is("mouse.scroll"));
    ADBHID_CHECK(adbhid_mouse_scroll(nodes.mouse, 0, 0) == ADBHID_OK);
    ADBHID_CHECK(adbhid_toggle_usage(nodes.toggle, 0xE9U, 1U) == ADBHID_ERR_PARAM &&
                 field_is("toggle.usage"));
    ADBHID_CHECK(adbhid_toggle_usage(nodes.toggle, kMute[0], 2U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_gamepad_button(nodes.gamepad, 0U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_gamepad_button(nodes.gamepad, 13U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_gamepad_button(nodes.gamepad, 1U, 2U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_gamepad_axis(nodes.gamepad, 4U, 0) == ADBHID_ERR_PARAM &&
                 field_is("gamepad.axis"));
    ADBHID_CHECK(adbhid_gamepad_axis(nodes.gamepad, 0U, 128) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_gamepad_axis(nodes.gamepad, 0U, -128) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_gamepad_dpad(nodes.gamepad, 2U, 0U, 0U, 0U) == ADBHID_ERR_PARAM &&
                 field_is("gamepad.dpad"));
    ADBHID_CHECK(adbhid_gamepad_dpad(nodes.buttons_pad, 1U, 0U, 0U, 0U) == ADBHID_ERR_PARAM);

    // Touch: the flag, the coordinates, a lift of an inactive ID, and the slot count.
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 1U, 2U, 0, 0, nullptr) ==
                     ADBHID_ERR_PARAM &&
                 field_is("touch"));
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 1U, 1U, 40000, 0, nullptr) ==
                 ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 1U, 0U, 0, 0, nullptr) ==
                     ADBHID_ERR_PARAM &&
                 field_is("touchscreen.contact_id"));
    ADBHID_CHECK(adbhid_touchpad_contact(nodes.touchpad, 1U, 0U, 0, 0, nullptr) ==
                     ADBHID_ERR_PARAM &&
                 field_is("touchpad.contact_id"));
    const adbhid_touchscreen_extra extra{0, 50, 60, 0};
    const adbhid_touchscreen_extra too_wide{0, 101, 60, 0};
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 1U, 1U, 5, 5, &too_wide) ==
                 ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 1U, 1U, 5, 5, &extra) == ADBHID_OK);
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 2U, 1U, 6, 6, &extra) == ADBHID_OK);
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 3U, 1U, 7, 7, nullptr) ==
                     ADBHID_ERR_OVERFLOW &&
                 field_is("touchscreen.maximum_contacts"));
    // A move of a contact already down is accepted; a lift outside the range is not, and a
    // lift before the press was carried by a report is pending.
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 1U, 1U, 8, 8, &extra) == ADBHID_OK);
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 1U, 0U, 40000, 8, nullptr) ==
                     ADBHID_ERR_PARAM &&
                 field_is("touch"));
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 1U, 0U, 8, 8, nullptr) ==
                 ADBHID_ERR_BUSY);
    ADBHID_CHECK(adbhid_touchpad_button(nodes.touchpad, 0U, 1U) == ADBHID_ERR_PARAM &&
                 field_is("touchpad.button"));
    ADBHID_CHECK(adbhid_touchpad_button(nodes.touchpad, 2U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_touchpad_button(nodes.touchpad, 1U, 2U) == ADBHID_ERR_PARAM);
    const adbhid_touchpad_extra pad_extra{0, 0, 0, 0};
    ADBHID_CHECK(adbhid_touchpad_contact(nodes.touchpad, 1U, 1U, 5, 5, &pad_extra) == ADBHID_OK);

    // Pen samples: null, flags, a tip out of range, the eraser, buttons and every value.
    ADBHID_CHECK(adbhid_pen_update(nodes.pen, nullptr) == ADBHID_ERR_PARAM &&
                 field_is("pen.sample"));
    ADBHID_CHECK(digitizer_update(nodes.digitizer, nullptr) == ADBHID_ERR_PARAM &&
                 field_is("digitizer.sample"));
    using Edit = void (*)(adbhid_pen_sample*);
    static constexpr std::array<Edit, 13U> bad{
        [](adbhid_pen_sample* s) { s->in_range = 2U; },
        [](adbhid_pen_sample* s) { s->tip = 2U; },
        [](adbhid_pen_sample* s) { s->eraser = 2U; },
        [](adbhid_pen_sample* s) { s->in_range = 0U; },
        [](adbhid_pen_sample* s) { s->eraser = 1U; },
        [](adbhid_pen_sample* s) { s->barrel_buttons = 2U; },
        [](adbhid_pen_sample* s) { s->x = -1; },
        [](adbhid_pen_sample* s) { s->y = 40000; },
        [](adbhid_pen_sample* s) { s->pressure = 5000; },
        [](adbhid_pen_sample* s) { s->tilt_x = 91; },
        [](adbhid_pen_sample* s) { s->tilt_y = -91; },
        [](adbhid_pen_sample* s) { s->twist = 360; },
        [](adbhid_pen_sample* s) { s->twist = -1; },
    };
    for (const Edit edit : bad) {
        adbhid_pen_sample sample = touching(10);
        edit(&sample);
        ADBHID_CHECK(adbhid_pen_update(nodes.pen, &sample) == ADBHID_ERR_PARAM);
    }
    // Without hover, in range means touching; without tilt and twist, those values are zero.
    adbhid_pen_sample hover = touching(10);
    hover.tip = 0U;
    hover.pressure = 0;
    ADBHID_CHECK(digitizer_update(nodes.digitizer, &hover) == ADBHID_ERR_PARAM);
    adbhid_pen_sample tilted = touching(10);
    tilted.tilt_x = 1;
    ADBHID_CHECK(digitizer_update(nodes.digitizer, &tilted) == ADBHID_ERR_PARAM);
    adbhid_pen_sample twisted = touching(10);
    twisted.twist = 1;
    ADBHID_CHECK(digitizer_update(nodes.digitizer, &twisted) == ADBHID_ERR_PARAM);
    adbhid_pen_sample full = touching(10);
    full.tilt_x = -10;
    full.tilt_y = 20;
    full.twist = 90;
    full.barrel_buttons = 1U;
    ADBHID_CHECK(adbhid_pen_update(nodes.pen, &full) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_submit_blocking(nodes.pen, kSendTimeoutMs) == ADBHID_OK);
    ADBHID_CHECK(digitizer_update(nodes.digitizer, &full) == ADBHID_ERR_PARAM);
    const adbhid_pen_sample plain = touching(10);
    ADBHID_CHECK(digitizer_update(nodes.digitizer, &plain) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_submit_blocking(nodes.digitizer, kSendTimeoutMs) == ADBHID_OK);
}

// A press, then a release before any report carried the press, is refused with BUSY: the
// target would never see the press.
void test_transitions_wait_for_their_report(const Nodes& nodes) {
    ADBHID_CHECK(adbhid_keyboard_key(nodes.keyboard, 0xE1U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_keyboard_key(nodes.keyboard, 0xE1U, 0U) == ADBHID_ERR_BUSY &&
                 field_is("keyboard.key"));
    ADBHID_CHECK(adbhid_mouse_button(nodes.mouse, 2U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_mouse_button(nodes.mouse, 2U, 0U) == ADBHID_ERR_BUSY &&
                 field_is("mouse.button"));
    ADBHID_CHECK(adbhid_toggle_usage(nodes.toggle, kMute[0], 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_toggle_usage(nodes.toggle, kMute[0], 0U) == ADBHID_ERR_BUSY);
    ADBHID_CHECK(adbhid_gamepad_button(nodes.gamepad, 3U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_gamepad_button(nodes.gamepad, 3U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_gamepad_button(nodes.gamepad, 3U, 0U) == ADBHID_ERR_BUSY &&
                 field_is("gamepad.button"));
    ADBHID_CHECK(adbhid_gamepad_axis(nodes.gamepad, 1U, -100) == ADBHID_OK);
    ADBHID_CHECK(adbhid_touchpad_button(nodes.touchpad, 1U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_touchpad_button(nodes.touchpad, 1U, 0U) == ADBHID_ERR_BUSY);
    // Each report carries its transitions; then the release is accepted.
    for (adbhid_node* node : {nodes.keyboard, nodes.mouse, nodes.toggle, nodes.gamepad,
                              nodes.touchpad, nodes.touchscreen}) {
        ADBHID_CHECK(adbhid_node_submit_blocking(node, kSendTimeoutMs) == ADBHID_OK);
    }
    ADBHID_CHECK(adbhid_keyboard_key(nodes.keyboard, 0xE1U, 0U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_mouse_button(nodes.mouse, 2U, 0U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_toggle_usage(nodes.toggle, kMute[0], 0U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_gamepad_button(nodes.gamepad, 3U, 0U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_touchpad_button(nodes.touchpad, 1U, 0U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 1U, 0U, 8, 8, nullptr) == ADBHID_OK);
    // A second press of a Contact ID whose lift is not sent yet is BUSY.
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 1U, 1U, 8, 8, nullptr) ==
                     ADBHID_ERR_BUSY &&
                 field_is("touchscreen.contact_id"));
    for (adbhid_node* node : {nodes.keyboard, nodes.mouse, nodes.toggle, nodes.gamepad,
                              nodes.touchpad, nodes.touchscreen}) {
        ADBHID_CHECK(adbhid_node_submit_blocking(node, kSendTimeoutMs) == ADBHID_OK);
    }
}

// A phone that is gone freezes the state: every call reports NO_DEVICE and the Node's ID.
void test_gone_phone_freezes_state(const Nodes& nodes, sim::Session& session) {
    session.server.drop_agent();
    ADBHID_CHECK(session.pump_until(
        [&] { return adbhid_device_latched_error(session.device) == ADBHID_ERR_NO_DEVICE; }));
    const std::uint16_t keyboard_id = adbhid_node_id(nodes.keyboard);
    ADBHID_CHECK(adbhid_keyboard_key(nodes.keyboard, 0x04U, 1U) == ADBHID_ERR_NO_DEVICE &&
                 adbhid_last_error()->node_id == keyboard_id);
    ADBHID_CHECK(adbhid_mouse_move(nodes.mouse, 1, 1) == ADBHID_ERR_NO_DEVICE);
    ADBHID_CHECK(adbhid_toggle_usage(nodes.toggle, kMute[0], 1U) == ADBHID_ERR_NO_DEVICE);
    ADBHID_CHECK(adbhid_gamepad_button(nodes.gamepad, 1U, 1U) == ADBHID_ERR_NO_DEVICE);
    ADBHID_CHECK(adbhid_touchscreen_contact(nodes.touchscreen, 2U, 1U, 1, 1, nullptr) ==
                 ADBHID_ERR_NO_DEVICE);
    const adbhid_pen_sample sample = touching(1);
    ADBHID_CHECK(adbhid_pen_update(nodes.pen, &sample) == ADBHID_ERR_NO_DEVICE);
    ADBHID_CHECK(adbhid_device_latched_error(session.device) == ADBHID_ERR_NO_DEVICE &&
                 field_is("device.latched_error"));
}

} // namespace

void test_report_state() {
    sim::Session session;
    ADBHID_CHECK(session.open(nullptr));
    const Nodes nodes = open_every_profile(session.device);
    test_wrong_profile_is_refused(nodes);
    test_values_outside_the_spec(nodes);
    test_transitions_wait_for_their_report(nodes);
    ADBHID_CHECK(adbhid_context_poll(session.context, 1U) == ADBHID_OK);
    test_gone_phone_freezes_state(nodes, session);
    ADBHID_CHECK(session.close() != ADBHID_CLOSE_PENDING);
}
