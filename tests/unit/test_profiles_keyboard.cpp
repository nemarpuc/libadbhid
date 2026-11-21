// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Keyboard: N-key rollover, the modifier bitmap and its lifecycle transitions, and the
 * send-time check of a serialized report. */
#include "unit/profile_support.hpp"

namespace profile_test {

void test_keyboard_nkro_concurrent_keys() {
    adbhid_keyboard_options options = keyboard_options();
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_keyboard(&options, &spec) == ADBHID_OK);
    if (spec == nullptr)
        return;
    adbhid_node node{};
    node.spec = spec;
    adb::detail::KeyboardState state_value{};
    const std::size_t key_count =
        static_cast<std::size_t>(options.usage_maximum - options.usage_minimum) + 1U;
    state_value.pressed_bitmap.resize(key_count);
    state_value.key_transitions.resize(key_count);
    node.state = std::move(state_value);
    ADBHID_CHECK(adbhid_keyboard_key(&node, 0xE0U, 1U) == ADBHID_OK);
    node.dirty = false;
    ADBHID_CHECK(adbhid_keyboard_key(&node, 0xE0U, 1U) == ADBHID_OK);
    ADBHID_CHECK(!node.dirty);

    // Twenty simultaneously held non-modifier keys: well beyond the legacy
    // six-slot Array limit. Full NKRO gives every Usage its own bitmap bit,
    // so there is no ErrorRollOver overflow to hit.
    constexpr std::uint16_t k_held_keys = 20U;
    for (std::uint16_t usage = 0x04U; usage < 0x04U + k_held_keys; ++usage)
        ADBHID_CHECK(adbhid_keyboard_key(&node, usage, 1U) == ADBHID_OK);

    std::array<std::uint8_t, 64> report{};
    std::size_t length = 0U;
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(report[0] == 0x01U);
    for (std::uint16_t usage = 0x04U; usage < 0x04U + k_held_keys; ++usage) {
        const auto* key = field(spec, adb::hid::FieldSemantic::key_bitmap,
                                static_cast<std::uint16_t>(usage - options.usage_minimum));
        ADBHID_CHECK(key != nullptr && extract(report.data(), *key) == 1U);
    }
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);

    ADBHID_CHECK(adbhid_keyboard_key(&node, 0x04U, 0U) == ADBHID_OK);
    report.fill(0U);
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    const auto* released = field(spec, adb::hid::FieldSemantic::key_bitmap, 0U);
    ADBHID_CHECK(released != nullptr && extract(report.data(), *released) == 0U);
    for (std::uint16_t usage = 0x05U; usage < 0x04U + k_held_keys; ++usage) {
        const auto* key = field(spec, adb::hid::FieldSemantic::key_bitmap,
                                static_cast<std::uint16_t>(usage - options.usage_minimum));
        ADBHID_CHECK(key != nullptr && extract(report.data(), *key) == 1U);
    }
    ADBHID_CHECK(adbhid_keyboard_key(&node, 0x66U, 0U) == ADBHID_ERR_PARAM);
    adbhid_spec_release(spec);
}

void test_keyboard_bitmap_and_lifecycle_transitions() {
    adbhid_keyboard_options options = keyboard_options();
    options.usage_maximum = 0x0BU;
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_keyboard(&options, &spec) == ADBHID_OK);
    if (spec == nullptr)
        return;

    adbhid_node node{};
    node.spec = spec;
    adb::detail::KeyboardState state_value{};
    const std::size_t key_count =
        static_cast<std::size_t>(options.usage_maximum - options.usage_minimum) + 1U;
    state_value.pressed_bitmap.resize(key_count);
    state_value.key_transitions.resize(key_count);
    node.state = std::move(state_value);

    ADBHID_CHECK(adbhid_keyboard_key(&node, 0x06U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_keyboard_key(&node, 0x06U, 0U) == ADBHID_ERR_BUSY);
    std::array<std::uint8_t, 16U> report{};
    std::size_t length = 0U;
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    const auto* key = field(spec, adb::hid::FieldSemantic::key_bitmap, 2U);
    ADBHID_CHECK(key != nullptr && extract(report.data(), *key) == 1U);
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);

    ADBHID_CHECK(adbhid_keyboard_key(&node, 0x06U, 0U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_keyboard_key(&node, 0x06U, 1U) == ADBHID_ERR_BUSY);
    report.fill(0xFFU);
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(key != nullptr && extract(report.data(), *key) == 0U);
    adb::detail::transfer_complete(&node, ADBHID_ERR_IO, 1);
    ADBHID_CHECK(adbhid_keyboard_key(&node, 0x06U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_keyboard_key(&node, 0x06U, 0U) == ADBHID_ERR_BUSY);
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);
    ADBHID_CHECK(adbhid_keyboard_key(&node, 0x06U, 0U) == ADBHID_OK);
    adbhid_spec_release(spec);
}

void test_send_time_report_validation() {
    adbhid_keyboard_options options = keyboard_options();
    options.report_id = {1U, 5U, {0U, 0U, 0U}};
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_keyboard(&options, &spec) == ADBHID_OK);
    if (spec == nullptr)
        return;

    adbhid_node node{};
    node.spec = spec;
    adb::detail::KeyboardState state_value{};
    const std::size_t key_count =
        static_cast<std::size_t>(options.usage_maximum - options.usage_minimum) + 1U;
    state_value.pressed_bitmap.resize(key_count);
    state_value.key_transitions.resize(key_count);
    node.state = std::move(state_value);
    ADBHID_CHECK(adbhid_keyboard_key(&node, 0x04U, 1U) == ADBHID_OK);
    std::array<std::uint8_t, 64U> report{};
    std::size_t length = 0U;
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(adb::detail::validate_serialized_report(spec, report.data(), length) == ADBHID_OK);
    ADBHID_CHECK(adb::detail::validate_serialized_report(spec, report.data(), length - 1U) ==
                 ADBHID_ERR_INTERNAL);

    report[0] = 4U;
    ADBHID_CHECK(adb::detail::validate_serialized_report(spec, report.data(), length) ==
                 ADBHID_ERR_INTERNAL);
    report[0] = 5U;
    const auto* padding = field(spec, adb::hid::FieldSemantic::constant_padding);
    ADBHID_CHECK(padding != nullptr);
    if (padding != nullptr) {
        report[padding->bit_offset / 8U] = static_cast<std::uint8_t>(
            report[padding->bit_offset / 8U] | (1U << (padding->bit_offset & 7U)));
        ADBHID_CHECK(adb::detail::validate_serialized_report(spec, report.data(), length) ==
                     ADBHID_ERR_INTERNAL);
    }
    adbhid_spec_release(spec);
}

} // namespace profile_test
