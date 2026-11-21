// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Pen and digitizer: coordinates while away, and switching between tools. */
#include "unit/profile_support.hpp"

namespace profile_test {

void test_pen_away_coordinates() {
    const std::array<std::uint16_t, 1> barrels{0x44U};
    adbhid_pen_options options{};
    options.struct_size = static_cast<std::uint32_t>(sizeof(options));
    options.report_id = {0U, 0U, {0U, 0U, 0U}};
    options.x = {0, 1000, 16U, {}};
    options.y = {0, 1000, 16U, {}};
    options.enable_pressure = 1U;
    options.pressure = {0, 255, 8U, {}};
    options.barrel_usages = barrels.data();
    options.barrel_usage_count = barrels.size();
    options.enable_hover = 1U;
    adbhid_spec* spec = nullptr;
    check_battery_variant(options, &adbhid_spec_create_pen);
    ADBHID_CHECK(adbhid_spec_create_pen(&options, &spec) == ADBHID_OK);
    if (spec == nullptr)
        return;
    const auto* x = field(spec, adb::hid::FieldSemantic::x);
    const auto* y = field(spec, adb::hid::FieldSemantic::y);
    ADBHID_CHECK(x != nullptr && y != nullptr);
    std::array<std::uint8_t, 128> report{};
    std::size_t length = 0U;
    adbhid_node node{};
    node.spec = spec;
    node.state = adb::detail::PenState{};
    adbhid_pen_sample sample{};
    sample.in_range = 1U;
    sample.x = 100;
    sample.y = 200;
    ADBHID_CHECK(adbhid_pen_update(&node, &sample) == ADBHID_OK);
    node.transfer_inflight.store(true);
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);
    // The away report carries the sample's own X/Y, not the last position.
    sample.in_range = 0U;
    sample.x = 500;
    sample.y = 600;
    ADBHID_CHECK(adbhid_pen_update(&node, &sample) == ADBHID_OK);
    report.fill(0U);
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    const auto* range = field(spec, adb::hid::FieldSemantic::in_range);
    ADBHID_CHECK(range != nullptr && extract(report.data(), *range) == 0U);
    ADBHID_CHECK(x != nullptr && extract(report.data(), *x) == 500U);
    ADBHID_CHECK(y != nullptr && extract(report.data(), *y) == 600U);
    adbhid_spec_release(spec);
}

