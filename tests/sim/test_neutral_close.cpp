// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Closing a Node sends the neutral report of its profile: whatever was held (keys, buttons, a
 * D-pad, contacts, a pen) is released on the phone before its uhid device goes away. */
#include "sim/sim_support.hpp"

#include <array>
#include <vector>

namespace {

using sim::kControlTimeoutMs;
using sim::kSendTimeoutMs;

using Bytes = std::vector<std::uint8_t>;

template <typename Options, typename Create> adbhid_spec* make(const Options& options, Create f) {
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(f(&options, &spec) == ADBHID_OK);
    return spec;
}

// Opens a Node, sends one idle report, holds something down with `press` and closes the Node
// while it is still held. The last report on the wire must release everything.
template <typename Press, typename Check>
void held_then_closed(adbhid_spec* spec, Press press, Check check) {
    sim::Session s;
    ADBHID_CHECK(s.open(spec));
    adbhid_spec_release(spec);
    if (s.node == nullptr)
        return;
    press(s.node);
    ADBHID_CHECK(adbhid_node_submit_blocking(s.node, kSendTimeoutMs) == ADBHID_OK);
    const std::size_t held = s.server.inputs().size();
    ADBHID_CHECK(s.server.wait_inputs(1U, 2000U));
    ADBHID_CHECK(adbhid_node_close(s.node, commit_timeouts_of(kControlTimeoutMs, 500U)) ==
                 ADBHID_OK);
    s.node = nullptr;
    // DESTROY is answered, so every report before it has arrived.
    const std::vector<fake::Input> inputs = s.server.inputs();
    ADBHID_CHECK(inputs.size() > held || inputs.size() >= 2U);
    if (inputs.size() >= 2U)
        check(inputs.front().bytes, inputs.back().bytes);
    ADBHID_CHECK(s.server.destroyed().size() == 1U);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

bool all_zero(const Bytes& bytes) {
    for (const std::uint8_t byte : bytes) {
        if (byte != 0U)
            return false;
    }
    return true;
}

// The report with everything released is all zero bytes for these profiles.
void expect_zero(const Bytes& held, const Bytes& released) {
    ADBHID_CHECK(!all_zero(held));
    ADBHID_CHECK(released.size() == held.size() && all_zero(released));
}

void test_keyboard_mouse_toggle() {
    adbhid_keyboard_options keyboard;
    adbhid_keyboard_options_init(&keyboard);
    held_then_closed(
        make(keyboard, adbhid_spec_create_keyboard),
        [](adbhid_node* node) {
            ADBHID_CHECK(adbhid_keyboard_key(node, 0x04U, 1U) == ADBHID_OK);
            ADBHID_CHECK(adbhid_keyboard_key(node, 0xE1U, 1U) == ADBHID_OK);
        },
        expect_zero);
    adbhid_mouse_options mouse;
    adbhid_mouse_options_init(&mouse);
    held_then_closed(
        make(mouse, adbhid_spec_create_mouse),
        [](adbhid_node* node) {
            ADBHID_CHECK(adbhid_mouse_button(node, 1U, 1U) == ADBHID_OK);
            // More motion than one report holds: what is left must not be replayed on close.
            ADBHID_CHECK(adbhid_mouse_move(node, 100000, -100000) == ADBHID_OK);
        },
        expect_zero);
    static constexpr std::array<std::uint16_t, 1U> kMute{0xE2U};
    static constexpr std::array<adbhid_usage_semantic, 1U> kOnOff{ADBHID_USAGE_ON_OFF_TOGGLE};
    static constexpr std::array<const char*, 1U> kKey{"EV_KEY"};
    static constexpr std::array<const char*, 1U> kCode{"KEY_MUTE"};
    adbhid_toggle_options toggle;
    adbhid_toggle_options_init(&toggle);
    toggle.allowed_usages = kMute.data();
    toggle.allowed_usage_count = kMute.size();
    toggle.usage_semantics = kOnOff.data();
    toggle.expected_linux_event_types = kKey.data();
    toggle.expected_linux_codes = kCode.data();
    held_then_closed(
        make(toggle, adbhid_spec_create_toggle),
        [](adbhid_node* node) {
            ADBHID_CHECK(adbhid_toggle_usage(node, kMute[0], 1U) == ADBHID_OK);
        },
        expect_zero);
}

// A gamepad's rest is not all zero: the Hat reports "nothing" with a value outside its range.
void test_gamepad() {
    for (const bool hat : {true, false}) {
        adbhid_gamepad_options options;
        adbhid_gamepad_options_init(&options);
        if (!hat) {
            options.dpad_representation = ADBHID_DPAD_BUTTONS;
            options.hat_logical_maximum = 0;
            options.hat_bit_width = 0U;
        }
        Bytes rest;
        {
            sim::Session s;
            adbhid_spec* spec = make(options, adbhid_spec_create_gamepad);
            ADBHID_CHECK(s.open(spec));
            adbhid_spec_release(spec);
            ADBHID_CHECK(adbhid_gamepad_button(s.node, 2U, 1U) == ADBHID_OK);
            ADBHID_CHECK(adbhid_node_submit_blocking(s.node, kSendTimeoutMs) == ADBHID_OK);
            ADBHID_CHECK(adbhid_gamepad_button(s.node, 2U, 0U) == ADBHID_OK);
            ADBHID_CHECK(adbhid_node_submit_blocking(s.node, kSendTimeoutMs) == ADBHID_OK);
            ADBHID_CHECK(s.server.wait_inputs(2U, 2000U));
            rest = s.server.inputs().back().bytes;
        }
        held_then_closed(
            make(options, adbhid_spec_create_gamepad),
            [](adbhid_node* node) {
                ADBHID_CHECK(adbhid_gamepad_button(node, 1U, 1U) == ADBHID_OK);
                ADBHID_CHECK(adbhid_gamepad_axis(node, 0U, 100) == ADBHID_OK);
                ADBHID_CHECK(adbhid_gamepad_dpad(node, 1U, 0U, 1U, 0U) == ADBHID_OK);
            },
            [&rest](const Bytes& held, const Bytes& released) {
                ADBHID_CHECK(held != rest);
                ADBHID_CHECK(released == rest);
            });
    }
}

// A touch frame in two reports is finished, then every contact is lifted.
void test_touch() {
    adbhid_touchscreen_options screen;
    adbhid_touchscreen_options_init(&screen);
    screen.maximum_contacts = 2U;
    screen.contacts_per_report = 1U;
    screen.contact_count = adbhid_integer_field_make(0, 2, 2U);
    screen.enable_multi_packet_frames = 1U;
    held_then_closed(
        make(screen, adbhid_spec_create_touchscreen),
        [](adbhid_node* node) {
            ADBHID_CHECK(adbhid_touchscreen_contact(node, 1U, 1U, 10, 20, nullptr) == ADBHID_OK);
            ADBHID_CHECK(adbhid_touchscreen_contact(node, 2U, 1U, 30, 40, nullptr) == ADBHID_OK);
        },
        [](const Bytes& held, const Bytes& released) { ADBHID_CHECK(held != released); });
    adbhid_touchpad_options pad;
    adbhid_touchpad_options_init(&pad);
    held_then_closed(
        make(pad, adbhid_spec_create_touchpad),
        [](adbhid_node* node) {
            ADBHID_CHECK(adbhid_touchpad_button(node, 1U, 1U) == ADBHID_OK);
            ADBHID_CHECK(adbhid_touchpad_contact(node, 1U, 1U, 5, 6, nullptr) == ADBHID_OK);
        },
        [](const Bytes& held, const Bytes& released) { ADBHID_CHECK(held != released); });
}

void test_pen() {
    adbhid_pen_options pen;
    adbhid_pen_options_init(&pen);
    held_then_closed(
        make(pen, adbhid_spec_create_pen),
        [](adbhid_node* node) {
            adbhid_pen_sample sample{};
            sample.in_range = 1U;
            sample.tip = 1U;
            sample.x = 100;
            sample.y = 200;
            sample.pressure = 300;
            ADBHID_CHECK(adbhid_pen_update(node, &sample) == ADBHID_OK);
        },
        [](const Bytes& held, const Bytes& released) { ADBHID_CHECK(held != released); });
    adbhid_digitizer_options digitizer;
    adbhid_digitizer_options_init(&digitizer);
    held_then_closed(
        make(digitizer, adbhid_spec_create_digitizer),
        [](adbhid_node* node) {
            adbhid_digitizer_sample sample{};
            sample.in_range = 1U;
            sample.tip = 1U;
            sample.x = 100;
            sample.y = 200;
            sample.pressure = 300;
            ADBHID_CHECK(adbhid_digitizer_update(node, &sample) == ADBHID_OK);
        },
        [](const Bytes& held, const Bytes& released) { ADBHID_CHECK(held != released); });
}

} // namespace

void test_neutral_close() {
    test_keyboard_mouse_toggle();
    test_gamepad();
    test_touch();
    test_pen();
}
