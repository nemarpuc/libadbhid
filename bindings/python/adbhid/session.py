# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
"""Owning objects over the raw ABI: a Context, a Device and its Nodes, released in reverse order.

Nothing is picked for the caller: ``open_only`` refuses unless the adb server lists exactly one device.
Calls are not thread-safe, as the C ABI requires (the application serializes calls on a Context).
Every object has ``.raw`` (the ctypes handle) so a program can drop to the raw calls at any point.
"""

from __future__ import annotations

import contextlib
import ctypes as c
import time
from dataclasses import dataclass
from typing import Callable, Optional, Sequence, cast

from . import initial, native as n

__all__ = ["Session", "Device", "Node", "Event", "ControlRule"]

# adb's own defaults: its server listens on 127.0.0.1:5037, and /data/local/tmp is where the shell
# user may write and execute (docs/QUICKSTART.md).
ADB_SERVER_HOST = "127.0.0.1"
ADB_SERVER_PORT = 5037
AGENT_DIRECTORY = "/data/local/tmp"
# Linux's BUS_USB: Android treats the input device as external. BUS_I2C (0x18) makes it built-in
# (docs/PROTOCOL.md "Built-in or external").
BUS_USB = 3


@dataclass(frozen=True)
class ControlRule:
    """What the agent does with the phone's GET_REPORT or SET_REPORT that this rule matches.

    ``direction`` is ``ADBHID_CONTROL_GET_REPORT`` or ``ADBHID_CONTROL_SET_REPORT``; ``action`` is
    ``ADBHID_CONTROL_ANSWER`` (GET only, replies with ``data``), ``ADBHID_CONTROL_ACCEPT`` (SET
    only), ``ADBHID_CONTROL_ASK`` (the program replies with ``Device.control_reply``, within
    ``timeout_ms``, else ``when_late``, an ``ADBHID_CONTROL_ACTION_*``, happens) or ``ADBHID_CONTROL_STALL``. ``report_type`` and ``report_id`` match
    only when given. The first rule that matches decides; a request no rule matches is refused.
    """

    direction: int
    action: int
    report_type: Optional[int] = None
    report_id: Optional[int] = None
    data: bytes = b""
    timeout_ms: int = 0
    when_late: int = 0


@dataclass(frozen=True)
class Event:
    """One event from the phone's side of a uhid device: ``kind`` is an ``ADBHID_EVENT_*`` value."""

    kind: int
    registration: int
    report_type: int
    report_id: int
    value: int  # START: the kernel's device flags
    control_token: int  # nonzero for a held request: answer it with Device.control_reply
    data: bytes


def _event(raw: n.Event, data: bytes) -> Event:
    return Event(raw.kind, raw.registration, raw.report_type, raw.report_id, raw.value,
                 raw.control_token, data)


def _error(field: str, reason: str) -> n.Error:
    return n.Error(n.ADBHID_ERR_UNSUPPORTED, "ADBHID_ERR_UNSUPPORTED", field, reason)


class _Owner:
    """Closes what it opened, newest first, and keeps closing when one close fails."""

    def __init__(self) -> None:
        self._children: list = []

    def _adopt(self, child) -> None:
        self._children.append(child)

    def _close_children(self) -> None:
        while self._children:
            self._children.pop().close()


