#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
"""The raw-ABI form of keyboard.py: every call and every value spelled out.

Press and release the letter "a" on the first device the adb server lists.

Open a text field on the phone first. Every value below is the program's own choice; none is a
default of the library (the limits they sit within are in docs/LIMITS.md). The phone needs USB
debugging on and the adb server running; docs/QUICKSTART.md says how.
"""

from __future__ import annotations

import ctypes as c
import sys
import time

from adbhid import Error, check
from adbhid.native import (
    ADBHID_EVENT_INTERNAL_THREAD,
    ADBHID_LOG_DISABLED,
    ContextOptions,
    ContextP,
    DeviceOptions,
    DeviceP,
    DiscoveryP,
    KeyboardOptions,
    CommitTimeouts,
    NodePlacement,
    NodeP,
    SpecP,
    load,
)

KEY_A = 0x04  # HID Keyboard page usage
TIMEOUT_MS = 500


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: keyboard.py LIBADBHID_PATH", file=sys.stderr)
        return 2
    library = load(sys.argv[1])

    context_options = ContextOptions()
    context_options.event_mode = ADBHID_EVENT_INTERNAL_THREAD
    context_options.log_level = ADBHID_LOG_DISABLED
    context_options.server_host = b"127.0.0.1"
    context_options.server_port = 5037

    device_options = DeviceOptions()
    device_options.agent_directory = b"/data/local/tmp"
    device_options.connect_timeout_ms = 5000
    device_options.maximum_report_bytes = 1024
    device_options.linux_hid.descriptor_bytes = 4096
    device_options.linux_hid.fields_per_report = 256
    device_options.linux_hid.global_stack_depth = 4
    device_options.linux_hid.report_size_bits = 256
    device_options.linux_hid.usages = 12288
    device_options.linux_hid.report_data_bits = 65528

    keyboard = KeyboardOptions()
    keyboard.usage_minimum = 0x04
    keyboard.usage_maximum = 0xDD

    placement = NodePlacement(registration=1)  # its own uhid device
    placement.identity.name = b"libadbhid keyboard"
    placement.identity.bus = 3  # BUS_USB: Android sees an external keyboard
    timeouts = CommitTimeouts(control_timeout_ms=TIMEOUT_MS, drain_timeout_ms=TIMEOUT_MS)

    context = ContextP()
    discovery = DiscoveryP()
    device = DeviceP()
    spec = SpecP()
    node = NodeP()
    try:
        check(library, library.adbhid_context_create(c.byref(context_options), c.byref(context)))
        check(library, library.adbhid_discover(context, TIMEOUT_MS, c.byref(discovery)))
        if library.adbhid_discovery_count(discovery) == 0:
            print("adb lists no device", file=sys.stderr)
            return 1
        info = library.adbhid_discovery_get(discovery, 0)
        check(library, library.adbhid_device_open(context, info, c.byref(device_options),
                                                  c.byref(device)))
        check(library, library.adbhid_spec_create_keyboard(c.byref(keyboard), c.byref(spec)))
        check(library, library.adbhid_node_open(device, spec, c.byref(placement),
                                                c.byref(timeouts), c.byref(node)))
        for down in (1, 0):
            check(library, library.adbhid_keyboard_key(node, KEY_A, down))
            check(library, library.adbhid_node_submit_blocking(node, TIMEOUT_MS))
            time.sleep(0.05)
    except Error as error:
        print(error, file=sys.stderr)
        return 1
    finally:
        if discovery:
            library.adbhid_discovery_destroy(discovery)
        if spec:
            library.adbhid_spec_release(spec)
        if node:
            library.adbhid_node_close(node, c.byref(timeouts))
        if device:
            library.adbhid_device_close(device, TIMEOUT_MS, TIMEOUT_MS)
        if context:
            library.adbhid_context_destroy_blocking(context, TIMEOUT_MS, TIMEOUT_MS, TIMEOUT_MS)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
