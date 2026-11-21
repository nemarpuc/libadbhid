// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * The keyboard profile (HID Usage Tables: Keyboard/Keypad and Consumer): its Spec factory.
 */

#include "profiles/spec_support.hpp"

using namespace adb::spec_build;

extern "C" {

static adbhid_result adbhid_spec_create_keyboard_impl(const adbhid_keyboard_options* options,
                                                      adbhid_spec** out_spec) {
    adb::detail::clear_error();
    if (options == nullptr ||
        !adb::detail::valid_struct(options, options == nullptr ? 0U : options->struct_size,
                                   static_cast<std::uint32_t>(sizeof(*options)),
                                   "keyboard_options")) {
        return ADBHID_ERR_PARAM;
    }
    if (options->reserved != 0U || !validate_report_id(options->report_id, "keyboard.report_id")) {
        set_error(ADBHID_ERR_PARAM, "keyboard.reserved", "reserved must be zero.");
        return ADBHID_ERR_PARAM;
    }
    if (options->usage_minimum < 0x04U || options->usage_maximum < options->usage_minimum) {
        set_error(ADBHID_ERR_PARAM, "keyboard.usage_range",
                  "The declared non-modifier Usage range must be ordered and exclude the reserved "
                  "keyboard error selectors 0x00 through 0x03.");
        return ADBHID_ERR_PARAM;
    }
    if (options->usage_minimum <= adb::hid::usage::keyboard_right_gui &&
        options->usage_maximum >= adb::hid::usage::keyboard_left_control) {
        set_error(ADBHID_ERR_PARAM, "keyboard.usage_range",
                  "The non-modifier bitmap cannot duplicate modifier Usages 0xE0 through 0xE7.");
        return ADBHID_ERR_PARAM;
    }

    adb::detail::KeyboardConfig config{};
    config.options = *options;
    const BatteryRequest battery{options->enable_battery, options->battery, options->report_id};
    if (!validate_battery(battery, kKeyboardBatteryNames)) {
        return ADBHID_ERR_PARAM;
    }
    return build_generated_spec(
        GeneratedSpecIdentity{ADBHID_PROFILE_KEYBOARD, ADBHID_ANDROID_CONDITIONAL}, config, battery,
        [=](DescriptorBuilder& builder) {
            if (!builder.begin_application(adb::hid::usage::page_generic_desktop,
                                           adb::hid::usage::keyboard) ||
                !builder.set_report_id(options->report_id.enabled == 1U,
                                       options->report_id.value) ||
                !builder.variable_range(
                    adb::hid::usage::page_keyboard, adb::hid::usage::keyboard_left_control,
                    adb::hid::usage::keyboard_right_gui, 1U, FieldSemantic::modifier) ||
                !builder.variable_range(adb::hid::usage::page_keyboard, options->usage_minimum,
                                        options->usage_maximum, 1U, FieldSemantic::key_bitmap)) {
                return false;
            }
            pad_report(builder);
            return builder.end_collection();
        },
        out_spec);
}

adbhid_result ADBHID_CALL adbhid_spec_create_keyboard(const adbhid_keyboard_options* options,
                                                      adbhid_spec** out_spec) {
    return abi_spec_factory(out_spec, "spec.create_keyboard",
                            [&] { return adbhid_spec_create_keyboard_impl(options, out_spec); });
}

} // extern "C"
