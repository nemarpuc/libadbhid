#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
"""Compare the compiler-observed public C ABI with the golden schema.

The ADBHID_VERSION_* entries in GOLDEN_CONSTANTS track the version recorded
in include/adbhid.h and are the only part of this file that changes across
releases; tools/release/sync_version.py keeps them in sync.
"""

from __future__ import annotations

import ctypes as c
import subprocess
import sys
from pathlib import Path


I32 = c.c_int32
U8 = c.c_uint8
U16 = c.c_uint16
U32 = c.c_uint32
U64 = c.c_uint64
SIZE = c.c_size_t
CHAR_PTR = c.c_char_p
VOID_PTR = c.c_void_p
U8_PTR = c.POINTER(U8)
U16_PTR = c.POINTER(U16)
I32_PTR = c.POINTER(I32)
CHAR_PTR_PTR = c.POINTER(CHAR_PTR)
LOG_SINK = c.CFUNCTYPE(None, VOID_PTR, I32, CHAR_PTR)
EVENT_SINK = c.CFUNCTYPE(None, VOID_PTR, VOID_PTR)


class ErrorDetail(c.Structure):
    _fields_ = [
        ("code", I32),
        ("field", CHAR_PTR),
        ("reason", CHAR_PTR),
        ("transport_status", I32),
        ("request", I32),
        ("node_id", U16),
        ("report_id", U16),
        ("hid_id", U16),
        ("reserved16", U16),
        ("offset", U32),
        ("length", U32),
    ]


class ContextOptions(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("event_mode", I32),
        ("log_level", I32),
        ("log_sink", LOG_SINK),
        ("log_user", VOID_PTR),
        ("server_host", CHAR_PTR),
        ("server_port", U16),
        ("reserved16", U16),
        ("reserved32", U32),
    ]


class DeviceInfo(c.Structure):
    _fields_ = [
        ("serial", CHAR_PTR),
        ("state", CHAR_PTR),
        ("product", CHAR_PTR),
        ("model", CHAR_PTR),
        ("device", CHAR_PTR),
        ("transport_id", CHAR_PTR),
    ]


class LinuxHidPolicy(c.Structure):
    _fields_ = [
        ("descriptor_bytes", U32),
        ("fields_per_report", U32),
        ("global_stack_depth", U32),
        ("report_size_bits", U32),
        ("usages", U64),
        ("report_data_bits", U64),
    ]


class DeviceOptions(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("agent_directory", CHAR_PTR),
        ("connect_timeout_ms", U32),
        ("maximum_report_bytes", U32),
        ("linux_hid", LinuxHidPolicy),
        ("validate_reports", U32),
        ("reserved32", U32),
        ("event_sink", EVENT_SINK),
        ("event_user", VOID_PTR),
    ]


class Identity(c.Structure):
    _fields_ = [
        ("name", CHAR_PTR),
        ("phys", CHAR_PTR),
        ("uniq", CHAR_PTR),
        ("bus", U32),
        ("vendor", U32),
        ("product", U32),
        ("version", U32),
        ("country", U32),
        ("reserved", U32),
    ]


class ControlRule(c.Structure):
    _fields_ = [
        ("direction", I32),
        ("match_report_type", U32),
        ("report_type", I32),
        ("match_report_id", U32),
        ("report_id", U32),
        ("action", I32),
        ("data", U8_PTR),
        ("length", SIZE),
        ("timeout_ms", U32),
        ("when_late", I32),
    ]


class Event(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("kind", I32),
        ("registration", U32),
        ("report_type", I32),
        ("report_id", U32),
        ("value", U32),
        ("control_token", U32),
        ("data", U8_PTR),
        ("length", SIZE),
    ]


class NodePlacement(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("registration", U32),
        ("reserved32", U32),
        ("identity", Identity),
        ("rules", c.POINTER(ControlRule)),
        ("rule_count", SIZE),
    ]


class CommitTimeouts(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("control_timeout_ms", U32),
        ("drain_timeout_ms", U32),
    ]


class PhysicalProperties(c.Structure):
    _fields_ = [
        ("enabled", U32),
        ("minimum", I32),
        ("maximum", I32),
        ("unit_exponent", I32),
        ("unit", U32),
    ]


