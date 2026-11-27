// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Proves the public header and exported entry points are usable from C; the
 * connection's behavior is covered by the sim suite (fake adb server). */
#include "adbhid.h"

#include <stdint.h>

/* These assertions are part of the ABI gate, not platform-behaviour claims.
 * They remain true even when a consumer enables a short-enum compiler mode. */
_Static_assert(sizeof(adbhid_result) == sizeof(int32_t), "adbhid_result ABI width");
_Static_assert(sizeof(adbhid_event_mode) == sizeof(int32_t), "adbhid_event_mode ABI width");
_Static_assert(sizeof(adbhid_event_kind) == sizeof(int32_t), "adbhid_event_kind ABI width");
_Static_assert(sizeof(adbhid_report_type) == sizeof(int32_t), "adbhid_report_type ABI width");
_Static_assert(sizeof(adbhid_control_direction) == sizeof(int32_t),
               "adbhid_control_direction ABI width");
_Static_assert(sizeof(adbhid_control_action) == sizeof(int32_t), "adbhid_control_action ABI width");
_Static_assert(sizeof(adbhid_control_rule_action) == sizeof(int32_t),
               "adbhid_control_rule_action ABI width");
_Static_assert(sizeof(adbhid_log_level) == sizeof(int32_t), "adbhid_log_level ABI width");
_Static_assert(sizeof(adbhid_profile_kind) == sizeof(int32_t), "adbhid_profile_kind ABI width");
_Static_assert(sizeof(adbhid_android_status) == sizeof(int32_t), "adbhid_android_status ABI width");
_Static_assert(sizeof(adbhid_axis_role) == sizeof(int32_t), "adbhid_axis_role ABI width");
_Static_assert(sizeof(adbhid_dpad_representation) == sizeof(int32_t),
               "adbhid_dpad_representation ABI width");
_Static_assert(sizeof(adbhid_usage_semantic) == sizeof(int32_t), "adbhid_usage_semantic ABI width");

int main(void) {
    adbhid_device_options device;
    device.validate_reports = 1U;
    adbhid_device_options_init(&device);
    adbhid_touchpad_options touchpad;
    adbhid_touchpad_options_init(&touchpad);
    adbhid_capability_manifest manifest;
    adbhid_capability_manifest_init(&manifest);
    adbhid_keyboard_options_init(NULL);
    const int initialized = device.struct_size == sizeof(device) && device.validate_reports == 0U &&
                            touchpad.struct_size == sizeof(touchpad) &&
                            manifest.struct_size == sizeof(manifest);
    return initialized && ADBHID_OK == 0 && ADBHID_ERR_INTERNAL == 16 &&
                   ADBHID_USAGE_NAMED_ARRAY == 10
               ? 0
               : 1;
}
