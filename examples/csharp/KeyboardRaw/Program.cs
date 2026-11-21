// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
// The raw-ABI form of ../Keyboard: every call and value spelled out.
// Presses and releases the letter "a" on the first device the adb server lists.
//
// Open a text field on the phone first. Every value below is the program's own choice; none is a
// default of the library (the limits they sit within are in docs/LIMITS.md). The phone needs USB
// debugging on and the adb server running; docs/QUICKSTART.md says how.
using System.Runtime.InteropServices;
using AdbHid;

const ushort KeyA = 0x04; // HID Keyboard page usage
const uint TimeoutMs = 500;

nint context = 0, discovery = 0, device = 0, spec = 0, node = 0;
var timeouts = CommitTimeouts.Init();
timeouts.ControlTimeoutMs = TimeoutMs;
timeouts.DrainTimeoutMs = TimeoutMs;
try
{
    var contextOptions = ContextOptions.Init();
    contextOptions.EventMode = EventMode.InternalThread;
    contextOptions.LogLevel = LogLevel.Disabled;
    contextOptions.ServerHost = Marshal.StringToCoTaskMemUTF8("127.0.0.1");
    contextOptions.ServerPort = 5037;

    var deviceOptions = DeviceOptions.Init();
    deviceOptions.AgentDirectory = Marshal.StringToCoTaskMemUTF8("/data/local/tmp");
    deviceOptions.ConnectTimeoutMs = 5000;
    deviceOptions.MaximumReportBytes = 1024;
    deviceOptions.LinuxHid.DescriptorBytes = 4096;
    deviceOptions.LinuxHid.FieldsPerReport = 256;
    deviceOptions.LinuxHid.GlobalStackDepth = 4;
    deviceOptions.LinuxHid.ReportSizeBits = 256;
    deviceOptions.LinuxHid.Usages = 12288;
    deviceOptions.LinuxHid.ReportDataBits = 65528;

    var keyboard = KeyboardOptions.Init();
    keyboard.UsageMinimum = 0x04;
    keyboard.UsageMaximum = 0xDD;

    var placement = NodePlacement.Init();
    placement.Registration = 1; // its own uhid device
    placement.Identity.Name = Marshal.StringToCoTaskMemUTF8("libadbhid keyboard");
    placement.Identity.Bus = 3; // BUS_USB: Android sees an external keyboard

    AdbHidException.Check(Native.ContextCreate(in contextOptions, out context));
    AdbHidException.Check(Native.Discover(context, TimeoutMs, out discovery));
    if (Native.DiscoveryCount(discovery) == 0)
    {
        Console.Error.WriteLine("adb lists no device");
        return 1;
    }
    var info = Marshal.PtrToStructure<DeviceInfo>(Native.DiscoveryGet(discovery, 0));
    AdbHidException.Check(Native.DeviceOpen(context, in info, in deviceOptions, out device));
    AdbHidException.Check(Native.SpecCreateKeyboard(in keyboard, out spec));
    AdbHidException.Check(Native.NodeOpen(device, spec, in placement, in timeouts, out node));
    foreach (var down in new uint[] { 1, 0 })
    {
        AdbHidException.Check(Native.KeyboardKey(node, KeyA, down));
        AdbHidException.Check(Native.NodeSubmitBlocking(node, TimeoutMs));
        Thread.Sleep(50);
    }
    return 0;
}
catch (AdbHidException error)
{
    Console.Error.WriteLine(error.Message);
    return 1;
}
finally
{
    if (discovery != 0)
        Native.DiscoveryDestroy(discovery);
    if (spec != 0)
        Native.SpecRelease(spec);
    if (node != 0)
        Native.NodeClose(node, in timeouts);
    if (device != 0)
        Native.DeviceClose(device, TimeoutMs, TimeoutMs);
    if (context != 0)
        Native.ContextDestroyBlocking(context, TimeoutMs, TimeoutMs, TimeoutMs);
}