class Session(_Owner):
    """A loaded library and a Context (internal event thread, no logging unless options say so)."""

    def __init__(self, library_path, *, host: str = ADB_SERVER_HOST, port: int = ADB_SERVER_PORT,
                 options: Optional[n.ContextOptions] = None,
                 timeout_ms: int = n.ADBHID_CONTROL_TIMEOUT_MS) -> None:
        super().__init__()
        self.library = n.load(library_path)
        expected = (n.ADBHID_VERSION_MAJOR << 24) | (n.ADBHID_VERSION_MINOR << 16) | n.ADBHID_VERSION_PATCH
        found = self.library.adbhid_version()
        if found != expected:
            raise _error("version", f"the library is version {found >> 24}.{(found >> 16) & 0xFF}.{found & 0xFFFF}, "
                         f"this package is {n.ADBHID_VERSION_MAJOR}.{n.ADBHID_VERSION_MINOR}."
                         f"{n.ADBHID_VERSION_PATCH}")
        self.timeout_ms = timeout_ms
        self.raw = n.ContextP()
        self._host = host.encode()  # the Context copies it; keep it alive until then anyway
        options = options if options is not None else initial.context_options(
            server_host=self._host, server_port=port)
        self._check(self.library.adbhid_context_create(c.byref(options), c.byref(self.raw)))
        self._discovery = n.DiscoveryP()

    def _check(self, result: int) -> int:
        return n.check(self.library, result)

    def discover(self) -> list[dict]:
        """The devices the adb server lists now, as plain dicts; ``open(index)`` opens one of them."""
        self._drop_discovery()
        self._check(self.library.adbhid_discover(self.raw, self.timeout_ms, c.byref(self._discovery)))
        found = []
        for index in range(self.library.adbhid_discovery_count(self._discovery)):
            info = self.library.adbhid_discovery_get(self._discovery, index).contents
            found.append({name: (getattr(info, name) or b"").decode("utf-8", "replace")
                          for name in ("serial", "state", "product", "model", "device", "transport_id")})
        return found

    def open(self, index: int, options: Optional[n.DeviceOptions] = None, *,
             agent_directory: str = AGENT_DIRECTORY,
             on_event: Optional[Callable[["Device", Event], None]] = None) -> "Device":
        """Open device ``index`` of the last ``discover()``; the agent goes to ``agent_directory``.

        With ``on_event`` the events are not queued: it is called as ``on_event(device, event)`` on
        the thread that reads the connection, and may call only ``device.control_reply``.
        """
        if not self._discovery or index >= self.library.adbhid_discovery_count(self._discovery):
            raise IndexError("no such device in the last discover()")
        info = self.library.adbhid_discovery_get(self._discovery, index)
        directory = agent_directory.encode()
        device = Device(self, info, options or initial.device_options(agent_directory=directory),
                        keep=directory, on_event=on_event)
        self._adopt(device)
        return device

    def open_only(self, options: Optional[n.DeviceOptions] = None, **kw) -> "Device":
        """Discover and open the one device the adb server lists; any other count is an error."""
        found = self.discover()
        if len(found) != 1:
            raise _error("devices", f"expected exactly one device, found {len(found)}; "
                         "use discover() and open(index)")
        return self.open(0, options, **kw)

    def _drop_discovery(self) -> None:
        if self._discovery:
            self.library.adbhid_discovery_destroy(self._discovery)
            self._discovery = n.DiscoveryP()

    def close(self) -> None:
        self._close_children()
        self._drop_discovery()
        if self.raw:
            t = self.timeout_ms
            self.library.adbhid_context_destroy_blocking(self.raw, t, t, t)
            self.raw = n.ContextP()

    def __enter__(self) -> "Session":
        return self

    def __exit__(self, *_: object) -> None:
        self.close()


