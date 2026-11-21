// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Touchscreen and touchpad: units, feature reports and manifest status, azimuth,
 * multi-packet frames, the lift frame and idle suppression, and a button-only touchpad. */
#include "unit/profile_support.hpp"

namespace profile_test {

void test_touch_units_feature_and_manifest_status() {
    adbhid_touchscreen_options options = touchscreen_options();
    options.enable_contact_count_maximum_feature_declaration = 1U;
    adbhid_spec* spec = nullptr;
    check_battery_variant(options, &adbhid_spec_create_touchscreen);
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&options, &spec) == ADBHID_OK);
    if (spec != nullptr) {
        ADBHID_CHECK(count_item(spec->descriptor, 0xB1U, 0x03U) == 1U);
        adbhid_spec_release(spec);
    }

    options = touchscreen_options();
    options.x.physical = {1U, 0, 100, -2, 0x11U};
    options.enable_width = 1U;
    options.width = {0, 100, 8U, {1U, 0, 10, -2, 0x11U}};
    spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&options, &spec) == ADBHID_OK);
    adbhid_spec_release(spec);
    options.width.physical.unit_exponent = -3;
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&options, &spec) == ADBHID_ERR_PARAM);

    options = touchscreen_options();
    options.y.physical = {1U, 0, 100, -2, 0x11U};
    options.enable_height = 1U;
    options.height = {0, 100, 8U, {1U, 0, 10, -2, 0x12U}};
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&options, &spec) == ADBHID_ERR_PARAM);

    options = touchscreen_options();
    options.scan_time.physical = {1U, 0, 65535, -4, 0x1001U};
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&options, &spec) == ADBHID_ERR_PARAM);
}

void test_touch_azimuth() {
    adbhid_touchscreen_options options = touchscreen_options();
    options.enable_azimuth = 1U;
    options.azimuth = {0, 36000, 16U, {1U, 0, 360, 0, 0x14U}};
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&options, &spec) == ADBHID_OK);
    if (spec == nullptr)
        return;

    const auto* azimuth = field(spec, adb::hid::FieldSemantic::azimuth, 0U);
    ADBHID_CHECK(azimuth != nullptr && azimuth->logical_minimum == 0 &&
                 azimuth->logical_maximum == 36000);
    adbhid_node node{};
    node.spec = spec;
    node.state = adb::detail::TouchState{};
    const adb::detail::TouchContact contact{1U, 100, 200, 10, 0, 0, 35999};
    adbhid_touchscreen_extra extra{contact.pressure, contact.width, contact.height,
                                   contact.azimuth};
    ADBHID_CHECK(adbhid_touchscreen_contact(&node, contact.contact_id, 1U, contact.x, contact.y,
                                            &extra) == ADBHID_OK);
    std::array<std::uint8_t, 128U> report{};
    std::size_t length = 0U;
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(azimuth != nullptr && extract(report.data(), *azimuth) == 35999U);
    node.dirty = false;
    ADBHID_CHECK(adbhid_touchscreen_contact(&node, contact.contact_id, 1U, contact.x, contact.y,
                                            &extra) == ADBHID_OK);
    ADBHID_CHECK(!node.dirty);
    adbhid_touchscreen_extra invalid_extra = extra;
    invalid_extra.azimuth = 36000;
    ADBHID_CHECK(adbhid_touchscreen_contact(&node, contact.contact_id, 1U, contact.x, contact.y,
                                            &invalid_extra) == ADBHID_ERR_PARAM);
    adbhid_spec_release(spec);

    options.azimuth.logical_minimum = 1;
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&options, &spec) == ADBHID_ERR_PARAM);
    options.enable_azimuth = 0U;
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&options, &spec) == ADBHID_ERR_PARAM);
    options.azimuth = {};
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&options, &spec) == ADBHID_OK);
    if (spec != nullptr) {
        adbhid_node disabled_node{};
        disabled_node.spec = spec;
        disabled_node.state = adb::detail::TouchState{};
        adbhid_touchscreen_extra disabled_extra{10, 0, 0, 1};
        ADBHID_CHECK(adbhid_touchscreen_contact(&disabled_node, 1U, 1U, 100, 200,
                                                &disabled_extra) == ADBHID_ERR_PARAM);
    }
    adbhid_spec_release(spec);
}

