// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Gamepad: the hat switch domain, D-pad representations and extended axes. */
#include "unit/profile_support.hpp"

namespace profile_test {

void test_hat_domain() {
    std::array<adbhid_gamepad_axis_option, 2> axes{};
    axes[0] = {ADBHID_AXIS_X, 0x01U, 0x30U, {-127, 127, 8U, {}}, 0, "ABS_X", "AXIS_X"};
    axes[1] = {ADBHID_AXIS_Y, 0x01U, 0x31U, {-127, 127, 8U, {}}, 0, "ABS_Y", "AXIS_Y"};
    adbhid_gamepad_options options{};
    options.struct_size = static_cast<std::uint32_t>(sizeof(options));
    options.report_id = {0U, 0U, {0U, 0U, 0U}};
    options.axes = axes.data();
    options.axis_count = axes.size();
    options.button_count = 1U;
    options.button_usage_minimum = 1U;
    options.dpad_representation = ADBHID_DPAD_HAT;
    options.hat_logical_minimum = 0;
    options.hat_logical_maximum = 15;
    options.hat_bit_width = 4U;
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_ERR_PARAM);
    options.hat_logical_maximum = 7;
    check_battery_variant(options, &adbhid_spec_create_gamepad);
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_OK);
    if (spec != nullptr) {
        adbhid_capability_manifest manifest{};
        manifest.struct_size = static_cast<std::uint32_t>(sizeof(manifest));
        ADBHID_CHECK(adbhid_spec_manifest(spec, &manifest) == ADBHID_OK);
        ADBHID_CHECK(manifest.android_status == ADBHID_ANDROID_CONDITIONAL);
        adbhid_node node{};
        node.spec = spec;
        adb::detail::GamepadState state_value{};
        state_value.axes.resize(axes.size());
        state_value.buttons.resize(options.button_count);
        state_value.button_transitions.resize(options.button_count);
        node.state = std::move(state_value);
        std::array<std::uint8_t, 32U> report{};
        std::size_t length = 0U;
        ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                     ADBHID_OK);
        const auto* hat = field(spec, adb::hid::FieldSemantic::hat);
        ADBHID_CHECK(hat != nullptr && extract(report.data(), *hat) == 15U);
    }
    adbhid_spec_release(spec);

    axes[0].usage_page = 0x02U;
    axes[0].usage = 0xC4U;
    spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_ERR_PARAM);
    axes[0].usage_page = 0x01U;
    axes[0].usage = 0x30U;

    axes[1].role = ADBHID_AXIS_X;
    axes[1].usage = 0x30U;
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_ERR_PARAM);
    axes[1].role = ADBHID_AXIS_Y;
    axes[1].usage = 0x31U;

    axes[1].expected_linux_code = "";
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_ERR_UNSET_FIELD);
}