class IntegerField(c.Structure):
    _fields_ = [
        ("logical_minimum", I32),
        ("logical_maximum", I32),
        ("bit_width", U32),
        ("physical", PhysicalProperties),
    ]


class ReportIdOption(c.Structure):
    _fields_ = [("enabled", U32), ("value", U8), ("reserved8", U8 * 3)]


class BatteryReport(c.Structure):
    _fields_ = [
        ("report_id", ReportIdOption),
        ("strength", IntegerField),
    ]


class KeyboardOptions(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("report_id", ReportIdOption),
        ("usage_minimum", U16),
        ("usage_maximum", U16),
        ("enable_battery", U32),
        ("battery", BatteryReport),
    ]


class MouseOptions(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("report_id", ReportIdOption),
        ("button_count", U32),
        ("x", IntegerField),
        ("y", IntegerField),
        ("enable_wheel", U32),
        ("wheel", IntegerField),
        ("enable_pan", U32),
        ("pan", IntegerField),
        ("enable_battery", U32),
        ("battery", BatteryReport),
    ]


class ToggleOptions(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("report_id", ReportIdOption),
        ("application_page", U16),
        ("application_usage", U16),
        ("field_page", U16),
        ("reserved16", U16),
        ("allowed_usages", U16_PTR),
        ("allowed_usage_count", SIZE),
        ("usage_semantics", I32_PTR),
        ("expected_linux_event_types", CHAR_PTR_PTR),
        ("expected_linux_codes", CHAR_PTR_PTR),
        ("enable_battery", U32),
        ("battery", BatteryReport),
    ]


class GamepadAxisOption(c.Structure):
    _fields_ = [
        ("role", I32),
        ("usage_page", U16),
        ("usage", U16),
        ("value", IntegerField),
        ("neutral_value", I32),
        ("expected_linux_code", CHAR_PTR),
        ("expected_android_axis", CHAR_PTR),
    ]


class GamepadOptions(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("report_id", ReportIdOption),
        ("axes", c.POINTER(GamepadAxisOption)),
        ("axis_count", SIZE),
        ("button_count", U32),
        ("button_usage_minimum", U16),
        ("dpad_representation", I32),
        ("hat_logical_minimum", I32),
        ("hat_logical_maximum", I32),
        ("hat_bit_width", U32),
        ("enable_battery", U32),
        ("battery", BatteryReport),
    ]


class TouchscreenOptions(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("report_id", ReportIdOption),
        ("maximum_contacts", U32),
        ("contacts_per_report", U32),
        ("contact_id", IntegerField),
        ("x", IntegerField),
        ("y", IntegerField),
        ("contact_count", IntegerField),
        ("enable_pressure", U32),
        ("pressure", IntegerField),
        ("enable_width", U32),
        ("width", IntegerField),
        ("enable_height", U32),
        ("height", IntegerField),
        ("enable_azimuth", U32),
        ("azimuth", IntegerField),
        ("enable_scan_time", U32),
        ("scan_time", IntegerField),
        ("scan_time_unit_100us", U32),
        ("enable_contact_count_maximum_feature_declaration", U32),
        ("enable_multi_packet_frames", U32),
        ("enable_battery", U32),
        ("battery", BatteryReport),
    ]


class TouchpadOptions(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("report_id", ReportIdOption),
        ("maximum_contacts", U32),
        ("contacts_per_report", U32),
        ("contact_id", IntegerField),
        ("x", IntegerField),
        ("y", IntegerField),
        ("contact_count", IntegerField),
        ("enable_pressure", U32),
        ("pressure", IntegerField),
        ("enable_width", U32),
        ("width", IntegerField),
        ("enable_height", U32),
        ("height", IntegerField),
        ("enable_azimuth", U32),
        ("azimuth", IntegerField),
        ("enable_scan_time", U32),
        ("scan_time", IntegerField),
        ("scan_time_unit_100us", U32),
        ("enable_contact_count_maximum_feature_declaration", U32),
        ("enable_multi_packet_frames", U32),
        ("button_count", U32),
        ("enable_battery", U32),
        ("battery", BatteryReport),
    ]