class Device(_Owner):
    def __init__(self, session: Session, info, options: n.DeviceOptions, keep: bytes = b"",
                 on_event: Optional[Callable[["Device", Event], None]] = None) -> None:
        super().__init__()
        self._keep = keep
        self.session = session
        self._registrations = 0
        self.raw = n.DeviceP()
        if on_event is not None:
            def sink(_user, pointer) -> None:
                raw = pointer.contents
                on_event(self, _event(raw, c.string_at(raw.data, raw.length) if raw.length else b""))

            self._sink = n.EventSink(sink)  # the library calls it until the Device is closed
            options = n.DeviceOptions.from_buffer_copy(options)
            options.event_sink = self._sink
        session._check(session.library.adbhid_device_open(session.raw, info, c.byref(options),
                                                          c.byref(self.raw)))

    def _timeouts(self) -> n.CommitTimeouts:
        return initial.commit_timeouts(control_timeout_ms=self.session.timeout_ms)

    @contextlib.contextmanager
    def batch(self):
        """Stage Node opens and closes; they reach the phone together when the block ends."""
        library = self.session.library
        self.session._check(library.adbhid_device_batch_begin(self.raw))
        try:
            yield self
        finally:
            self.session._check(library.adbhid_device_batch_end(self.raw, c.byref(self._timeouts())))

    def node(self, kind: str, options=None, *, registration: Optional[int] = None,
             name: Optional[str] = None, bus: int = BUS_USB, vendor: int = 0, product: int = 0,
             version: int = 0, country: int = 0, phys: Optional[str] = None,
             uniq: Optional[str] = None, rules: Sequence[ControlRule] = (),
             settle: float = 0.0) -> "Node":
        """Open a Node of ``kind`` (a key of ``NODE_KINDS``).

        Nodes given the same ``registration`` number share one uhid device on the phone (each needs
        its own Report ID, and the same identity). Without one, the Node is a device of its own.
        ``name``, ``bus``, ``vendor``, ``product``, ``version``, ``country``, ``phys`` and ``uniq``
        are what the phone's input system sees; ``rules`` decide the phone's GET_REPORT and SET_REPORT.
        Android sees the device before this call returns, so ``settle`` is 0 unless you want a pause.
        """
        if registration is None:
            self._registrations += 1
            registration = self._registrations
        make, create, cls = NODE_KINDS[kind]
        options = options if options is not None else make()
        library = self.session.library
        # The library copies the strings and rules during node_open; these only have to live until then.
        keep: list = []
        identity = n.Identity(bus=bus, vendor=vendor, product=product, version=version, country=country)
        for field, text in (("name", name or f"libadbhid {kind}"), ("phys", phys), ("uniq", uniq)):
            if text is not None:
                encoded = text.encode()
                keep.append(encoded)
                setattr(identity, field, encoded)
        table = (n.ControlRule * max(len(rules), 1))()
        for i, rule in enumerate(rules):
            buffer = (c.c_uint8 * max(len(rule.data), 1)).from_buffer_copy(
                rule.data.ljust(max(len(rule.data), 1), b"\0"))
            keep.append(buffer)
            table[i].direction, table[i].action = rule.direction, rule.action
            if rule.report_type is not None:
                table[i].match_report_type, table[i].report_type = 1, rule.report_type
            if rule.report_id is not None:
                table[i].match_report_id, table[i].report_id = 1, rule.report_id
            table[i].timeout_ms, table[i].when_late = rule.timeout_ms, rule.when_late
            if rule.data:
                table[i].data, table[i].length = c.cast(buffer, c.POINTER(c.c_uint8)), len(rule.data)
        spec = n.SpecP()
        self.session._check(getattr(library, create)(c.byref(options), c.byref(spec)))
        try:
            raw = n.NodeP()
            placement = initial.node_placement(registration=registration, identity=identity,
                                               rule_count=len(rules),
                                               rules=c.cast(table, c.POINTER(n.ControlRule)))
            self.session._check(library.adbhid_node_open(self.raw, spec, c.byref(placement),
                                                         c.byref(self._timeouts()), c.byref(raw)))
        finally:
            library.adbhid_spec_release(spec)  # the Node keeps its own reference
        del keep
        node = cls(self, raw)
        self._adopt(node)
        if settle:
            time.sleep(settle)
        return node

    def keyboard(self, options=None, **kw) -> "KeyboardNode":
        return cast(KeyboardNode, self.node("keyboard", options, **kw))

    def mouse(self, options=None, **kw) -> "MouseNode":
        return cast(MouseNode, self.node("mouse", options, **kw))

    def control_reply(self, token: int, action: int, data: bytes = b"",
                      timeout_ms: int = n.ADBHID_SEND_TIMEOUT_MS) -> None:
        """Answer the request an ASK rule holds (``Event.control_token``):
        ``ADBHID_CONTROL_ACTION_ANSWER`` with the report for a GET_REPORT (no data accepts a
        SET_REPORT), ``ADBHID_CONTROL_ACTION_STALL`` or ``ADBHID_CONTROL_ACTION_DROP``."""
        buffer = (c.c_uint8 * max(len(data), 1)).from_buffer_copy(data.ljust(max(len(data), 1), b"\0"))
        self.session._check(self.session.library.adbhid_device_control_reply(
            self.raw, token, action, buffer, len(data), timeout_ms))

    def close(self) -> None:
        self._close_children()
        if self.raw:
            t = self.session.timeout_ms
            self.session.library.adbhid_device_close(self.raw, t, n.ADBHID_DRAIN_TIMEOUT_MS)
            self.raw = n.DeviceP()


class Node:
    def __init__(self, device: Device, raw) -> None:
        self.device = device
        self.raw = raw
        self._library = device.session.library
        self._check = device.session._check

    def submit(self, timeout_ms: int = n.ADBHID_SEND_TIMEOUT_MS) -> None:
        """Queue the pending state without waiting for it to be sent."""
        self._check(self._library.adbhid_node_submit(self.raw, timeout_ms))

    def submit_blocking(self, timeout_ms: int = n.ADBHID_SEND_TIMEOUT_MS) -> None:
        self._check(self._library.adbhid_node_submit_blocking(self.raw, timeout_ms))

    def poll_event(self, capacity: int = 4096) -> Optional[Event]:
        """The oldest waiting event of this Node's uhid device (LEDs, rumble, open, close, a held
        GET_REPORT or SET_REPORT, start, stop), or None. Not for a Device opened with ``on_event``.

        With ``Session`` (an internal event thread) events arrive by themselves.
        """
        event = n.Event()
        event.struct_size = c.sizeof(n.Event)
        buffer = (c.c_uint8 * capacity)()
        result = self._library.adbhid_node_poll_event(self.raw, c.byref(event), buffer, capacity)
        if result == n.ADBHID_ERR_TIMEOUT:
            return None
        self._check(result)
        return _event(event, bytes(buffer[:event.length]))

    def set_rule_data(self, rule_index: int, data: bytes = b"",
                      timeout_ms: int = n.ADBHID_CONTROL_TIMEOUT_MS) -> None:
        """Change the bytes of ANSWER rule number ``rule_index`` (the order of ``rules``).

        ``data`` starts with the Report ID when the descriptor has them; it may be given at any
        time while the Node is open.
        """
        buffer = (c.c_uint8 * max(len(data), 1)).from_buffer_copy(data.ljust(max(len(data), 1), b"\0"))
        self._check(self._library.adbhid_node_set_rule_data(
            self.raw, rule_index, buffer, len(data), timeout_ms))

    def battery(self, strength: int) -> None:
        self._check(self._library.adbhid_battery_update(self.raw, strength))

    def close(self) -> None:
        if self.raw:
            self._library.adbhid_node_close(self.raw, c.byref(self.device._timeouts()))
            self.raw = None


