// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
// Owning objects over Native: a Context, a Device and its Nodes, released in reverse order.
// Nothing is picked for the caller: OpenOnly refuses unless the adb server lists exactly one device.
// Calls are not thread-safe, as the C ABI requires (the application serializes calls on a Context).
using System.Runtime.InteropServices;

namespace AdbHid;

/// <summary>One device the adb server listed.</summary>
public sealed record DeviceSummary(string? Serial, string? State, string? Product, string? Model, string? Device, string? TransportId);

/// <summary>What a Node's uhid device calls itself, which is what the phone's input system sees.
/// Bus 3 (BUS_USB, the default) makes Android treat it as external; 0x18 (BUS_I2C) makes it built-in (docs/PROTOCOL.md).
/// <see cref="Rules"/> decide the phone's GET_REPORT and SET_REPORT; with none, every request is refused.</summary>
public sealed record NodeIdentity(string Name, uint Bus = 3, uint Vendor = 0, uint Product = 0, uint Version = 0, uint Country = 0,
                                  string? Phys = null, string? Uniq = null,
                                  IReadOnlyList<ControlRuleSpec>? Rules = null);

/// <summary>What the agent does with the phone's GET_REPORT or SET_REPORT that this rule matches.
/// <c>Action</c> is <c>Answer</c> (GET only, replies with <c>Data</c>), <c>Accept</c> (SET only), <c>Ask</c> (the program replies with
/// <see cref="AdbDevice.ControlReply"/> within <c>TimeoutMs</c>, else <c>WhenLate</c>, <c>Stall</c> or <c>Drop</c>, happens) or <c>Stall</c>.
/// A <c>ReportType</c> or <c>ReportId</c> left null matches any. The first rule that matches decides; a request no rule matches is refused.</summary>
public sealed record ControlRuleSpec(ControlDirection Direction, ControlRuleAction Action, ReportType? ReportType = null, uint? ReportId = null,
                                     byte[]? Data = null, uint TimeoutMs = 0, ControlAction WhenLate = 0);

/// <summary>One event from the phone's side of a uhid device. <c>Value</c> is the kernel's device flags of START;
/// a nonzero <c>ControlToken</c> marks a held request, which <see cref="AdbDevice.ControlReply"/> answers.</summary>
public sealed record DeviceEvent(EventKind Kind, uint Registration, ReportType ReportType, uint ReportId, uint Value, uint ControlToken, byte[] Data)
{
    internal static DeviceEvent From(in Event raw, byte[] data) =>
        new(raw.Kind, raw.Registration, raw.ReportType, raw.ReportId, raw.Value, raw.ControlToken, data);
}

/// <summary>A Context for the adb server at <c>host</c>:<c>port</c> (127.0.0.1:5037 unless told otherwise), with an internal event thread and no logging unless <c>options</c> says otherwise.</summary>
public sealed class AdbSession : IDisposable
{
    /// <summary>adb's own defaults: the server listens on 127.0.0.1:5037, and /data/local/tmp is where the shell user may write and execute.</summary>
    public const string DefaultHost = "127.0.0.1";
    public const ushort DefaultPort = 5037;
    public const string AgentDirectory = "/data/local/tmp";

    /// <summary>The waits of a Node open or close: the library's control and drain times.</summary>
    internal static CommitTimeouts Timeouts()
    {
        var timeouts = CommitTimeouts.Init();
        timeouts.ControlTimeoutMs = Native.ADBHID_CONTROL_TIMEOUT_MS;
        timeouts.DrainTimeoutMs = Native.ADBHID_DRAIN_TIMEOUT_MS;
        return timeouts;
    }

    private readonly List<AdbDevice> _devices = new();
    private nint _context;
    private nint _discovery;
    private ContextOptions _options;
    private nint _host;