class PenOptions(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("report_id", ReportIdOption),
        ("x", IntegerField),
        ("y", IntegerField),
        ("enable_pressure", U32),
        ("pressure", IntegerField),
        ("enable_tilt", U32),
        ("tilt_x", IntegerField),
        ("tilt_y", IntegerField),
        ("enable_twist_target_specific", U32),
        ("twist", IntegerField),
        ("barrel_usages", U16_PTR),
        ("barrel_usage_count", SIZE),
        ("enable_eraser", U32),
        ("enable_hover", U32),
        ("enable_battery", U32),
        ("battery", BatteryReport),
    ]


class DigitizerOptions(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("report_id", ReportIdOption),
        ("x", IntegerField),
        ("y", IntegerField),
        ("enable_pressure", U32),
        ("pressure", IntegerField),
        ("enable_tilt", U32),
        ("tilt_x", IntegerField),
        ("tilt_y", IntegerField),
        ("enable_twist_target_specific", U32),
        ("twist", IntegerField),
        ("barrel_usages", U16_PTR),
        ("barrel_usage_count", SIZE),
        ("enable_eraser", U32),
        ("enable_hover", U32),
        ("enable_battery", U32),
        ("battery", BatteryReport),
    ]


class RawReport(c.Structure):
    _fields_ = [
        ("report_id", ReportIdOption),
        ("wire_length", U32),
    ]


class RawOptions(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("descriptor", U8_PTR),
        ("descriptor_length", SIZE),
        ("reports", c.POINTER(RawReport)),
        ("report_count", SIZE),
        ("acknowledges_no_android_support", U32),
        ("requires_output", U32),
        ("requires_feature_response", U32),
    ]


class ReportCapability(c.Structure):
    _fields_ = [
        ("report_id", ReportIdOption),
        ("wire_length", U32),
    ]


class CapabilityManifest(c.Structure):
    _fields_ = [
        ("struct_size", U32),
        ("reserved", U32),
        ("input_supported", U32),
        ("output_supported", U32),
        ("feature_transport_supported", U32),
        ("android_status", I32),
        ("profile_kind", I32),
        ("reports", c.POINTER(ReportCapability)),
        ("report_count", SIZE),
        ("descriptor_length", SIZE),
    ]


class TouchscreenExtra(c.Structure):
    _fields_ = [
        ("pressure", I32),
        ("width", I32),
        ("height", I32),
        ("azimuth", I32),
    ]


class TouchpadExtra(c.Structure):
    _fields_ = [
        ("pressure", I32),
        ("width", I32),
        ("height", I32),
        ("azimuth", I32),
    ]


class PenSample(c.Structure):
    _fields_ = [
        ("in_range", U32),
        ("tip", U32),
        ("eraser", U32),
        ("barrel_buttons", U32),
        ("x", I32),
        ("y", I32),
        ("pressure", I32),
        ("tilt_x", I32),
        ("tilt_y", I32),
        ("twist", I32),
    ]


class DigitizerSample(c.Structure):
    _fields_ = [
        ("in_range", U32),
        ("tip", U32),
        ("eraser", U32),
        ("barrel_buttons", U32),
        ("x", I32),
        ("y", I32),
        ("pressure", I32),
        ("tilt_x", I32),
        ("tilt_y", I32),
        ("twist", I32),
    ]


GOLDEN_STRUCTS = {
    "adbhid_error_detail": ErrorDetail,
    "adbhid_context_options": ContextOptions,
    "adbhid_device_info": DeviceInfo,
    "adbhid_linux_hid_policy": LinuxHidPolicy,
    "adbhid_device_options": DeviceOptions,
    "adbhid_identity": Identity,
    "adbhid_control_rule": ControlRule,
    "adbhid_event": Event,
    "adbhid_node_placement": NodePlacement,
    "adbhid_commit_timeouts": CommitTimeouts,
    "adbhid_physical_properties": PhysicalProperties,
    "adbhid_integer_field": IntegerField,
    "adbhid_report_id_option": ReportIdOption,
    "adbhid_battery_report": BatteryReport,
    "adbhid_keyboard_options": KeyboardOptions,
    "adbhid_mouse_options": MouseOptions,
    "adbhid_toggle_options": ToggleOptions,
    "adbhid_gamepad_axis_option": GamepadAxisOption,
    "adbhid_gamepad_options": GamepadOptions,
    "adbhid_touchscreen_options": TouchscreenOptions,
    "adbhid_touchpad_options": TouchpadOptions,
    "adbhid_pen_options": PenOptions,
    "adbhid_digitizer_options": DigitizerOptions,
    "adbhid_raw_report": RawReport,
    "adbhid_raw_options": RawOptions,
    "adbhid_report_capability": ReportCapability,
    "adbhid_capability_manifest": CapabilityManifest,
    "adbhid_touchscreen_extra": TouchscreenExtra,
    "adbhid_touchpad_extra": TouchpadExtra,
    "adbhid_pen_sample": PenSample,
    "adbhid_digitizer_sample": DigitizerSample,
}