void test_controller_dpad_and_extended_axes() {
    std::array<adbhid_gamepad_axis_option, 6U> axes{
        adbhid_gamepad_axis_option{
            ADBHID_AXIS_X, 0x01U, 0x30U, {-127, 127, 8U, {}}, 0, "ABS_X", "AXIS_X"},
        adbhid_gamepad_axis_option{
            ADBHID_AXIS_Y, 0x01U, 0x31U, {-127, 127, 8U, {}}, 0, "ABS_Y", "AXIS_Y"},
        adbhid_gamepad_axis_option{
            ADBHID_AXIS_DIAL, 0x01U, 0x37U, {-127, 127, 8U, {}}, 0, "TEST", "TEST"},
        adbhid_gamepad_axis_option{
            ADBHID_AXIS_WHEEL, 0x01U, 0x38U, {-127, 127, 8U, {}}, 0, "TEST", "TEST"},
        adbhid_gamepad_axis_option{
            ADBHID_AXIS_SIMULATION_RUDDER, 0x02U, 0xBAU, {-127, 127, 8U, {}}, 0, "TEST", "TEST"},
        adbhid_gamepad_axis_option{
            ADBHID_AXIS_SIMULATION_THROTTLE, 0x02U, 0xBBU, {0, 255, 8U, {}}, 0, "TEST", "TEST"}};
    adbhid_gamepad_options options{};
    options.struct_size = static_cast<std::uint32_t>(sizeof(options));
    options.axes = axes.data();
    options.axis_count = axes.size();
    options.button_count = 1U;
    options.button_usage_minimum = 1U;
    options.dpad_representation = ADBHID_DPAD_BUTTONS;

    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_OK);
    if (spec == nullptr)
        return;
    adbhid_capability_manifest raw_dpad_manifest{};
    raw_dpad_manifest.struct_size = static_cast<std::uint32_t>(sizeof(raw_dpad_manifest));
    ADBHID_CHECK(adbhid_spec_manifest(spec, &raw_dpad_manifest) == ADBHID_OK);
    ADBHID_CHECK(raw_dpad_manifest.android_status == ADBHID_ANDROID_CONDITIONAL);
    ADBHID_CHECK(count_item(spec->descriptor, 0x09U, 0x90U) == 1U);
    ADBHID_CHECK(count_item(spec->descriptor, 0x09U, 0x91U) == 1U);
    ADBHID_CHECK(count_item(spec->descriptor, 0x09U, 0x92U) == 1U);
    ADBHID_CHECK(count_item(spec->descriptor, 0x09U, 0x93U) == 1U);
    ADBHID_CHECK(count_item(spec->descriptor, 0x81U, 0x22U) == 4U);

    adbhid_node node{};
    node.spec = spec;
    adb::detail::GamepadState gamepad{};
    gamepad.axes.resize(axes.size());
    gamepad.buttons.resize(options.button_count);
    gamepad.button_transitions.resize(options.button_count);
    node.state = std::move(gamepad);
    node.dirty = false;
    ADBHID_CHECK(adbhid_gamepad_dpad(&node, 1U, 0U, 1U, 0U) == ADBHID_OK);
    ADBHID_CHECK(node.dirty);
    std::array<std::uint8_t, 64U> report{};
    std::size_t length = 0U;
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    const auto* up = field(spec, adb::hid::FieldSemantic::buttons, 1U);
    const auto* down = field(spec, adb::hid::FieldSemantic::buttons, 2U);
    const auto* right = field(spec, adb::hid::FieldSemantic::buttons, 3U);
    const auto* left = field(spec, adb::hid::FieldSemantic::buttons, 4U);
    ADBHID_CHECK(up != nullptr && extract(report.data(), *up) == 1U);
    ADBHID_CHECK(down != nullptr && extract(report.data(), *down) == 0U);
    ADBHID_CHECK(right != nullptr && extract(report.data(), *right) == 1U);
    ADBHID_CHECK(left != nullptr && extract(report.data(), *left) == 0U);
    ADBHID_CHECK(adbhid_gamepad_dpad(&node, 0U, 1U, 0U, 1U) == ADBHID_ERR_BUSY);
    node.dirty = false;
    ADBHID_CHECK(adbhid_gamepad_dpad(&node, 1U, 0U, 1U, 0U) == ADBHID_OK);
    ADBHID_CHECK(!node.dirty);
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);
    ADBHID_CHECK(adbhid_gamepad_dpad(&node, 0U, 1U, 0U, 1U) == ADBHID_OK);
    ADBHID_CHECK(node.dirty);
    node.dirty = false;
    ADBHID_CHECK(adbhid_gamepad_axis(&node, 0U, 0) == ADBHID_OK);
    ADBHID_CHECK(!node.dirty);
    adbhid_spec_release(spec);
    spec = nullptr;

    options.button_count = 4U;
    options.dpad_representation = ADBHID_DPAD_HAT;
    options.hat_logical_minimum = 0;
    options.hat_logical_maximum = 7;
    options.hat_bit_width = 4U;
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_OK);
    if (spec != nullptr) {
        adbhid_capability_manifest four_button_manifest{};
        four_button_manifest.struct_size = static_cast<std::uint32_t>(sizeof(four_button_manifest));
        ADBHID_CHECK(adbhid_spec_manifest(spec, &four_button_manifest) == ADBHID_OK);
        ADBHID_CHECK(four_button_manifest.android_status == ADBHID_ANDROID_CONDITIONAL);
        adbhid_spec_release(spec);
        spec = nullptr;
    }
    options.button_count = 5U;
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_OK);
    if (spec != nullptr) {
        adbhid_capability_manifest manifest{};
        manifest.struct_size = static_cast<std::uint32_t>(sizeof(manifest));
        ADBHID_CHECK(adbhid_spec_manifest(spec, &manifest) == ADBHID_OK);
        ADBHID_CHECK(manifest.android_status == ADBHID_ANDROID_PORTABLE_CANDIDATE);
        const auto* hat = field(spec, adb::hid::FieldSemantic::hat);
        ADBHID_CHECK(hat != nullptr && hat->physical.enabled == 1U && hat->physical.minimum == 0 &&
                     hat->physical.maximum == 315 && hat->physical.unit_exponent == 0 &&
                     hat->physical.unit == 0x14U);
        adbhid_node hat_node{};
        hat_node.spec = spec;
        adb::detail::GamepadState hat_state{};
        hat_state.axes.resize(axes.size());
        hat_state.buttons.resize(options.button_count);
        hat_state.button_transitions.resize(options.button_count);
        hat_node.state = std::move(hat_state);
        struct DirectionCase {
            std::uint32_t up;
            std::uint32_t down;
            std::uint32_t right;
            std::uint32_t left;
            std::uint32_t wire;
        };
        const std::array<DirectionCase, 9U> directions{
            DirectionCase{0U, 0U, 0U, 0U, 15U}, DirectionCase{1U, 0U, 0U, 0U, 0U},
            DirectionCase{1U, 0U, 1U, 0U, 1U},  DirectionCase{0U, 0U, 1U, 0U, 2U},
            DirectionCase{0U, 1U, 1U, 0U, 3U},  DirectionCase{0U, 1U, 0U, 0U, 4U},
            DirectionCase{0U, 1U, 0U, 1U, 5U},  DirectionCase{0U, 0U, 0U, 1U, 6U},
            DirectionCase{1U, 0U, 0U, 1U, 7U}};
        for (const auto& direction : directions) {
            ADBHID_CHECK(adbhid_gamepad_dpad(&hat_node, direction.up, direction.down,
                                             direction.right, direction.left) == ADBHID_OK);
            report.fill(0U);
            ADBHID_CHECK(adb::detail::serialize_node(&hat_node, report.data(), report.size(),
                                                     &length) == ADBHID_OK);
            ADBHID_CHECK(hat != nullptr && extract(report.data(), *hat) == direction.wire);
            adb::detail::transfer_complete(&hat_node, ADBHID_OK, 0);
            hat_node.dirty = false;
        }
        ADBHID_CHECK(adbhid_gamepad_dpad(&hat_node, 1U, 1U, 0U, 0U) == ADBHID_ERR_PARAM);
        ADBHID_CHECK(adbhid_gamepad_dpad(&hat_node, 0U, 0U, 1U, 1U) == ADBHID_ERR_PARAM);
        report.fill(0U);
        ADBHID_CHECK(adb::detail::serialize_node(&hat_node, report.data(), report.size(),
                                                 &length) == ADBHID_OK);
        ADBHID_CHECK(hat != nullptr && extract(report.data(), *hat) == 7U);
        ADBHID_CHECK(!hat_node.dirty);
        adbhid_spec_release(spec);
        spec = nullptr;
    }

    axes[4].neutral_value = 1;
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_ERR_PARAM);
    axes[4].neutral_value = 0;
    axes[4].value = {0, 127, 8U, {}};
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_ERR_PARAM);
    axes[4].value = {-127, 127, 8U, {}};
    axes[5].neutral_value = 1;
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_ERR_PARAM);
    axes[5].neutral_value = 0;
    axes[5].value = {-1, 255, 16U, {}};
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_ERR_PARAM);
    axes[5].value = {0, 255, 8U, {}};

    options.dpad_representation = ADBHID_DPAD_NONE;
    options.hat_logical_minimum = 0;
    options.hat_logical_maximum = 0;
    options.hat_bit_width = 4U;
    ADBHID_CHECK(adbhid_spec_create_gamepad(&options, &spec) == ADBHID_ERR_PARAM);
}

} // namespace profile_test