    public AdbSession(string host = DefaultHost, ushort port = DefaultPort, ContextOptions? options = null)
    {
        var expected = (Native.ADBHID_VERSION_MAJOR << 24) | (Native.ADBHID_VERSION_MINOR << 16) | Native.ADBHID_VERSION_PATCH;
        var found = Native.Version();
        if (found != expected)
            throw new AdbHidException(Result.Unsupported, "version",
                $"the library is version {found >> 24}.{(found >> 16) & 0xFF}.{found & 0xFFFF}, this package is "
                + $"{Native.ADBHID_VERSION_MAJOR}.{Native.ADBHID_VERSION_MINOR}.{Native.ADBHID_VERSION_PATCH}");
        _host = Marshal.StringToCoTaskMemUTF8(host);
        _options = options ?? ContextOptions.Init();
        if (options == null)
        {
            _options.ServerHost = _host;
            _options.ServerPort = port;
        }
        AdbHidException.Check(Native.ContextCreate(in _options, out _context));
    }

    public nint Handle => _context;

    /// <summary>The devices the adb server lists now; <see cref="Open"/> opens one of them by index.</summary>
    public IReadOnlyList<DeviceSummary> Discover()
    {
        DropDiscovery();
        AdbHidException.Check(Native.Discover(_context, Native.ADBHID_CONTROL_TIMEOUT_MS, out _discovery));
        var found = new List<DeviceSummary>();
        for (nuint i = 0; i < Native.DiscoveryCount(_discovery); i++)
        {
            var info = Marshal.PtrToStructure<DeviceInfo>(Native.DiscoveryGet(_discovery, i));
            found.Add(new DeviceSummary(Marshal.PtrToStringUTF8(info.Serial), Marshal.PtrToStringUTF8(info.State),
                                        Marshal.PtrToStringUTF8(info.Product), Marshal.PtrToStringUTF8(info.Model),
                                        Marshal.PtrToStringUTF8(info.Device), Marshal.PtrToStringUTF8(info.TransportId)));
        }
        return found;
    }

    /// <summary>Opens device <paramref name="index"/> of the last <see cref="Discover"/>; the agent goes to /data/local/tmp unless <paramref name="options"/> says otherwise.
    /// With <paramref name="onEvent"/> the events are not queued: it is called on the thread that reads the connection, may call only
    /// <see cref="AdbDevice.ControlReply"/>, and must not throw.</summary>
    public AdbDevice Open(int index, DeviceOptions? options = null, Action<AdbDevice, DeviceEvent>? onEvent = null)
    {
        if (_discovery == 0 || index < 0 || (nuint)index >= Native.DiscoveryCount(_discovery))
            throw new ArgumentOutOfRangeException(nameof(index), "no such device in the last Discover()");
        var info = Marshal.PtrToStructure<DeviceInfo>(Native.DiscoveryGet(_discovery, (nuint)index));
        var deviceOptions = options ?? DeviceOptions.Init();
        var directory = Marshal.StringToCoTaskMemUTF8(AgentDirectory);
        try
        {
            if (options == null)
                deviceOptions.AgentDirectory = directory;
            var device = new AdbDevice(this);
            if (onEvent != null)
                deviceOptions.EventSink = device.UseEventSink(onEvent);
            AdbHidException.Check(Native.DeviceOpen(_context, in info, in deviceOptions, out var raw));
            device.Attach(raw);
            _devices.Add(device);
            return device;
        }
        finally
        {
            Marshal.FreeCoTaskMem(directory);
        }
    }


    /// <summary>Discovers and opens the one device adb lists; any other count throws.</summary>
    public AdbDevice OpenOnly(DeviceOptions? options = null, Action<AdbDevice, DeviceEvent>? onEvent = null)
    {
        var found = Discover();
        if (found.Count != 1)
            throw new AdbHidException(Result.Unsupported, "devices",
                $"expected exactly one device, found {found.Count}; use Discover() and Open(index)");
        return Open(0, options, onEvent);
    }