void test_touch_packets() {
    adbhid_touchscreen_options options = touchscreen_options();
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&options, &spec) == ADBHID_OK);
    if (spec == nullptr)
        return;
    adbhid_node node{};
    node.spec = spec;
    node.state = adb::detail::TouchState{};
    for (std::uint32_t id = 0U; id < 3U; ++id) {
        const adb::detail::TouchContact contact{id,
                                                static_cast<std::int32_t>(100U + id),
                                                static_cast<std::int32_t>(200U + id),
                                                id == 0U ? 0 : 10,
                                                0,
                                                0,
                                                0};
        adbhid_touchscreen_extra extra{contact.pressure, contact.width, contact.height,
                                       contact.azimuth};
        ADBHID_CHECK(adbhid_touchscreen_contact(&node, contact.contact_id, 1U, contact.x, contact.y,
                                                &extra) == ADBHID_OK);
    }
    std::array<std::uint8_t, 128> report{};
    std::size_t length = 0U;
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    const auto* count = field(spec, adb::hid::FieldSemantic::contact_count);
    const auto* pressure = field(spec, adb::hid::FieldSemantic::pressure, 0U);
    const auto* scan_time = field(spec, adb::hid::FieldSemantic::scan_time);
    ADBHID_CHECK(count != nullptr && extract(report.data(), *count) == 3U);
    ADBHID_CHECK(pressure != nullptr && extract(report.data(), *pressure) == 1U);
    ADBHID_CHECK(scan_time != nullptr && extract(report.data(), *scan_time) == 0U);
    node.transfer_inflight.store(true);
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);
    const adb::detail::TouchContact changed{0U, 300, 400, 10, 0, 0, 0};
    adbhid_touchscreen_extra changed_extra{changed.pressure, changed.width, changed.height,
                                           changed.azimuth};
    ADBHID_CHECK(adbhid_touchscreen_contact(&node, changed.contact_id, 1U, changed.x, changed.y,
                                            &changed_extra) == ADBHID_ERR_BUSY);
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(count != nullptr && extract(report.data(), *count) == 0U);
    ADBHID_CHECK(scan_time != nullptr && extract(report.data(), *scan_time) == 0U);
    adbhid_spec_release(spec);
}

