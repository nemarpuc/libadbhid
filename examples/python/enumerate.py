#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
"""List the devices the adb server shows now, using only caller-supplied choices.

The server is at 127.0.0.1 and ADB_SERVER_PORT (default 5037).
"""

from __future__ import annotations

import ctypes as c
import os
import sys

from adbhid.native import (
    ADBHID_ERR_INTERNAL,
    ADBHID_EVENT_INTERNAL_THREAD,
    ADBHID_LOG_DISABLED,
    ADBHID_OK,
    ContextOptions,
    ContextP,
    DiscoveryP,
    LogSink,
    load,
)


def main() -> int:
    if len(sys.argv) != 3:
        print("usage: enumerate.py LIBADBHID_PATH CONTROL_TIMEOUT_MS", file=sys.stderr)
        return 2
    try:
        timeout_ms = int(sys.argv[2])
    except ValueError:
        print("CONTROL_TIMEOUT_MS must be a positive uint32", file=sys.stderr)
        return 2
    if not 1 <= timeout_ms <= 0xFFFF_FFFF:
        print("CONTROL_TIMEOUT_MS must be a positive uint32", file=sys.stderr)
        return 2
    library = load(sys.argv[1])
    options = ContextOptions()
    options.struct_size = c.sizeof(ContextOptions)
    options.reserved = 0
    options.event_mode = ADBHID_EVENT_INTERNAL_THREAD
    options.log_level = ADBHID_LOG_DISABLED
    options.log_sink = LogSink()
    options.log_user = None
    options.server_host = b"127.0.0.1"
    options.server_port = int(os.environ.get("ADB_SERVER_PORT", "5037"))
    context = ContextP()
    status = library.adbhid_context_create(c.byref(options), c.byref(context))
    if status != ADBHID_OK:
        return int(status)
    discovery = DiscoveryP()
    status = library.adbhid_discover(context, timeout_ms, c.byref(discovery))
    if status == ADBHID_OK:
        count = int(library.adbhid_discovery_count(discovery))
        if count == 0:
            detail = library.adbhid_last_error()
            if not detail:
                status = ADBHID_ERR_INTERNAL
            elif detail.contents.code != ADBHID_OK:
                status = detail.contents.code
        for index in range(count if status == ADBHID_OK else 0):
            device_pointer = library.adbhid_discovery_get(discovery, index)
            if not device_pointer:
                detail = library.adbhid_last_error()
                status = detail.contents.code if detail else ADBHID_ERR_INTERNAL
                break
            device = device_pointer.contents
            product = device.product.decode(errors="replace") if device.product else ""
            serial = device.serial.decode(errors="replace") if device.serial else ""
            state = device.state.decode(errors="replace") if device.state else ""
            print(f"{serial} {state} {product}")
        library.adbhid_discovery_destroy(discovery)
    close_status = library.adbhid_context_destroy_blocking(context, timeout_ms, timeout_ms, timeout_ms)
    return int(status if status != ADBHID_OK else close_status)


if __name__ == "__main__":
    raise SystemExit(main())