    private void DropDiscovery()
    {
        if (_discovery != 0)
        {
            Native.DiscoveryDestroy(_discovery);
            _discovery = 0;
        }
    }

    public void Dispose()
    {
        for (var i = _devices.Count - 1; i >= 0; i--)
            _devices[i].Dispose();
        _devices.Clear();
        DropDiscovery();
        if (_context != 0)
        {
            var t = Native.ADBHID_CONTROL_TIMEOUT_MS;
            Native.ContextDestroyBlocking(_context, t, t, t);
            _context = 0;
        }
        if (_host != 0)
        {
            Marshal.FreeCoTaskMem(_host);
            _host = 0;
        }
    }
}

/// <summary>An open device; disposing it closes its Nodes first.</summary>
public sealed class AdbDevice : IDisposable
{
    private readonly List<AdbNode> _nodes = new();
    private nint _device;
    private uint _registrations; // the last registration number given out

    [UnmanagedFunctionPointer(CallingConvention.Cdecl)]
    private delegate void EventSink(nint user, nint @event);

    private EventSink? _sink; // the library calls it until the Device is closed

    internal AdbDevice(AdbSession session) => Session = session;

    internal void Attach(nint device) => _device = device;

    internal nint UseEventSink(Action<AdbDevice, DeviceEvent> onEvent)
    {
        _sink = (_, pointer) =>
        {
            var raw = Marshal.PtrToStructure<Event>(pointer);
            var data = new byte[(int)raw.Length];
            if (data.Length != 0)
                Marshal.Copy(raw.Data, data, 0, data.Length);
            onEvent(this, DeviceEvent.From(in raw, data));
        };
        return Marshal.GetFunctionPointerForDelegate(_sink);
    }

    /// <summary>Answers the request an ASK rule holds (<see cref="DeviceEvent.ControlToken"/>): <c>ControlAction.Answer</c> with the report for a
    /// GET_REPORT (no data accepts a SET_REPORT), <c>Stall</c> or <c>Drop</c>.</summary>
    public void ControlReply(uint token, ControlAction action, byte[]? data = null, uint sendTimeoutMs = Native.ADBHID_SEND_TIMEOUT_MS)
    {
        data ??= Array.Empty<byte>();
        var buffer = Marshal.AllocHGlobal(Math.Max(data.Length, 1));
        try
        {
            Marshal.Copy(data, 0, buffer, data.Length);
            AdbHidException.Check(Native.DeviceControlReply(_device, token, action, buffer, (nuint)data.Length, sendTimeoutMs));
        }
        finally
        {
            Marshal.FreeHGlobal(buffer);
        }
    }

    public AdbSession Session { get; }
    public nint Handle => _device;

