// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Mouse: relative deltas split across reports and consumed, physical properties and
 * their reset, and padding that keeps a field within four bytes. */
#include "unit/profile_support.hpp"

namespace profile_test {

void test_mouse_delta_splitting_and_consumption() {
    adbhid_mouse_options options{};
    options.struct_size = static_cast<std::uint32_t>(sizeof(options));
    options.button_count = 1U;
    options.x = {-127, 127, 8U, {}};
    options.y = {-127, 127, 8U, {}};
    options.enable_wheel = 1U;
    options.wheel = {-31, 31, 8U, {}};
    options.enable_pan = 1U;
    options.pan = {-15, 15, 8U, {}};
    adbhid_spec* spec = nullptr;
    check_battery_variant(options, &adbhid_spec_create_mouse);
    ADBHID_CHECK(adbhid_spec_create_mouse(&options, &spec) == ADBHID_OK);
    if (spec == nullptr)
        return;

    adbhid_node node{};
    node.spec = spec;
    adb::detail::MouseState state_value{};
    state_value.buttons.resize(1U);
    state_value.button_transitions.resize(1U);
    node.state = std::move(state_value);
    ADBHID_CHECK(adbhid_mouse_move(&node, 300, -300) == ADBHID_OK);
    ADBHID_CHECK(adbhid_mouse_scroll(&node, 95, -34) == ADBHID_OK);

    const auto* x = field(spec, adb::hid::FieldSemantic::x);
    const auto* y = field(spec, adb::hid::FieldSemantic::y);
    const auto* wheel = field(spec, adb::hid::FieldSemantic::wheel);
    const auto* pan = field(spec, adb::hid::FieldSemantic::pan);
    std::array<std::uint8_t, 16U> report{};
    std::size_t length = 0U;
    const std::array<std::int32_t, 4U> expected_x{127, 127, 46, 0};
    const std::array<std::int32_t, 4U> expected_y{-127, -127, -46, 0};
    const std::array<std::int32_t, 4U> expected_wheel{31, 31, 31, 2};
    const std::array<std::int32_t, 4U> expected_pan{-15, -15, -4, 0};
    for (std::size_t index = 0U; index < expected_x.size(); ++index) {
        report.fill(0U);
        ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                     ADBHID_OK);
        ADBHID_CHECK(x != nullptr &&
                     extract(report.data(), *x) == static_cast<std::uint8_t>(expected_x[index]));
        ADBHID_CHECK(y != nullptr &&
                     extract(report.data(), *y) == static_cast<std::uint8_t>(expected_y[index]));
        ADBHID_CHECK(wheel != nullptr && extract(report.data(), *wheel) ==
                                             static_cast<std::uint8_t>(expected_wheel[index]));
        ADBHID_CHECK(pan != nullptr && extract(report.data(), *pan) ==
                                           static_cast<std::uint8_t>(expected_pan[index]));
        adb::detail::transfer_complete(&node, ADBHID_OK, 0);
        ADBHID_CHECK(node.dirty == (index + 1U < expected_x.size()));
    }

    report.fill(0xFFU);
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(x != nullptr && extract(report.data(), *x) == 0U);
    ADBHID_CHECK(y != nullptr && extract(report.data(), *y) == 0U);
    ADBHID_CHECK(wheel != nullptr && extract(report.data(), *wheel) == 0U);
    ADBHID_CHECK(pan != nullptr && extract(report.data(), *pan) == 0U);
    ADBHID_CHECK(!node.dirty);
    ADBHID_CHECK(adbhid_mouse_button(&node, 1U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_mouse_button(&node, 1U, 0U) == ADBHID_ERR_BUSY);
    adb::detail::transfer_complete(&node, ADBHID_ERR_IO, 1);
    ADBHID_CHECK(adbhid_mouse_button(&node, 1U, 0U) == ADBHID_OK);
    adbhid_spec_release(spec);
}

void test_physical_properties_and_reset() {
    adbhid_mouse_options options{};
    options.struct_size = static_cast<std::uint32_t>(sizeof(options));
    options.button_count = 1U;
    options.x = {-127, 127, 8U, {1U, -10, 10, -2, 0x11U}};
    options.y = {-127, 127, 8U, {}};
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_mouse(&options, &spec) == ADBHID_OK);
    if (spec != nullptr) {
        const auto* x = field(spec, adb::hid::FieldSemantic::x);
        const auto* y = field(spec, adb::hid::FieldSemantic::y);
        ADBHID_CHECK(x != nullptr && x->physical.enabled == 1U && x->physical.minimum == -10 &&
                     x->physical.maximum == 10 && x->physical.unit_exponent == -2 &&
                     x->physical.unit == 0x11U);
        ADBHID_CHECK(y != nullptr && y->physical.enabled == 0U && y->physical.minimum == 0 &&
                     y->physical.maximum == 0 && y->physical.unit_exponent == 0 &&
                     y->physical.unit == 0U);
        ADBHID_CHECK(has_sequence(spec->descriptor,
                                  {0x35U, 0xF6U, 0x45U, 0x0AU, 0x55U, 0x0EU, 0x65U, 0x11U}));
        ADBHID_CHECK(has_sequence(spec->descriptor, {0x81U, 0x06U, 0x35U, 0x00U, 0x45U, 0x00U,
                                                     0x55U, 0x00U, 0x65U, 0x00U}));
    }
    adbhid_spec_release(spec);

