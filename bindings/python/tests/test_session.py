#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
"""Session, Device and Node against the fake adb server (tests/fake_adbd/fake_adbd.py).

ADBHID_LIBRARY names a libadbhid shared library (built with the test agent); ADBHID_FAKE_ADBD names
fake_adbd.py. No phone is needed.
"""

from __future__ import annotations

import os
import subprocess
import sys
import time

import adbhid
from adbhid import initial


class FakeAdbd:
    def __init__(self) -> None:
        self.process = subprocess.Popen([sys.executable, os.environ["ADBHID_FAKE_ADBD"]],
                                        stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        self.port = int(self.process.stdout.readline().split()[1])
        self.lines: list[str] = []

    def wait_for(self, prefix: str, count: int = 1, seconds: float = 3.0) -> list[str]:
        """Reads the fake's events until `count` lines start with `prefix`."""
        deadline = time.monotonic() + seconds
        while sum(line.startswith(prefix) for line in self.lines) < count:
            if time.monotonic() > deadline:
                raise AssertionError(f"no {prefix!r} x{count} in {self.lines}")
            self.lines.append(self.process.stdout.readline().strip())
        return [line for line in self.lines if line.startswith(prefix)]

    def close(self) -> None:
        self.process.stdin.close()
        self.process.wait(timeout=5)


def expect(error_type, call) -> adbhid.Error:
    try:
        call()
    except error_type as error:
        return error
    raise AssertionError("expected " + error_type.__name__)


def main() -> int:
    library_path = os.environ["ADBHID_LIBRARY"]
    fake = FakeAdbd()
    try:
        with adbhid.Session(library_path, port=fake.port) as session:
            found = session.discover()
            assert len(found) == 1 and found[0]["serial"] == "fake-serial"
            assert found[0]["state"] == "device" and found[0]["model"] == "Fake_Phone"
            device = session.open_only()
            fake.wait_for("PUSH")
            fake.wait_for("AGENT start")
            # A built-in keyboard (bus 0x18, BUS_I2C) with its identity.
            keyboard = device.keyboard(name="Fake Built-in", bus=0x18, vendor=0x1234, product=5)
            created = fake.wait_for("CREATE")[0].split()
            assert created[2] == "24" and created[3] == "Fake_Built-in", created
            keyboard.tap(0x04, hold_seconds=0)
            assert len(fake.wait_for("INPUT", 2)) == 2
            mouse = device.mouse()
            mouse.move(5, -5)
            mouse.button(1, True)
            mouse.submit_blocking()
            assert keyboard.poll_event() is None
            # Rules are given at open; an answer's bytes can change later. Bad arguments are the library's errors.
            error = expect(adbhid.Error, lambda: keyboard.set_rule_data(0, b"x"))
            assert error.code == adbhid.ADBHID_ERR_PARAM, error  # the Node has no rule
            error = expect(adbhid.Error,
                           lambda: device.control_reply(0, adbhid.ADBHID_CONTROL_ACTION_STALL))
            assert error.code == adbhid.ADBHID_ERR_PARAM, error  # no event carries a token of 0
            with device.batch():
                answering = device.keyboard(rules=[adbhid.ControlRule(
                    direction=adbhid.ADBHID_CONTROL_GET_REPORT, action=adbhid.ADBHID_CONTROL_ANSWER,
                    report_type=adbhid.ADBHID_REPORT_TYPE_FEATURE, report_id=5, data=bytes([5, 0xAA]))])
            answering.set_rule_data(0, bytes([5, 0xBB]))
            # A token of a uhid device that does not exist: the reply is dropped without an error.
            device.control_reply(0xFFFF01, adbhid.ADBHID_CONTROL_ACTION_DROP)
            error = expect(adbhid.Error, lambda: device.keyboard(rules=[adbhid.ControlRule(
                direction=adbhid.ADBHID_CONTROL_SET_REPORT, action=adbhid.ADBHID_CONTROL_ANSWER)]))
            assert error.code == adbhid.ADBHID_ERR_PARAM, error  # ANSWER is for GET_REPORT only
            assert keyboard.raw and mouse.raw

        # Everything is released in reverse order, and closing twice is harmless.
        assert not keyboard.raw and not mouse.raw and not device.raw and not session.raw
        session.close()
        fake.wait_for("DESTROY", 2)
        fake.wait_for("AGENT exit")

        with adbhid.Session(library_path, port=fake.port) as session:
            events: list = []
            session.discover()
            device = session.open(0, on_event=lambda _device, event: events.append(event))
            keyboard = device.keyboard()
            error = expect(adbhid.Error, keyboard.poll_event)
            assert error.code == adbhid.ADBHID_ERR_UNSUPPORTED, error  # the callback gets the events
            device.close()

            device = session.open_only()
            # A raw structure replaces the keyword values; an invalid one is refused with the library's error.
            error = expect(adbhid.Error, lambda: device.keyboard(initial.keyboard_options(usage_minimum=0)))
            assert error.code == adbhid.ADBHID_ERR_PARAM or error.code == adbhid.ADBHID_ERR_UNSUPPORTED, error
            device.keyboard(initial.keyboard_options(usage_maximum=0x65))
            # Same registration: one uhid device for two Nodes.
            before = len(fake.wait_for("CREATE", 0))
            with device.batch():
                device.keyboard(initial.keyboard_options(report_id=adbhid.native.ReportId(1, 1)),
                                registration=9, name="combo")
                device.mouse(initial.mouse_options(report_id=adbhid.native.ReportId(1, 2)),
                             registration=9, name="combo")
            assert len(fake.wait_for("CREATE", before + 1)) == before + 1

        # No adb server there: the library says so.
        fake.close()
        with adbhid.Session(library_path, port=fake.port) as session:
            error = expect(adbhid.Error, session.discover)
            assert error.name == "ADBHID_ERR_NO_SERVER", error

        # A library of another version is refused before anything is created.
        real = adbhid.native.ADBHID_VERSION_PATCH
        adbhid.native.ADBHID_VERSION_PATCH = real + 1
        try:
            expect(adbhid.Error, lambda: adbhid.Session(library_path))
        finally:
            adbhid.native.ADBHID_VERSION_PATCH = real
    finally:
        if fake.process.poll() is None:
            fake.close()
    return 0


if __name__ == "__main__":
    sys.exit(main())