    private T Open<T>(Func<(Result Result, nint Spec)> create, Func<nint, T> make, NodeIdentity? identity, string kind) where T : AdbNode
    {
        identity ??= new NodeIdentity("libadbhid " + kind);
        var (result, spec) = create();
        AdbHidException.Check(result);
        var blocks = new List<nint>(); // the library copies what they hold during NodeOpen
        nint Text(string? text)
        {
            if (text == null)
                return 0;
            var block = Marshal.StringToCoTaskMemUTF8(text);
            blocks.Add(block);
            return block;
        }
        try
        {
            // Each Node is a uhid device of its own on the phone unless a registration is shared.
            var placement = NodePlacement.Init();
            placement.Registration = ++_registrations;
            placement.Identity = new Identity
            {
                Name = Text(identity.Name), Phys = Text(identity.Phys), Uniq = Text(identity.Uniq), Bus = identity.Bus,
                Vendor = identity.Vendor, Product = identity.Product, Version = identity.Version, Country = identity.Country,
            };
            if (identity.Rules is { Count: > 0 })
            {
                var size = Marshal.SizeOf<ControlRule>();
                var table = Marshal.AllocCoTaskMem(size * identity.Rules.Count);
                blocks.Add(table);
                for (var i = 0; i < identity.Rules.Count; i++)
                {
                    var rule = identity.Rules[i];
                    var native = new ControlRule
                    {
                        Direction = rule.Direction, Action = rule.Action, TimeoutMs = rule.TimeoutMs, WhenLate = rule.WhenLate,
                        MatchReportType = rule.ReportType.HasValue ? 1u : 0u, ReportType = rule.ReportType ?? default,
                        MatchReportId = rule.ReportId.HasValue ? 1u : 0u, ReportId = rule.ReportId ?? 0u,
                    };
                    if (rule.Data is { Length: > 0 })
                    {
                        var bytes = Marshal.AllocCoTaskMem(rule.Data.Length);
                        blocks.Add(bytes);
                        Marshal.Copy(rule.Data, 0, bytes, rule.Data.Length);
                        native.Data = bytes;
                        native.Length = (nuint)rule.Data.Length;
                    }
                    Marshal.StructureToPtr(native, table + i * size, false);
                }
                placement.RuleCount = (nuint)identity.Rules.Count;
                placement.Rules = table;
            }
            var timeouts = AdbSession.Timeouts();
            AdbHidException.Check(Native.NodeOpen(_device, spec, in placement, in timeouts, out var raw));
            var node = make(raw);
            _nodes.Add(node);
            return node; // Android sees the device before NodeOpen returns
        }
        finally
        {
            foreach (var block in blocks)
                Marshal.FreeCoTaskMem(block);
            Native.SpecRelease(spec); // the Node keeps its own reference
        }
    }

    public KeyboardNode Keyboard(KeyboardOptions? options = null, NodeIdentity? identity = null)
    {
        var o = options ?? KeyboardOptions.Init();
        return Open(() => (Native.SpecCreateKeyboard(in o, out var s), s), n => new KeyboardNode(n), identity, "keyboard");
    }

    public MouseNode Mouse(MouseOptions? options = null, NodeIdentity? identity = null)
    {
        var o = options ?? MouseOptions.Init();
        return Open(() => (Native.SpecCreateMouse(in o, out var s), s), n => new MouseNode(n), identity, "mouse");
    }

    public ToggleNode Toggle(ToggleOptions options, NodeIdentity? identity = null)
    {
        return Open(() => (Native.SpecCreateToggle(in options, out var s), s), n => new ToggleNode(n), identity, "toggle");
    }

    public GamepadNode Gamepad(GamepadOptions? options = null, NodeIdentity? identity = null)
    {
        var o = options ?? GamepadOptions.Init();
        return Open(() => (Native.SpecCreateGamepad(in o, out var s), s), n => new GamepadNode(n), identity, "gamepad");
    }

    public TouchscreenNode Touchscreen(TouchscreenOptions? options = null, NodeIdentity? identity = null)
    {
        var o = options ?? TouchscreenOptions.Init();
        return Open(() => (Native.SpecCreateTouchscreen(in o, out var s), s), n => new TouchscreenNode(n), identity, "touchscreen");
    }

    public TouchpadNode Touchpad(TouchpadOptions? options = null, NodeIdentity? identity = null)
    {
        var o = options ?? TouchpadOptions.Init();
        return Open(() => (Native.SpecCreateTouchpad(in o, out var s), s), n => new TouchpadNode(n), identity, "touchpad");
    }

    public PenNode Pen(PenOptions? options = null, NodeIdentity? identity = null)
    {
        var o = options ?? PenOptions.Init();
        return Open(() => (Native.SpecCreatePen(in o, out var s), s), n => new PenNode(n), identity, "pen");
    }

    public DigitizerNode Digitizer(DigitizerOptions? options = null, NodeIdentity? identity = null)
    {
        var o = options ?? DigitizerOptions.Init();
        return Open(() => (Native.SpecCreateDigitizer(in o, out var s), s), n => new DigitizerNode(n), identity, "digitizer");
    }