void test_pen_switch() {
    const std::array<std::uint16_t, 1> barrels{0x44U};
    adbhid_pen_options options{};
    options.struct_size = static_cast<std::uint32_t>(sizeof(options));
    options.report_id = {0U, 0U, {0U, 0U, 0U}};
    options.x = {0, 1000, 16U, {}};
    options.y = {0, 1000, 16U, {}};
    options.enable_pressure = 1U;
    options.pressure = {0, 255, 8U, {}};
    options.enable_tilt = 0U;
    options.enable_twist_target_specific = 0U;
    options.barrel_usages = barrels.data();
    options.barrel_usage_count = barrels.size();
    options.enable_eraser = 1U;
    options.enable_hover = 1U;
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_pen(&options, &spec) == ADBHID_OK);
    if (spec == nullptr)
        return;
    adbhid_capability_manifest manifest{};
    manifest.struct_size = static_cast<std::uint32_t>(sizeof(manifest));
    ADBHID_CHECK(adbhid_spec_manifest(spec, &manifest) == ADBHID_OK);
    ADBHID_CHECK(manifest.android_status == ADBHID_ANDROID_PORTABLE_CANDIDATE);
    adbhid_node node{};
    node.spec = spec;
    adb::detail::PenState state_value{};
    state_value.emitted.in_range = 1U;
    state_value.emitted.barrel_buttons = 1U;
    state_value.emitted.x = 100;
    state_value.emitted.y = 200;
    node.state = state_value;
    adbhid_pen_sample sample{};
    sample.in_range = 1U;
    sample.eraser = 1U;
    sample.barrel_buttons = 1U;
    sample.x = 100;
    sample.y = 200;
    ADBHID_CHECK(adbhid_pen_update(&node, &sample) == ADBHID_OK);
    sample.in_range = 0U;
    ADBHID_CHECK(adbhid_pen_update(&node, &sample) == ADBHID_ERR_BUSY);
    std::array<std::uint8_t, 128> report{};
    std::size_t length = 0U;
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    const auto* range = field(spec, adb::hid::FieldSemantic::in_range);
    const auto* invert = field(spec, adb::hid::FieldSemantic::eraser);
    const auto* barrel = field(spec, adb::hid::FieldSemantic::buttons);
    const auto* tip = field(spec, adb::hid::FieldSemantic::tip);
    ADBHID_CHECK(invert != nullptr && tip != nullptr && range != nullptr &&
                 invert->bit_offset < tip->bit_offset && tip->bit_offset < range->bit_offset);
    ADBHID_CHECK(range != nullptr && extract(report.data(), *range) == 0U);
    ADBHID_CHECK(invert != nullptr && extract(report.data(), *invert) == 0U);
    ADBHID_CHECK(barrel != nullptr && extract(report.data(), *barrel) == 0U);
    // Model the order-sensitive tool selection in Android common commit
    // 35556bed836f8dc07ac55f69c8d17dce3e7f0e25. Departure releases both tools;
    // Invert must then be processed before In Range on eraser re-entry.
    PinnedLinuxPenTools tools{false, true, false};
    apply_pinned_linux_pen_report(spec, report.data(), &tools);
    ADBHID_CHECK(!tools.pen && !tools.rubber);
    node.transfer_inflight.store(true);
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(range != nullptr && extract(report.data(), *range) == 1U);
    ADBHID_CHECK(invert != nullptr && extract(report.data(), *invert) == 1U);
    apply_pinned_linux_pen_report(spec, report.data(), &tools);
    ADBHID_CHECK(!tools.pen && tools.rubber);

    // Commit the eraser-side arrival, then leave range without making the
    // caller clear the remembered tool selector. The wire report must still
    // clear Invert so current Linux tool state can release BTN_TOOL_RUBBER.
    node.transfer_inflight.store(true);
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);
    sample.in_range = 0U;
    ADBHID_CHECK(adbhid_pen_update(&node, &sample) == ADBHID_OK);
    report.fill(0U);
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    const auto* pressure = field(spec, adb::hid::FieldSemantic::pressure);
    ADBHID_CHECK(range != nullptr && extract(report.data(), *range) == 0U);
    ADBHID_CHECK(tip != nullptr && extract(report.data(), *tip) == 0U);
    ADBHID_CHECK(invert != nullptr && extract(report.data(), *invert) == 0U);
    ADBHID_CHECK(barrel != nullptr && extract(report.data(), *barrel) == 0U);
    ADBHID_CHECK(pressure != nullptr && extract(report.data(), *pressure) == 0U);

    // Re-enter on the remembered eraser side, then switch back to the pen side.
    node.transfer_inflight.store(true);
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);
    sample.in_range = 1U;
    sample.eraser = 1U;
    ADBHID_CHECK(adbhid_pen_update(&node, &sample) == ADBHID_OK);
    report.fill(0U);
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(range != nullptr && extract(report.data(), *range) == 1U);
    ADBHID_CHECK(invert != nullptr && extract(report.data(), *invert) == 1U);
    node.transfer_inflight.store(true);
    adb::detail::transfer_complete(&node, ADBHID_OK, 0);
    sample.eraser = 0U;
    ADBHID_CHECK(adbhid_pen_update(&node, &sample) == ADBHID_OK);
    report.fill(0U);
    ADBHID_CHECK(adb::detail::serialize_node(&node, report.data(), report.size(), &length) ==
                 ADBHID_OK);
    ADBHID_CHECK(range != nullptr && extract(report.data(), *range) == 0U);
    ADBHID_CHECK(invert != nullptr && extract(report.data(), *invert) == 0U);
    ADBHID_CHECK(barrel != nullptr && extract(report.data(), *barrel) == 0U);
    adbhid_spec_release(spec);

    adbhid_digitizer_options digitizer{};
    digitizer.struct_size = static_cast<std::uint32_t>(sizeof(digitizer));
    digitizer.report_id = options.report_id;
    digitizer.x = options.x;
    digitizer.y = options.y;
    digitizer.enable_pressure = options.enable_pressure;
    digitizer.pressure = options.pressure;
    digitizer.barrel_usages = options.barrel_usages;
    digitizer.barrel_usage_count = options.barrel_usage_count;
    digitizer.enable_eraser = options.enable_eraser;
    digitizer.enable_hover = options.enable_hover;
    spec = nullptr;
    check_battery_variant(digitizer, &adbhid_spec_create_digitizer);
    ADBHID_CHECK(adbhid_spec_create_digitizer(&digitizer, &spec) == ADBHID_OK);
    if (spec != nullptr) {
        manifest = {};
        manifest.struct_size = static_cast<std::uint32_t>(sizeof(manifest));
        ADBHID_CHECK(adbhid_spec_manifest(spec, &manifest) == ADBHID_OK);
        ADBHID_CHECK(manifest.profile_kind == ADBHID_PROFILE_DIGITIZER);
        ADBHID_CHECK(manifest.android_status == ADBHID_ANDROID_CONDITIONAL);
        adbhid_node digitizer_node{};
        digitizer_node.spec = spec;
        digitizer_node.state = adb::detail::PenState{};
        digitizer_node.transfer_inflight.store(true);
        adb::detail::transfer_complete(&digitizer_node, ADBHID_OK, 0);
        adbhid_digitizer_sample digitizer_sample{};
        digitizer_sample.in_range = 1U;
        digitizer_sample.x = 10;
        digitizer_sample.y = 20;
        ADBHID_CHECK(adbhid_digitizer_update(&digitizer_node, &digitizer_sample) == ADBHID_OK);
        digitizer_sample.in_range = 0U;
        ADBHID_CHECK(adbhid_digitizer_update(&digitizer_node, &digitizer_sample) !=
                     ADBHID_ERR_PARAM);
        adbhid_spec_release(spec);
    }
}

} // namespace profile_test
