// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* The "profiles" suite: the checks every profile shares (rejected options, error fields
 * that name the profile, the ABI profile numbers), then the per-profile tests of the
 * test_profiles_*.cpp files next to this one. */
#include "unit/profile_support.hpp"

#include <string_view>

namespace profile_test {

// Every options error names the structure the caller filled in, not the
// implementation two profiles share.
void test_error_fields_name_their_profile() {
    const auto field_starts_with = [](const std::string_view prefix) {
        const char* field = adbhid_last_error()->field;
        return field != nullptr && std::string_view(field).substr(0, prefix.size()) == prefix;
    };
    adbhid_spec* spec = nullptr;
    adbhid_touchscreen_options touchscreen = touchscreen_options();
    touchscreen.x = {};
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&touchscreen, &spec) != ADBHID_OK);
    ADBHID_CHECK(field_starts_with("touchscreen"));
    adbhid_touchpad_options touchpad = touchpad_options();
    touchpad.x = {};
    ADBHID_CHECK(adbhid_spec_create_touchpad(&touchpad, &spec) != ADBHID_OK);
    ADBHID_CHECK(field_starts_with("touchpad"));
    adbhid_pen_options pen{};
    pen.struct_size = static_cast<std::uint32_t>(sizeof(pen));
    ADBHID_CHECK(adbhid_spec_create_pen(&pen, &spec) != ADBHID_OK);
    ADBHID_CHECK(field_starts_with("pen"));
    adbhid_digitizer_options digitizer{};
    digitizer.struct_size = static_cast<std::uint32_t>(sizeof(digitizer));
    ADBHID_CHECK(adbhid_spec_create_digitizer(&digitizer, &spec) != ADBHID_OK);
    ADBHID_CHECK(field_starts_with("digitizer"));
}

} // namespace profile_test

void test_profiles() {
    using profile_test::keyboard_options;
    using profile_test::touchpad_options;
    using profile_test::touchscreen_options;
    adbhid_keyboard_options zero{};
    auto* spec = reinterpret_cast<adbhid_spec*>(static_cast<std::uintptr_t>(1U));
    ADBHID_CHECK(adbhid_spec_create_keyboard(&zero, &spec) != ADBHID_OK);
    ADBHID_CHECK(spec == nullptr);
    ADBHID_CHECK(adbhid_spec_create_keyboard(&zero, nullptr) == ADBHID_ERR_PARAM);

    adbhid_keyboard_options invalid_keyboard = keyboard_options();
    invalid_keyboard.report_id.reserved8[0] = 1U;
    ADBHID_CHECK(adbhid_spec_create_keyboard(&invalid_keyboard, &spec) == ADBHID_ERR_PARAM);
    invalid_keyboard = keyboard_options();
    invalid_keyboard.usage_minimum = 1U;
    ADBHID_CHECK(adbhid_spec_create_keyboard(&invalid_keyboard, &spec) == ADBHID_ERR_PARAM);
    invalid_keyboard = keyboard_options();
    invalid_keyboard.usage_maximum =
        static_cast<std::uint16_t>(invalid_keyboard.usage_minimum - 1U);
    ADBHID_CHECK(adbhid_spec_create_keyboard(&invalid_keyboard, &spec) == ADBHID_ERR_PARAM);
    invalid_keyboard = keyboard_options();
    invalid_keyboard.usage_maximum = 0xE0U;
    ADBHID_CHECK(adbhid_spec_create_keyboard(&invalid_keyboard, &spec) == ADBHID_ERR_PARAM);

    profile_test::test_keyboard_nkro_concurrent_keys();
    profile_test::test_keyboard_bitmap_and_lifecycle_transitions();
    profile_test::test_mouse_delta_splitting_and_consumption();
    profile_test::test_usage_control_semantics();
    profile_test::test_hat_domain();
    profile_test::test_controller_dpad_and_extended_axes();
    profile_test::test_physical_properties_and_reset();
    profile_test::test_field_span_padding();
    profile_test::test_touch_units_feature_and_manifest_status();
    profile_test::test_touch_azimuth();
    profile_test::test_touch_packets();
    profile_test::test_touch_lift_frame_and_idle_suppression();
    profile_test::test_touchpad_button_only_and_mid_frame_guard();
    profile_test::test_pen_away_coordinates();
    profile_test::test_pen_switch();
    profile_test::test_raw_report_id_order();
    profile_test::test_raw_output_and_feature();
    profile_test::test_raw_report_table_report_id_rules();
    profile_test::test_raw_factory_bounds_before_allocation();
    profile_test::test_send_time_report_validation();
    profile_test::test_battery_builder();
    profile_test::test_battery_options();
    profile_test::test_battery_state();
    profile_test::test_error_fields_name_their_profile();

    adbhid_touchscreen_options invalid_touch = touchscreen_options();
    invalid_touch.contact_id = {1, 15, 4U, {}};
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&invalid_touch, &spec) == ADBHID_ERR_PARAM);

    adbhid_touchpad_options invalid_touchpad = touchpad_options();
    invalid_touchpad.button_count = 65536U;
    ADBHID_CHECK(adbhid_spec_create_touchpad(&invalid_touchpad, &spec) == ADBHID_ERR_OVERFLOW);

    adbhid_touchpad_options buttonless = touchpad_options();
    buttonless.button_count = 0U;
    ADBHID_CHECK(adbhid_spec_create_touchpad(&buttonless, &spec) == ADBHID_OK);
    if (spec != nullptr) {
        adbhid_capability_manifest manifest{};
        manifest.struct_size = static_cast<std::uint32_t>(sizeof(manifest));
        ADBHID_CHECK(adbhid_spec_manifest(spec, &manifest) == ADBHID_OK);
        ADBHID_CHECK(manifest.profile_kind == ADBHID_PROFILE_TOUCHPAD);
        ADBHID_CHECK(manifest.android_status == ADBHID_ANDROID_CONDITIONAL);
    }
    adbhid_spec_release(spec);
    spec = nullptr;

    // The profile numbers are part of the ABI.
    ADBHID_CHECK(ADBHID_PROFILE_KEYBOARD == 1 && ADBHID_PROFILE_MOUSE == 2 &&
                 ADBHID_PROFILE_TOUCHSCREEN == 3 && ADBHID_PROFILE_TOUCHPAD == 4 &&
                 ADBHID_PROFILE_PEN == 5 && ADBHID_PROFILE_DIGITIZER == 6 &&
                 ADBHID_PROFILE_GAMEPAD == 7 && ADBHID_PROFILE_TOGGLE == 8 &&
                 ADBHID_PROFILE_RAW == 9);
}
