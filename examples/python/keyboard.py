#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
"""Press and release the letter "a" on the one Android phone the adb server lists.

Open a text field on the phone first. The values are those of adbhid.initial (the same as the C
adbhid_*_init functions); keyboard_raw.py is the same program with every call and value spelled out.
The phone needs USB debugging on and the adb server running; docs/QUICKSTART.md says how.
"""

import sys

import adbhid

KEY_A = 0x04  # HID Keyboard page usage

if len(sys.argv) != 2:
    sys.exit("usage: keyboard.py LIBADBHID_PATH")

try:
    with adbhid.Session(sys.argv[1]) as session:
        keyboard = session.open_only().keyboard()
        keyboard.tap(KEY_A)
except adbhid.Error as error:
    sys.exit(str(error))