void test_touch_lift_frame_and_idle_suppression() {
    adbhid_touchscreen_options options = touchscreen_options();
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&options, &spec) == ADBHID_OK);
    if (spec == nullptr)
        return;

    adbhid_node node{};
    node.spec = spec;
    node.state = adb::detail::TouchState{};
    const adb::detail::TouchContact contact{7U, 100, 200, 0, 0, 0, 0};
    ADBHID_CHECK(adbhid_touchscreen_contact(&node, contact.contact_id, 1U, contact.x, contact.y,
                                            nullptr) == ADBHID_OK);
    ADBHID_CHECK(adbhid_touchscreen_contact(&node, 7U, 0U, 300, 400, nullptr) == ADBHID_ERR_BUSY);

    const auto* count = field(spec, adb::hid::FieldSemantic::contact_count);
    const auto* tip = field(spec, adb::hid::FieldSemantic::tip);
    const auto* identifier = field(spec, adb::hid::FieldSemantic::contact_id);
    const auto* x = field(spec, adb::hid::FieldSemantic::x);
    const auto* y = field(spec, adb::hid::FieldSemantic::y);
    const auto* pressure = field(spec, adb::hid::FieldSemantic::pressure);
    const auto* scan_time = field(spec, adb::hid::FieldSemantic::scan_time);
    std::array<std::uint8_t, 128U> report{};
    std::size_t length = 0U;
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(count != nullptr && extract(report.data(), *count) == 1U);
    ADBHID_CHECK(tip != nullptr && extract(report.data(), *tip) == 1U);
    ADBHID_CHECK(identifier != nullptr && extract(report.data(), *identifier) == 7U);
    ADBHID_CHECK(x != nullptr && extract(report.data(), *x) == 100U);
    ADBHID_CHECK(y != nullptr && extract(report.data(), *y) == 200U);
    ADBHID_CHECK(pressure != nullptr && extract(report.data(), *pressure) == 1U);
    ADBHID_CHECK(scan_time != nullptr && extract(report.data(), *scan_time) == 0U);
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);
    ADBHID_CHECK(!node.dirty);

    ADBHID_CHECK(adbhid_touchscreen_contact(&node, 7U, 0U, 300, 400, nullptr) == ADBHID_OK);
    report.fill(0U);
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    // The explicit Up report keeps the same slot and final coordinates while
    // clearing Tip; it is still counted until its successful completion.
    ADBHID_CHECK(count != nullptr && extract(report.data(), *count) == 1U);
    ADBHID_CHECK(tip != nullptr && extract(report.data(), *tip) == 0U);
    ADBHID_CHECK(identifier != nullptr && extract(report.data(), *identifier) == 7U);
    ADBHID_CHECK(x != nullptr && extract(report.data(), *x) == 300U);
    ADBHID_CHECK(y != nullptr && extract(report.data(), *y) == 400U);
    ADBHID_CHECK(pressure != nullptr && extract(report.data(), *pressure) == 0U);
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);

    const auto* state_value = std::get_if<adb::detail::TouchState>(&node.state);
    ADBHID_CHECK(state_value != nullptr);
    if (state_value != nullptr) {
        ADBHID_CHECK(std::all_of(state_value->contacts.begin(), state_value->contacts.end(),
                                 [](const adb::detail::ContactState& entry) {
                                     return entry.phase == adb::detail::ContactPhase::none;
                                 }));
    }
    // Idle touch state is clean, so the public submit path suppresses a
    // zero-count report instead of sending one and reusing the previous count.
    ADBHID_CHECK(!node.dirty);
    ADBHID_CHECK(adbhid_touchscreen_contact(&node, 7U, 0U, 300, 400, nullptr) == ADBHID_ERR_PARAM);
    const adb::detail::TouchContact next_contact{8U, 500, 600, 10, 0, 0, 0};
    adbhid_touchscreen_extra next_extra{next_contact.pressure, next_contact.width,
                                        next_contact.height, next_contact.azimuth};
    ADBHID_CHECK(adbhid_touchscreen_contact(&node, next_contact.contact_id, 1U, next_contact.x,
                                            next_contact.y, &next_extra) == ADBHID_OK);
    report.fill(0U);
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(scan_time != nullptr && extract(report.data(), *scan_time) == 0U);
    adbhid_spec_release(spec);
}

void test_touchpad_button_only_and_mid_frame_guard() {
    adbhid_touchpad_options options = touchpad_options();
    options.button_count = 1U;
    adbhid_spec* spec = nullptr;
    check_battery_variant(options, &adbhid_spec_create_touchpad);
    ADBHID_CHECK(adbhid_spec_create_touchpad(&options, &spec) == ADBHID_OK);
    if (spec == nullptr)
        return;

    adbhid_node node{};
    node.spec = spec;
    adb::detail::TouchState state_value{};
    state_value.buttons.resize(1U);
    state_value.button_transitions.resize(1U);
    node.state = std::move(state_value);

    ADBHID_CHECK(adbhid_touchpad_button(&node, 1U, 1U) == ADBHID_OK);
    std::array<std::uint8_t, 128U> report{};
    std::size_t length = 0U;
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    const auto* count = field(spec, adb::hid::FieldSemantic::contact_count);
    const auto* button = field(spec, adb::hid::FieldSemantic::buttons);
    ADBHID_CHECK(count != nullptr && extract(report.data(), *count) == 0U);
    ADBHID_CHECK(button != nullptr && extract(report.data(), *button) == 1U);
    ADBHID_CHECK(adbhid_touchpad_button(&node, 1U, 0U) == ADBHID_ERR_BUSY);
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);

    auto* touch = std::get_if<adb::detail::TouchState>(&node.state);
    ADBHID_CHECK(touch != nullptr);
    if (touch != nullptr) {
        touch->packet_cursor = 1U;
        ADBHID_CHECK(adbhid_touchpad_button(&node, 1U, 0U) == ADBHID_ERR_BUSY);
        ADBHID_CHECK(touch->buttons[0] == 1U);
        touch->packet_cursor = 0U;
    }

    ADBHID_CHECK(adbhid_touchpad_button(&node, 1U, 0U) == ADBHID_OK);
    report.fill(0U);
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(count != nullptr && extract(report.data(), *count) == 0U);
    ADBHID_CHECK(button != nullptr && extract(report.data(), *button) == 0U);
    adbhid_spec_release(spec);
}

} // namespace profile_test
