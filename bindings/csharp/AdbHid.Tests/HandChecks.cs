// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
// The checks of the hand-written code: each Init() against the bytes the compiled C adbhid_*_init
// function leaves (args[1] names the built adbhid_abi_init_oracle; pointer fields are compared by
// being null or not, and by what they point at), and AdbSession against the fake adb server
// tests/fake_adbd/fake_adbd.py (the native loader must find the library as "adbhid").
using System;
using System.Collections.Generic;
using System.Diagnostics;
using System.Linq;
using System.Runtime.InteropServices;
using AdbHid;

internal static class HandChecks
{
    public static List<string> Run(string[] args)
    {
        var failures = CheckInitial(args);
        failures.AddRange(CheckSession());
        return failures;
    }

    /// <summary>The fake adb server of tests/fake_adbd/fake_adbd.py (its path is in ADBHID_FAKE_ADBD).</summary>
    private sealed class FakeAdbd : IDisposable
    {
        private readonly Process _process;
        private readonly List<string> _seen = new();

        public FakeAdbd()
        {
            var script = Environment.GetEnvironmentVariable("ADBHID_FAKE_ADBD")
                         ?? throw new InvalidOperationException("ADBHID_FAKE_ADBD is not set");
            _process = Process.Start(new ProcessStartInfo("python3", script)
                { RedirectStandardInput = true, RedirectStandardOutput = true })!;
            Port = ushort.Parse(_process.StandardOutput.ReadLine()!.Split(' ')[1]);
        }

        public ushort Port { get; }

        /// <summary>Reads the fake's events until one starts with <paramref name="prefix"/>, and returns it.</summary>
        public string WaitFor(string prefix)
        {
            while (true)
            {
                var found = _seen.Find(l => l.StartsWith(prefix, StringComparison.Ordinal));
                if (found != null)
                    return found;
                var line = _process.StandardOutput.ReadLine() ?? throw new InvalidOperationException($"no {prefix}: {string.Join("|", _seen)}");
                _seen.Add(line.Trim());
            }
        }

        public void Dispose()
        {
            _process.StandardInput.Close();
            _process.WaitForExit();
        }
    }

    private static List<string> CheckSession()
    {
        var failures = new List<string>();
        try
        {
            var fake = new FakeAdbd();
            using (var session = new AdbSession(port: fake.Port))
            {
                var found = session.Discover();
                if (found.Count != 1 || found[0].Serial != "fake-serial" || found[0].State != "device")
                    failures.Add("Discover did not list the fake phone");
                var device = session.OpenOnly();
                fake.WaitFor("AGENT start");
                var keyboard = device.Keyboard(identity: new NodeIdentity("Fake Built-in", Bus: 0x18, Vendor: 0x1234));
                var created = fake.WaitFor("CREATE").Split(' ');
                if (created[2] != "24" || created[3] != "Fake_Built-in")
                    failures.Add("the keyboard's identity did not reach the agent: " + string.Join(" ", created));
                keyboard.Tap(0x04, TimeSpan.Zero);
                fake.WaitFor("INPUT");
                if (keyboard.PollEvent() != null)
                    failures.Add("PollEvent returned an event nobody sent");
                try
                {
                    device.ControlReply(0, ControlAction.Stall);
                    failures.Add("a control_token of 0 was accepted");
                }
                catch (AdbHidException)
                {
                }
                var mouse = device.Mouse();
                mouse.Move(5, -5);
                mouse.Button(1, true);
                mouse.SubmitBlocking();
            }
            fake.WaitFor("DESTROY");
            fake.WaitFor("AGENT exit");
            using (var session = new AdbSession(port: fake.Port))
            {
                var device = session.OpenOnly();
                var bad = KeyboardOptions.Init();
                bad.UsageMinimum = 0;
                try
                {
                    device.Keyboard(bad);
                    failures.Add("an invalid keyboard was accepted");
                }
                catch (AdbHidException)
                {
                }
            }
            using (var session = new AdbSession(port: fake.Port))
            {
                var device = session.OpenOnly(onEvent: (_, _) => { });
                var keyboard = device.Keyboard();
                try
                {
                    keyboard.PollEvent();
                    failures.Add("PollEvent was accepted on a Device with an event callback");
                }
                catch (AdbHidException)
                {
                }
            }
            fake.Dispose();
            using (var session = new AdbSession(port: 1))
            {
                try
                {
                    session.OpenOnly();
                    failures.Add("OpenOnly with no adb server did not throw");
                }
                catch (AdbHidException)
                {
                }
            }
        }
        catch (Exception error)
        {
            failures.Add("session: " + error);
        }
        return failures;
    }

