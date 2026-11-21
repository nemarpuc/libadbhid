// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Battery reports: the builder, the options and the state of a battery report added
 * to a profile. */
#include "unit/profile_support.hpp"

namespace profile_test {

void test_battery_builder() {
    using adb::hid::BatteryField;
    using adb::hid::DescriptorBuilder;
    using adb::hid::FieldSemantic;
    using adb::hid::ReportLayout;

    const BatteryField battery{2U, 1, 100, 8U, {}};
    const auto emit = [&](DescriptorBuilder& builder) {
        return builder.begin_application(0x01U, 0x06U) && builder.set_report_id(true, 1U) &&
               builder.variable_range(0x07U, 0xE0U, 0xE7U, 1U, FieldSemantic::modifier) &&
               builder.end_collection();
    };
    ReportLayout input;
    ReportLayout battery_layout;
    DescriptorBuilder counting(nullptr, 65535U, &input);
    counting.set_battery(battery, &battery_layout);
    ADBHID_CHECK(emit(counting));
    counting.finish();
    ADBHID_CHECK(counting.good());
    std::vector<std::uint8_t> bytes(counting.descriptor_size());
    DescriptorBuilder emitting(bytes.data(), bytes.size(), nullptr);
    emitting.set_battery(battery, nullptr);
    ADBHID_CHECK(emit(emitting));
    emitting.finish();
    ADBHID_CHECK(emitting.good() && emitting.descriptor_size() == bytes.size());

    // Input layout is untouched by the battery report.
    ADBHID_CHECK(input.has_report_id && input.report_id == 1U && input.wire_bytes == 2U);
    ADBHID_CHECK(battery_layout.has_report_id && battery_layout.report_id == 2U &&
                 battery_layout.wire_bytes == 2U && battery_layout.fields.size() == 1U &&
                 battery_layout.fields[0].semantic == FieldSemantic::battery_strength &&
                 battery_layout.fields[0].bit_offset == 8U &&
                 battery_layout.fields[0].logical_minimum == 1 &&
                 battery_layout.fields[0].logical_maximum == 100);

    const std::vector<std::uint8_t> tail{0x85U, 0x02U, 0x05U, 0x06U, 0x09U, 0x20U,
                                         0x15U, 0x01U, 0x25U, 0x64U, 0x75U, 0x08U,
                                         0x95U, 0x01U, 0x81U, 0x02U, 0xC0U};
    ADBHID_CHECK(bytes.size() > tail.size() &&
                 std::equal(tail.begin(), tail.end(),
                            bytes.end() - static_cast<std::ptrdiff_t>(tail.size())));

    ADBHID_CHECK(
        adb::hid::validate_generated(bytes.data(), bytes.size(), input, &battery_layout).result ==
        ADBHID_OK);
    // The same bytes checked against a wrong battery layout are refused.
    ReportLayout wrong = battery_layout;
    wrong.report_id = 3U;
    ADBHID_CHECK(adb::hid::validate_generated(bytes.data(), bytes.size(), input, &wrong).result ==
                 ADBHID_ERR_INTERNAL);
    // Without a battery layout a second Report ID is still refused.
    ADBHID_CHECK(adb::hid::validate_generated(bytes.data(), bytes.size(), input).result ==
                 ADBHID_ERR_INTERNAL);

    // A 7-bit field is padded to a whole byte.
    const BatteryField narrow{2U, 0, 100, 7U, {}};
    ReportLayout narrow_input;
    ReportLayout narrow_layout;
    DescriptorBuilder narrow_builder(nullptr, 65535U, &narrow_input);
    narrow_builder.set_battery(narrow, &narrow_layout);
    ADBHID_CHECK(emit(narrow_builder));
    narrow_builder.finish();
    ADBHID_CHECK(narrow_builder.good() && narrow_layout.wire_bytes == 2U &&
                 narrow_layout.fields.size() == 2U && !narrow_layout.fields[0].has_null_state &&
                 narrow_layout.fields[1].semantic == FieldSemantic::constant_padding);
}

void test_battery_options() {
    adbhid_keyboard_options keyboard = keyboard_options();
    check_battery_variant(keyboard, &adbhid_spec_create_keyboard);

    keyboard.report_id = {1U, 1U, {0U, 0U, 0U}};
    keyboard.enable_battery = 1U;
    keyboard.battery.report_id = {1U, 2U, {0U, 0U, 0U}};
    keyboard.battery.strength = {1, 100, 8U, {}};
    const auto rejects = [&](const char* field) {
        adbhid_spec* refused = nullptr;
        const bool param = adbhid_spec_create_keyboard(&keyboard, &refused) == ADBHID_ERR_PARAM;
        const std::string_view named = adbhid_last_error()->field;
        adbhid_spec_release(refused);
        return param && named == field;
    };
    const adbhid_keyboard_options good = keyboard;

    keyboard.enable_battery = 2U;
    ADBHID_CHECK(rejects("keyboard.enable_battery"));
    keyboard = good;
    keyboard.enable_battery = 0U; // battery left filled in
    ADBHID_CHECK(rejects("keyboard.battery"));
    keyboard = good;
    keyboard.report_id = {0U, 0U, {0U, 0U, 0U}}; // input report has no ID
    ADBHID_CHECK(rejects("keyboard.battery.report_id"));
    keyboard = good;
    keyboard.battery.report_id = {0U, 0U, {0U, 0U, 0U}};
    ADBHID_CHECK(rejects("keyboard.battery.report_id"));
    keyboard = good;
    keyboard.battery.report_id.value = 1U; // same as the input report
    ADBHID_CHECK(rejects("keyboard.battery.report_id"));
    keyboard = good;
    keyboard.battery.strength = {100, 1, 8U, {}};
    ADBHID_CHECK(rejects("keyboard.battery.strength"));
    keyboard = good;
    keyboard.battery.strength = {-1, 100, 8U, {}};
    ADBHID_CHECK(rejects("keyboard.battery.strength"));
    keyboard = good;
    keyboard.battery.strength = {1, 300, 8U, {}}; // does not fit the width
    ADBHID_CHECK(rejects("keyboard.battery.strength"));
}

void test_battery_state() {
    adbhid_keyboard_options keyboard = keyboard_options();
    keyboard.report_id = {1U, 1U, {0U, 0U, 0U}};
    adbhid_spec* plain = nullptr;
    ADBHID_CHECK(adbhid_spec_create_keyboard(&keyboard, &plain) == ADBHID_OK);
    keyboard.enable_battery = 1U;
    keyboard.battery.report_id = {1U, 2U, {0U, 0U, 0U}};
    keyboard.battery.strength = {0, 100, 8U, {}};
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_keyboard(&keyboard, &spec) == ADBHID_OK);
    if (plain == nullptr || spec == nullptr) {
        adbhid_spec_release(plain);
        adbhid_spec_release(spec);
        return;
    }