class KeyboardNode(Node):
    def key(self, usage: int, down: bool) -> None:
        self._check(self._library.adbhid_keyboard_key(self.raw, usage, int(down)))

    def tap(self, usage: int, hold_seconds: float = 0.05) -> None:
        """Press, send, wait ``hold_seconds``, release, send."""
        self.key(usage, True)
        self.submit_blocking()
        time.sleep(hold_seconds)
        self.key(usage, False)
        self.submit_blocking()


class MouseNode(Node):
    def move(self, dx: int, dy: int) -> None:
        self._check(self._library.adbhid_mouse_move(self.raw, dx, dy))

    def scroll(self, wheel: int, pan: int = 0) -> None:
        self._check(self._library.adbhid_mouse_scroll(self.raw, wheel, pan))

    def button(self, button: int, down: bool) -> None:
        self._check(self._library.adbhid_mouse_button(self.raw, button, int(down)))


class ToggleNode(Node):
    def usage(self, usage: int, down: bool) -> None:
        self._check(self._library.adbhid_toggle_usage(self.raw, usage, int(down)))


class GamepadNode(Node):
    def button(self, button: int, down: bool) -> None:
        self._check(self._library.adbhid_gamepad_button(self.raw, button, int(down)))

    def axis(self, axis_index: int, value: int) -> None:
        self._check(self._library.adbhid_gamepad_axis(self.raw, axis_index, value))

    def dpad(self, up: bool, down: bool, right: bool, left: bool) -> None:
        self._check(self._library.adbhid_gamepad_dpad(self.raw, int(up), int(down), int(right), int(left)))


class _ContactNode(Node):
    _contact: str

    def contact(self, contact_id: int, down: bool, x: int, y: int, extra=None) -> None:
        call = getattr(self._library, self._contact)
        self._check(call(self.raw, contact_id, int(down), x, y,
                         None if extra is None else c.byref(extra)))


class TouchscreenNode(_ContactNode):
    _contact = "adbhid_touchscreen_contact"


class TouchpadNode(_ContactNode):
    _contact = "adbhid_touchpad_contact"

    def button(self, button: int, down: bool) -> None:
        self._check(self._library.adbhid_touchpad_button(self.raw, button, int(down)))


class PenNode(Node):
    def update(self, sample: n.PenSample) -> None:
        self._check(self._library.adbhid_pen_update(self.raw, c.byref(sample)))


class DigitizerNode(Node):
    def update(self, sample: n.DigitizerSample) -> None:
        self._check(self._library.adbhid_digitizer_update(self.raw, c.byref(sample)))


class RawNode(Node):
    def report(self, data: bytes, timeout_ms: int = n.ADBHID_SEND_TIMEOUT_MS) -> None:
        buffer = (c.c_uint8 * len(data)).from_buffer_copy(data)
        self._check(self._library.adbhid_raw_submit(self.raw, buffer, len(data), timeout_ms))


def _raw_options() -> n.RawOptions:
    raise TypeError("a raw Node needs its own descriptor: pass options=initial.raw_options(...) filled in")


NODE_KINDS: dict[str, tuple[Callable, str, type]] = {
    "keyboard": (initial.keyboard_options, "adbhid_spec_create_keyboard", KeyboardNode),
    "mouse": (initial.mouse_options, "adbhid_spec_create_mouse", MouseNode),
    "toggle": (initial.toggle_options, "adbhid_spec_create_toggle", ToggleNode),
    "gamepad": (initial.gamepad_options, "adbhid_spec_create_gamepad", GamepadNode),
    "touchscreen": (initial.touchscreen_options, "adbhid_spec_create_touchscreen", TouchscreenNode),
    "touchpad": (initial.touchpad_options, "adbhid_spec_create_touchpad", TouchpadNode),
    "pen": (initial.pen_options, "adbhid_spec_create_pen", PenNode),
    "digitizer": (initial.digitizer_options, "adbhid_spec_create_digitizer", DigitizerNode),
    "raw": (_raw_options, "adbhid_spec_create_raw", RawNode),
}