    options.x.physical.maximum = -10;
    ADBHID_CHECK(adbhid_spec_create_mouse(&options, &spec) == ADBHID_ERR_PARAM);
    options.x.physical = {1U, -10, 10, 8, 0x11U};
    ADBHID_CHECK(adbhid_spec_create_mouse(&options, &spec) == ADBHID_ERR_PARAM);
    options.x.physical = {1U, -10, 10, -2, 0U};
    ADBHID_CHECK(adbhid_spec_create_mouse(&options, &spec) == ADBHID_ERR_PARAM);
    options.x.physical = {1U, -10, 10, -2, 0x05U};
    ADBHID_CHECK(adbhid_spec_create_mouse(&options, &spec) == ADBHID_ERR_PARAM);
    options.x.physical = {0U, 0, 1, 0, 0U};
    ADBHID_CHECK(adbhid_spec_create_mouse(&options, &spec) == ADBHID_ERR_PARAM);
}

void test_field_span_padding() {
    // X ends mid-byte, so a 32-bit Y right behind it would touch five bytes.
    adbhid_mouse_options mouse{};
    mouse.struct_size = static_cast<std::uint32_t>(sizeof(mouse));
    mouse.button_count = 1U;
    mouse.x = {-1073741823, 1073741823, 31U, {}};
    mouse.y = {-2147483647, 2147483647, 32U, {}};
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_mouse(&mouse, &spec) == ADBHID_OK);
    if (spec != nullptr) {
        const auto* x = field(spec, adb::hid::FieldSemantic::x);
        const auto* y = field(spec, adb::hid::FieldSemantic::y);
        ADBHID_CHECK(x != nullptr && x->bit_offset == 8U);
        ADBHID_CHECK(y != nullptr && y->bit_offset == 40U);
    }
    adbhid_spec_release(spec);
    spec = nullptr;

    // Fields that already fit keep their packed positions.
    mouse.x = {-127, 127, 8U, {}};
    mouse.y = {-2047, 2047, 12U, {}};
    ADBHID_CHECK(adbhid_spec_create_mouse(&mouse, &spec) == ADBHID_OK);
    if (spec != nullptr) {
        const auto* y = field(spec, adb::hid::FieldSemantic::y);
        ADBHID_CHECK(y != nullptr && y->bit_offset == 16U);
    }
    adbhid_spec_release(spec);
    spec = nullptr;

    // A 4-bit Contact Identifier followed by a 31-bit X.
    adbhid_touchscreen_options touch{};
    touch.struct_size = static_cast<std::uint32_t>(sizeof(touch));
    touch.maximum_contacts = 1U;
    touch.contacts_per_report = 1U;
    touch.contact_id = {0, 15, 4U, {}};
    touch.x = {0, 2147483646, 31U, {}};
    touch.y = {0, 2559, 12U, {}};
    touch.contact_count = {0, 1, 1U, {}};
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&touch, &spec) == ADBHID_OK);
    if (spec != nullptr) {
        const auto* x = field(spec, adb::hid::FieldSemantic::x);
        ADBHID_CHECK(x != nullptr && x->bit_offset % 8U == 0U);
    }
    adbhid_spec_release(spec);
}

} // namespace profile_test