    adbhid_node without{};
    without.spec = plain;
    without.state = adb::detail::KeyboardState{};
    ADBHID_CHECK(adbhid_battery_update(&without, 50) == ADBHID_ERR_PARAM);

    adbhid_node node{};
    node.spec = spec;
    node.state = adb::detail::KeyboardState{};
    std::array<std::uint8_t, 8U> report{};
    std::size_t length = 0U;

    // Nothing was ever set, so there is nothing to send.
    ADBHID_CHECK(!node.battery_dirty);
    // The first value is a change even when it is 0, the initial storage.
    ADBHID_CHECK(adbhid_battery_update(&node, 0) == ADBHID_OK && node.battery_dirty);
    ADBHID_CHECK(adb::detail::serialize_battery(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(length == 2U && report[0] == 2U && report[1] == 0U);

    ADBHID_CHECK(adbhid_battery_update(&node, 80) == ADBHID_OK);
    ADBHID_CHECK(node.battery_dirty && !node.dirty);
    ADBHID_CHECK(adb::detail::serialize_battery(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(length == 2U && report[0] == 2U && report[1] == 80U);
    ADBHID_CHECK(adb::detail::validate_serialized_report(spec, spec->battery_layout, report.data(),
                                                         length) == ADBHID_OK);
    report[1] = 101U;
    ADBHID_CHECK(adb::detail::validate_serialized_report(spec, spec->battery_layout, report.data(),
                                                         length) == ADBHID_ERR_INTERNAL);

    // The same value again asks for nothing.
    node.battery_dirty = false;
    ADBHID_CHECK(adbhid_battery_update(&node, 80) == ADBHID_OK && !node.battery_dirty);
    ADBHID_CHECK(adbhid_battery_update(&node, 79) == ADBHID_OK && node.battery_dirty);

    ADBHID_CHECK(adbhid_battery_update(&node, -1) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_battery_update(&node, 101) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_battery_update(nullptr, 50) == ADBHID_ERR_PARAM);

    node.transfer_inflight.store(true);
    ADBHID_CHECK(adbhid_battery_update(&node, 10) == ADBHID_ERR_BUSY);
    node.transfer_inflight.store(false);

    adbhid_spec_release(plain);
    adbhid_spec_release(spec);
}

} // namespace profile_test