    /// <summary>A raw Node: the descriptor and report table in <paramref name="options"/> are the caller's.</summary>
    public RawNode Raw(RawOptions options, NodeIdentity? identity = null)
    {
        return Open(() => (Native.SpecCreateRaw(in options, out var s), s), n => new RawNode(n), identity, "raw");
    }

    public void Dispose()
    {
        for (var i = _nodes.Count - 1; i >= 0; i--)
            _nodes[i].Dispose();
        _nodes.Clear();
        if (_device != 0)
        {
            Native.DeviceClose(_device, Native.ADBHID_CONTROL_TIMEOUT_MS, Native.ADBHID_DRAIN_TIMEOUT_MS);
            _device = 0;
        }
    }
}

/// <summary>An open Node; the profile classes add its state calls.</summary>
public abstract class AdbNode : IDisposable
{
    private nint _node;

    protected AdbNode(nint node) => _node = node;

    public nint Handle => _node;

    /// <summary>Queues the pending state without waiting for it to be sent.</summary>
    public void Submit(uint timeoutMs = Native.ADBHID_SEND_TIMEOUT_MS) => AdbHidException.Check(Native.NodeSubmit(_node, timeoutMs));

    public void SubmitBlocking(uint timeoutMs = Native.ADBHID_SEND_TIMEOUT_MS) =>
        AdbHidException.Check(Native.NodeSubmitBlocking(_node, timeoutMs));

    /// <summary>The oldest waiting event of this Node's uhid device (LEDs, rumble, open, close, a held GET_REPORT or SET_REPORT,
    /// start, stop), or null when there is none. Not for a Device opened with an event callback.</summary>
    public DeviceEvent? PollEvent(int capacity = 4096)
    {
        var buffer = Marshal.AllocHGlobal(Math.Max(capacity, 1));
        try
        {
            var raw = Event.Init();
            var result = Native.NodePollEvent(_node, ref raw, buffer, (nuint)capacity);
            if (result == Result.Timeout)
                return null;
            AdbHidException.Check(result);
            var data = new byte[(int)raw.Length];
            Marshal.Copy(buffer, data, 0, data.Length);
            return DeviceEvent.From(in raw, data);
        }
        finally
        {
            Marshal.FreeHGlobal(buffer);
        }
    }

    /// <summary>Changes the bytes of ANSWER rule number <paramref name="ruleIndex"/> (the order of <see cref="NodeIdentity.Rules"/>). <paramref name="data"/> starts with the Report ID when the descriptor has them; it may be given at any time while the Node is open.</summary>
    public void SetRuleData(nuint ruleIndex, byte[] data, uint controlTimeoutMs = Native.ADBHID_CONTROL_TIMEOUT_MS)
    {
        var buffer = Marshal.AllocHGlobal(Math.Max(data.Length, 1));
        try
        {
            Marshal.Copy(data, 0, buffer, data.Length);
            AdbHidException.Check(Native.NodeSetRuleData(_node, ruleIndex, buffer, (nuint)data.Length, controlTimeoutMs));
        }
        finally
        {
            Marshal.FreeHGlobal(buffer);
        }
    }

    public void Battery(int strength) => AdbHidException.Check(Native.BatteryUpdate(_node, strength));

    public void Dispose()
    {
        if (_node != 0)
        {
            var timeouts = AdbSession.Timeouts();
            Native.NodeClose(_node, in timeouts);
            _node = 0;
        }
    }
}

public sealed class KeyboardNode : AdbNode
{
    internal KeyboardNode(nint node) : base(node) { }

    public void Key(ushort usage, bool down) => AdbHidException.Check(Native.KeyboardKey(Handle, usage, down ? 1u : 0u));