GOLDEN_CONSTANTS = {
    "ADBHID_VERSION_MAJOR": 0,
    "ADBHID_VERSION_MINOR": 1,
    "ADBHID_VERSION_PATCH": 1,
    "ADBHID_CONNECT_TIMEOUT_MS": 10000,
    "ADBHID_CONTROL_TIMEOUT_MS": 2000,
    "ADBHID_SEND_TIMEOUT_MS": 500,
    "ADBHID_DRAIN_TIMEOUT_MS": 1000,
    "ADBHID_OK": 0,
    "ADBHID_ERR_PARAM": 1,
    "ADBHID_ERR_UNSET_FIELD": 2,
    "ADBHID_ERR_UNSUPPORTED": 3,
    "ADBHID_ERR_NO_SERVER": 20,
    "ADBHID_ERR_UNAUTHORIZED": 6,
    "ADBHID_ERR_BUSY": 7,
    "ADBHID_ERR_NO_DEVICE": 8,
    "ADBHID_ERR_STALL": 9,
    "ADBHID_ERR_TIMEOUT": 10,
    "ADBHID_ERR_IO": 13,
    "ADBHID_ERR_OVERFLOW": 14,
    "ADBHID_CLOSE_PENDING": 15,
    "ADBHID_ERR_INTERNAL": 16,
    "ADBHID_ERR_NO_UHID": 17,
    "ADBHID_ERR_AGENT_EXEC": 18,
    "ADBHID_ERR_AGENT_VERSION": 19,
    "ADBHID_ERR_PROTOCOL": 4,
    "ADBHID_EVENT_CALLER_POLL": 1,
    "ADBHID_EVENT_INTERNAL_THREAD": 2,
    "ADBHID_EVENT_OUTPUT_REPORT": 1,
    "ADBHID_EVENT_SET_REPORT": 2,
    "ADBHID_EVENT_OPEN": 3,
    "ADBHID_EVENT_CLOSE": 4,
    "ADBHID_EVENT_GET_REPORT": 5,
    "ADBHID_EVENT_START": 6,
    "ADBHID_EVENT_STOP": 7,
    "ADBHID_CONTROL_GET_REPORT": 1,
    "ADBHID_CONTROL_SET_REPORT": 2,
    "ADBHID_CONTROL_ACTION_ANSWER": 2,
    "ADBHID_CONTROL_ACTION_STALL": 3,
    "ADBHID_CONTROL_ACTION_DROP": 4,
    "ADBHID_CONTROL_ANSWER": 1,
    "ADBHID_CONTROL_ACCEPT": 3,
    "ADBHID_CONTROL_ASK": 4,
    "ADBHID_CONTROL_STALL": 5,
    "ADBHID_CONTROL_MAX_TIMEOUT_MS": 5000,
    "ADBHID_REPORT_TYPE_FEATURE": 0,
    "ADBHID_REPORT_TYPE_OUTPUT": 1,
    "ADBHID_REPORT_TYPE_INPUT": 2,
    "ADBHID_LOG_DISABLED": 1,
    "ADBHID_LOG_ERROR": 2,
    "ADBHID_LOG_INFO": 3,
    "ADBHID_LOG_TRACE": 4,
    "ADBHID_PROFILE_KEYBOARD": 1,
    "ADBHID_PROFILE_MOUSE": 2,
    "ADBHID_PROFILE_TOGGLE": 8,
    "ADBHID_PROFILE_GAMEPAD": 7,
    "ADBHID_PROFILE_TOUCHSCREEN": 3,
    "ADBHID_PROFILE_PEN": 5,
    "ADBHID_PROFILE_RAW": 9,
    "ADBHID_PROFILE_TOUCHPAD": 4,
    "ADBHID_PROFILE_DIGITIZER": 6,
    "ADBHID_ANDROID_PORTABLE_CANDIDATE": 1,
    "ADBHID_ANDROID_CONDITIONAL": 2,
    "ADBHID_ANDROID_CUSTOM_SYSTEM_ONLY": 3,
    "ADBHID_ANDROID_UNSUPPORTED": 4,
    "ADBHID_ANDROID_UNKNOWN": 5,
    "ADBHID_AXIS_X": 1,
    "ADBHID_AXIS_Y": 2,
    "ADBHID_AXIS_Z": 3,
    "ADBHID_AXIS_RX": 4,
    "ADBHID_AXIS_RY": 5,
    "ADBHID_AXIS_RZ": 6,
    "ADBHID_AXIS_SLIDER": 7,
    "ADBHID_AXIS_SIMULATION_ACCELERATOR": 8,
    "ADBHID_AXIS_SIMULATION_BRAKE": 9,
    "ADBHID_AXIS_SIMULATION_STEERING": 10,
    "ADBHID_AXIS_DIAL": 11,
    "ADBHID_AXIS_WHEEL": 12,
    "ADBHID_AXIS_SIMULATION_RUDDER": 13,
    "ADBHID_AXIS_SIMULATION_THROTTLE": 14,
    "ADBHID_DPAD_NONE": 1,
    "ADBHID_DPAD_HAT": 2,
    "ADBHID_DPAD_BUTTONS": 3,
    "ADBHID_USAGE_SELECTOR_BITMAP": 1,
    "ADBHID_USAGE_ON_OFF_TOGGLE": 2,
    "ADBHID_USAGE_ON_OFF_MAINTAINED": 3,
    "ADBHID_USAGE_MOMENTARY": 4,
    "ADBHID_USAGE_ONE_SHOT": 5,
    "ADBHID_USAGE_RETRIGGER": 6,
    "ADBHID_USAGE_ON_OFF_PAIR": 7,
    "ADBHID_USAGE_LINEAR": 8,
    "ADBHID_USAGE_DYNAMIC_VALUE": 9,
    "ADBHID_USAGE_NAMED_ARRAY": 10,
}