    private static List<string> CheckInitial(string[] args)
    {
        var failures = new List<string>();
        var start = new ProcessStartInfo(args[1]) { RedirectStandardOutput = true };
        using var process = Process.Start(start)!;
        var text = process.StandardOutput.ReadToEnd();
        process.WaitForExit();
        var lines = text.Split('\n', StringSplitOptions.RemoveEmptyEntries).Select(l => l.Split('=', 2)).ToDictionary(p => p[0], p => p[1]);

        void Compare<T>(string name, T value, params long[] pointers) where T : struct
        {
            var size = Marshal.SizeOf<T>();
            var mine = new byte[size];
            var block = Marshal.AllocHGlobal(size);
            try
            {
                Marshal.StructureToPtr(value, block, false);
                Marshal.Copy(block, mine, 0, size);
            }
            finally
            {
                Marshal.FreeHGlobal(block);
            }
            var theirs = Convert.FromHexString(lines[name]);
            if (theirs.Length != size)
            {
                failures.Add($"{name}: size {size} != {theirs.Length}");
                return;
            }
            foreach (var offset in pointers)
            {
                foreach (var data in new[] { mine, theirs })
                {
                    var set = data.Skip((int)offset).Take(IntPtr.Size).Any(b => b != 0);
                    Array.Clear(data, (int)offset, IntPtr.Size);
                    data[offset] = (byte)(set ? 1 : 0);
                }
            }
            if (!mine.SequenceEqual(theirs))
                failures.Add($"{name}: bytes differ");
        }

        long At<T>(string field) => (long)Marshal.OffsetOf<T>(field);

        Compare("context_options", ContextOptions.Init(), At<ContextOptions>("LogSink"), At<ContextOptions>("LogUser"),
                At<ContextOptions>("ServerHost"));
        Compare("device_options", DeviceOptions.Init(), At<DeviceOptions>("AgentDirectory"));
        Compare("node_placement", NodePlacement.Init());
        Compare("commit_timeouts", CommitTimeouts.Init());
        Compare("keyboard_options", KeyboardOptions.Init());
        Compare("mouse_options", MouseOptions.Init());
        Compare("toggle_options", ToggleOptions.Init(), At<ToggleOptions>("AllowedUsages"),
                At<ToggleOptions>("UsageSemantics"), At<ToggleOptions>("ExpectedLinuxEventTypes"),
                At<ToggleOptions>("ExpectedLinuxCodes"));
        Compare("gamepad_options", GamepadOptions.Init(), At<GamepadOptions>("Axes"));
        Compare("touchscreen_options", TouchscreenOptions.Init());
        Compare("touchpad_options", TouchpadOptions.Init());
        Compare("pen_options", PenOptions.Init(), At<PenOptions>("BarrelUsages"));
        Compare("digitizer_options", DigitizerOptions.Init(), At<DigitizerOptions>("BarrelUsages"));
        Compare("raw_options", RawOptions.Init());

        var gamepad = GamepadOptions.Init();
        for (var i = 0; i < (int)gamepad.AxisCount; i++)
        {
            var axis = Marshal.PtrToStructure<GamepadAxisOption>(gamepad.Axes + i * Marshal.SizeOf<GamepadAxisOption>());
            var seen = $"{(int)axis.Role},{axis.UsagePage},{axis.Usage},{axis.Value.LogicalMinimum},{axis.Value.LogicalMaximum},"
                       + $"{axis.Value.BitWidth},{axis.NeutralValue},{Marshal.PtrToStringUTF8(axis.ExpectedLinuxCode)},"
                       + Marshal.PtrToStringUTF8(axis.ExpectedAndroidAxis);
            if (lines[$"gamepad_axis{i}"] != seen)
                failures.Add($"gamepad_axis{i}: {seen} != {lines[$"gamepad_axis{i}"]}");
        }
        var pen = PenOptions.Init();
        if (lines["pen_barrel"] != $"{pen.BarrelUsageCount},{Marshal.ReadInt16(pen.BarrelUsages)}")
            failures.Add("pen_barrel differs");
        return failures;
    }
}