    /// <summary>Press, send, wait, release, send.</summary>
    public void Tap(ushort usage, TimeSpan? hold = null)
    {
        Key(usage, true);
        SubmitBlocking();
        Thread.Sleep(hold ?? TimeSpan.FromMilliseconds(50));
        Key(usage, false);
        SubmitBlocking();
    }
}

public sealed class MouseNode : AdbNode
{
    internal MouseNode(nint node) : base(node) { }

    public void Move(int dx, int dy) => AdbHidException.Check(Native.MouseMove(Handle, dx, dy));
    public void Scroll(int wheel, int pan = 0) => AdbHidException.Check(Native.MouseScroll(Handle, wheel, pan));
    public void Button(uint button, bool down) => AdbHidException.Check(Native.MouseButton(Handle, button, down ? 1u : 0u));
}

public sealed class ToggleNode : AdbNode
{
    internal ToggleNode(nint node) : base(node) { }

    public void Usage(ushort usage, bool down) => AdbHidException.Check(Native.ToggleUsage(Handle, usage, down ? 1u : 0u));
}

public sealed class GamepadNode : AdbNode
{
    internal GamepadNode(nint node) : base(node) { }

    public void Button(uint button, bool down) => AdbHidException.Check(Native.GamepadButton(Handle, button, down ? 1u : 0u));
    public void Axis(nuint axisIndex, int value) => AdbHidException.Check(Native.GamepadAxis(Handle, axisIndex, value));

    public void Dpad(bool up, bool down, bool right, bool left) =>
        AdbHidException.Check(Native.GamepadDpad(Handle, up ? 1u : 0u, down ? 1u : 0u, right ? 1u : 0u, left ? 1u : 0u));
}

public sealed class TouchscreenNode : AdbNode
{
    internal TouchscreenNode(nint node) : base(node) { }

    public void Contact(uint contactId, bool down, int x, int y) =>
        AdbHidException.Check(Native.TouchscreenContact(Handle, contactId, down ? 1u : 0u, x, y, 0));

    public void Contact(uint contactId, bool down, int x, int y, in TouchscreenExtra extra) =>
        AdbHidException.Check(Native.TouchscreenContact(Handle, contactId, down ? 1u : 0u, x, y, in extra));
}

public sealed class TouchpadNode : AdbNode
{
    internal TouchpadNode(nint node) : base(node) { }

    public void Contact(uint contactId, bool down, int x, int y) =>
        AdbHidException.Check(Native.TouchpadContact(Handle, contactId, down ? 1u : 0u, x, y, 0));

    public void Contact(uint contactId, bool down, int x, int y, in TouchpadExtra extra) =>
        AdbHidException.Check(Native.TouchpadContact(Handle, contactId, down ? 1u : 0u, x, y, in extra));

    public void Button(uint button, bool down) => AdbHidException.Check(Native.TouchpadButton(Handle, button, down ? 1u : 0u));
}

public sealed class PenNode : AdbNode
{
    internal PenNode(nint node) : base(node) { }

    public void Update(in PenSample sample) => AdbHidException.Check(Native.PenUpdate(Handle, in sample));
}

public sealed class DigitizerNode : AdbNode
{
    internal DigitizerNode(nint node) : base(node) { }

    public void Update(in DigitizerSample sample) => AdbHidException.Check(Native.DigitizerUpdate(Handle, in sample));
}

public sealed class RawNode : AdbNode
{
    internal RawNode(nint node) : base(node) { }

    public void Report(ReadOnlySpan<byte> data, uint timeoutMs = Native.ADBHID_SEND_TIMEOUT_MS)
    {
        var block = Marshal.AllocHGlobal(Math.Max(data.Length, 1));
        try
        {
            Marshal.Copy(data.ToArray(), 0, block, data.Length);
            AdbHidException.Check(Native.RawSubmit(Handle, block, (nuint)data.Length, timeoutMs));
        }
        finally
        {
            Marshal.FreeHGlobal(block);
        }
    }
}