def expected_values() -> dict[str, int]:
    result = dict(GOLDEN_CONSTANTS)
    for public_name, structure in GOLDEN_STRUCTS.items():
        result[f"{public_name}.size"] = c.sizeof(structure)
        for field_name, _field_type in structure._fields_:
            result[f"{public_name}.{field_name}"] = getattr(structure, field_name).offset
    return result


def parse_observed(output: str) -> dict[str, int]:
    result: dict[str, int] = {}
    for line in output.splitlines():
        key, separator, value = line.partition("=")
        if not separator or key in result:
            raise ValueError(f"malformed or duplicate layout-oracle line: {line!r}")
        result[key] = int(value)
    return result


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: check_abi_golden.py LAYOUT_ORACLE", file=sys.stderr)
        return 2
    executable = Path(sys.argv[1])
    completed = subprocess.run(
        [str(executable)], check=True, text=True, stdout=subprocess.PIPE
    )
    observed = parse_observed(completed.stdout)
    expected = expected_values()
    failed = False
    for key in sorted(expected.keys() - observed.keys()):
        print(f"ABI oracle omitted {key}", file=sys.stderr)
        failed = True
    for key in sorted(observed.keys() - expected.keys()):
        print(f"ABI oracle added unknown entry {key}", file=sys.stderr)
        failed = True
    for key in sorted(expected.keys() & observed.keys()):
        if observed[key] != expected[key]:
            print(
                f"ABI drift: {key}: observed {observed[key]}, "
                f"expected {expected[key]}",
                file=sys.stderr,
            )
            failed = True
    if failed:
        return 1
    print(
        f"C ABI matches: {len(GOLDEN_STRUCTS)} structures, "
        f"{len(GOLDEN_CONSTANTS)} constants"
    )
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
