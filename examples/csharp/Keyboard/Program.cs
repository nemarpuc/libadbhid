// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
// Presses and releases the letter "a" on the one Android phone the adb server lists.
//
// Open a text field on the phone first. The values are those of the Init() methods (the same as the
// C adbhid_*_init functions); ../KeyboardRaw is the same program with every call and value spelled
// out. The phone needs USB debugging on and the adb server running; docs/QUICKSTART.md says how.
using AdbHid;

const ushort KeyA = 0x04; // HID Keyboard page usage

try
{
    using var session = new AdbSession();
    var keyboard = session.OpenOnly().Keyboard();
    keyboard.Tap(KeyA);
}
catch (AdbHidException error)
{
    Console.Error.WriteLine(error.Message);
    return 1;
}
return 0;
