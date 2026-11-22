#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
"""Runs the real adbhid_agent against a fake uhid device and checks every frame it handles.

The fake uhid is a SOCK_SEQPACKET unix socket: each agent write is one message, each
message sent to the agent is one uhid event, as with /dev/uhid. Linux only.

Usage: test_agent.py <path to adbhid_agent>
"""

import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import unittest

AGENT = ""

HELLO, CREATE, RULE, INPUT, DESTROY, STATUS, OUTPUT, ERROR, REPLY = 1, 2, 3, 4, 5, 6, 7, 8, 9

# Rule fields (proto/adbhid_frames.h)
GET, SET = 0, 1
ANY_TYPE = 255
ANSWER, ACCEPT, ASK, STALL = 1, 2, 3, 4
LATE_STALL, LATE_DROP = 1, 2
REPLY_ANSWER, REPLY_STALL, REPLY_DROP = 1, 2, 3
OUT_REPORT, OUT_SET_REPORT, OUT_OPEN, OUT_CLOSE, OUT_GET_REPORT, OUT_START, OUT_STOP = range(7)
FEATURE_TYPE, OUTPUT_TYPE = 0, 1

# <linux/uhid.h>
UHID_DESTROY, UHID_START, UHID_STOP, UHID_OPEN, UHID_CLOSE = 1, 2, 3, 4, 5
UHID_OUTPUT, UHID_GET_REPORT, UHID_GET_REPORT_REPLY = 6, 9, 10
UHID_CREATE2, UHID_INPUT2, UHID_SET_REPORT, UHID_SET_REPORT_REPLY = 11, 12, 13, 14

KEYBOARD = bytes.fromhex("05010906a1010507" "19e029e7150025017501950881029501750881010000c0")[:-3] + bytes([0xC0])


def frame(kind, node, payload=b""):
    return struct.pack("<HBB", len(payload) + 2, kind, node) + payload


def rule_payload(index, direction, report_type=ANY_TYPE, report_id=None, action=STALL,
                 timeout_ms=0, when_late=0, data=b""):
    return (struct.pack("<BBBBBBBBHH", index, direction, report_type, 0 if report_id is None else 1,
                        0 if report_id is None else report_id, action, when_late, 0, timeout_ms,
                        len(data)) + data)


def create_payload(name=b"test", bus=0x06, vendor=0x1234, product=0x5678, descriptor=KEYBOARD):
    return (
        struct.pack("<HHIIII", bus, 0, vendor, product, 1, 0)
        + name.ljust(128, b"\0")
        + b"phys".ljust(64, b"\0")
        + b"".ljust(64, b"\0")
        + struct.pack("<H", len(descriptor))
        + descriptor
    )


class Pipe:
    """The agent's stdout as a frame reader."""

    def __init__(self, stream):
        self.stream = stream

    def read_exact(self, n):
        data = b""
        while len(data) < n:
            chunk = self.stream.read(n - len(data))
            if not chunk:
                raise EOFError("agent closed stdout")
            data += chunk
        return data

    def frame(self):
        length, = struct.unpack("<H", self.read_exact(2))
        body = self.read_exact(length)
        return body[0], body[1], body[2:]


class FakeUhid:
    """Accepts the agent's connections; keeps a queue of the messages it wrote."""

    def __init__(self, directory):
        self.path = os.path.join(directory, "uhid.sock")
        self.server = socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.server.bind(self.path)
        self.server.listen(8)
        self.connections = []
        self.lock = threading.Condition()
        self.thread = threading.Thread(target=self._accept, daemon=True)
        self.thread.start()

    def _accept(self):
        while True:
            try:
                connection, _ = self.server.accept()
            except OSError:
                return
            with self.lock:
                self.connections.append(connection)
                self.lock.notify_all()

    def connection(self, index, timeout=5.0):
        with self.lock:
            if not self.lock.wait_for(lambda: len(self.connections) > index, timeout):
                raise TimeoutError("agent did not open the uhid device")
            return self.connections[index]

    def close(self):
        self.server.close()
        for c in self.connections:
            c.close()


class AgentTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.uhid = FakeUhid(self.directory.name)
        self.agent = subprocess.Popen(
            [AGENT, "--uhid", "unix:" + self.uhid.path],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=subprocess.PIPE, bufsize=0)
        self.out = Pipe(self.agent.stdout)
        # The agent probes /dev/uhid once for the hello and closes it again.
        self.hello = self.out.frame()

    def tearDown(self):
        if not self.agent.stdin.closed:
            self.agent.stdin.close()
        self.agent.wait(timeout=5)
        self.agent.stdout.close()
        self.agent.stderr.close()
        self.uhid.close()
        self.directory.cleanup()

    def send(self, data):
        self.agent.stdin.write(data)

    def create(self, node=0, **kw):
        self.send(frame(CREATE, node, create_payload(**kw)))
        kind, n, body = self.out.frame()
        self.assertEqual((kind, n), (STATUS, node))
        return struct.unpack("<BBHI", body)

    def test_hello(self):
        kind, node, body = self.hello
        self.assertEqual((kind, node), (HELLO, 0))
        version, sdk, max_nodes, _, uid, uhid_errno = struct.unpack("<BBBBII", body)
        self.assertEqual((version, max_nodes, uhid_errno), (2, 64, 0))
        self.assertEqual(uid, os.getuid())

    def test_create_event_and_input(self):
        request, _, _, error = self.create(node=3)
        self.assertEqual((request, error), (CREATE, 0))
        device = self.uhid.connection(1)  # connection 0 was the probe
        event = device.recv(8192)
        kind, = struct.unpack_from("<I", event)
        self.assertEqual(kind, UHID_CREATE2)
        name = event[4:4 + 128].split(b"\0")[0]
        phys = event[4 + 128:4 + 128 + 64].split(b"\0")[0]
        rd_size, bus, vendor, product, version, country = struct.unpack_from(
            "<HHIIII", event, 4 + 128 + 64 + 64)
        self.assertEqual((name, phys), (b"test", b"phys"))
        self.assertEqual((rd_size, bus, vendor, product, version, country),
                         (len(KEYBOARD), 6, 0x1234, 0x5678, 1, 0))
        self.assertEqual(event[4 + 256 + 20:4 + 256 + 20 + rd_size], KEYBOARD)

        report = bytes([0, 0, 4, 0, 0, 0, 0, 0])
        self.send(frame(INPUT, 3, report))
        event = device.recv(8192)
        kind, size = struct.unpack_from("<IH", event)
        self.assertEqual((kind, size), (UHID_INPUT2, len(report)))
        self.assertEqual(event[6:6 + size], report)
        self.assertEqual(len(event), 6 + len(report))  # only what is needed is written

    def test_input_order_and_batching(self):
        self.create(node=0)
        device = self.uhid.connection(1)
        device.recv(8192)
        reports = [bytes([i] * 8) for i in range(200)]
        self.send(b"".join(frame(INPUT, 0, r) for r in reports))  # one write, many frames
        for r in reports:
            event = device.recv(8192)
            self.assertEqual(event[6:], r)

    def test_frame_split_across_writes(self):
        self.create(node=0)
        device = self.uhid.connection(1)
        device.recv(8192)
        data = frame(INPUT, 0, bytes([9] * 8))
        for i in range(len(data)):
            self.send(data[i:i + 1])
        self.assertEqual(device.recv(8192)[6:], bytes([9] * 8))

    def test_destroy_and_recreate(self):
        self.create(node=1)
        first = self.uhid.connection(1)
        first.recv(8192)
        self.send(frame(DESTROY, 1))
        kind, node, body = self.out.frame()
        self.assertEqual((kind, node), (STATUS, 1))
        self.assertEqual(struct.unpack("<BBHI", body)[3], 0)
        self.assertEqual(struct.unpack_from("<I", first.recv(8192))[0], UHID_DESTROY)
        self.assertEqual(first.recv(8192), b"")  # closed
        self.assertEqual(self.create(node=1)[3], 0)

    def test_input_without_device_is_an_error(self):
        self.send(frame(INPUT, 5, bytes([1, 2, 3])))
        kind, node, body = self.out.frame()
        self.assertEqual((kind, node), (ERROR, 5))
        self.assertEqual(struct.unpack("<BBHI", body)[3], 22)  # EINVAL

    def test_create_twice_is_refused(self):
        self.assertEqual(self.create(node=2)[3], 0)
        self.assertEqual(self.create(node=2)[3], 17)  # EEXIST

    def test_destroy_unknown_is_enoent(self):
        self.send(frame(DESTROY, 7))
        _, _, body = self.out.frame()
        self.assertEqual(struct.unpack("<BBHI", body)[3], 2)

    def test_output_and_open_events_are_forwarded(self):
        self.create(node=4)
        device = self.uhid.connection(1)
        device.recv(8192)
        output = struct.pack("<I", UHID_OUTPUT) + bytes([0x02, 0x00]).ljust(4096, b"\0") + struct.pack("<HB", 2, 1)
        device.send(output)
        kind, node, body = self.out.frame()
        self.assertEqual((kind, node), (OUTPUT, 4))
        self.assertEqual(body[0], 0)  # output report kind
        self.assertEqual(body[4:], bytes([0x02, 0x00]))
        device.send(struct.pack("<I", UHID_OPEN))
        kind, node, body = self.out.frame()
        self.assertEqual((kind, node, body[0]), (OUTPUT, 4, 2))

    def put_rule(self, node, *args, **kw):
        self.send(frame(RULE, node, rule_payload(*args, **kw)))
        _, _, body = self.out.frame()
        return struct.unpack("<BBHI", body)[3]

    def open_device(self, node=6):
        self.create(node=node)
        device = self.uhid.connection(1)
        device.recv(8192)
        return device

    def get_report(self, device, request_id, number, report_type=FEATURE_TYPE):
        device.send(struct.pack("<IIBB", UHID_GET_REPORT, request_id, number, report_type))

    def set_report(self, device, request_id, number, data, report_type=FEATURE_TYPE):
        device.send(struct.pack("<IIBBH", UHID_SET_REPORT, request_id, number, report_type,
                                len(data)) + data)

    def get_reply(self, device):
        reply = device.recv(8192)
        kind, rid, err, size = struct.unpack_from("<IIHH", reply)
        self.assertEqual(kind, UHID_GET_REPORT_REPLY)
        return rid, err, reply[12:12 + size]

    def set_reply(self, device):
        kind, rid, err = struct.unpack_from("<IIH", device.recv(8192))
        self.assertEqual(kind, UHID_SET_REPORT_REPLY)
        return rid, err

    def assert_silent(self, device, seconds=0.3):
        device.settimeout(seconds)
        try:
            with self.assertRaises(socket.timeout):
                device.recv(8192)
        finally:
            device.settimeout(None)

    def test_answer_rule_replies_with_its_bytes(self):
        self.assertEqual(self.put_rule(6, 0, GET, FEATURE_TYPE, 7, ANSWER, data=bytes([7, 0xAA, 0xBB])), 0)
        device = self.open_device()
        self.get_report(device, 77, 7)
        self.assertEqual(self.get_reply(device), (77, 0, bytes([7, 0xAA, 0xBB])))

    def test_rule_can_be_replaced_after_create(self):
        device = self.open_device()
        self.assertEqual(self.put_rule(6, 0, GET, FEATURE_TYPE, 7, ANSWER, data=bytes([7, 0x11])), 0)
        self.assertEqual(self.put_rule(6, 0, GET, FEATURE_TYPE, 7, ANSWER, data=bytes([7, 0x22, 0x33])), 0)
        self.get_report(device, 3, 7)
        self.assertEqual(self.get_reply(device), (3, 0, bytes([7, 0x22, 0x33])))

    def test_rule_index_must_follow_the_table(self):
        self.assertEqual(self.put_rule(6, 1, GET), 22)  # EINVAL: the table is empty
        for i in range(16):
            self.assertEqual(self.put_rule(6, i, GET, FEATURE_TYPE, i, ANSWER, data=b"x"), 0)
        self.assertEqual(self.put_rule(6, 16, GET), 28)  # ENOSPC: 16 rules held

    def test_truncated_rule_is_refused(self):
        self.send(frame(RULE, 6, rule_payload(0, GET, data=b"abc")[:-1]))
        _, _, body = self.out.frame()
        self.assertEqual(struct.unpack("<BBHI", body)[3], 71)  # EPROTO

    def test_get_report_without_a_rule_is_an_error(self):
        device = self.open_device()
        self.get_report(device, 5, 9)
        rid, err, data = self.get_reply(device)
        self.assertEqual((rid, data), (5, b""))
        self.assertNotEqual(err, 0)

    def test_stall_rule_is_an_error(self):
        self.put_rule(6, 0, GET, FEATURE_TYPE, 4, STALL)
        self.put_rule(6, 1, GET, FEATURE_TYPE, 4, ANSWER, data=b"never")
        device = self.open_device()
        self.get_report(device, 6, 4)
        self.assertNotEqual(self.get_reply(device)[1], 0)  # the first rule that matches decides

    def test_rules_match_type_and_report_id(self):
        self.put_rule(6, 0, GET, OUTPUT_TYPE, None, ANSWER, data=b"out")
        self.put_rule(6, 1, GET, ANY_TYPE, 2, ANSWER, data=b"two")
        self.put_rule(6, 2, GET, ANY_TYPE, None, ANSWER, data=b"rest")
        device = self.open_device()
        self.get_report(device, 1, 2, OUTPUT_TYPE)
        self.assertEqual(self.get_reply(device)[2], b"out")
        self.get_report(device, 2, 2, FEATURE_TYPE)
        self.assertEqual(self.get_reply(device)[2], b"two")
        self.get_report(device, 3, 9, FEATURE_TYPE)
        self.assertEqual(self.get_reply(device)[2], b"rest")

    def test_set_report_without_a_rule_is_refused_and_not_forwarded(self):
        device = self.open_device(8)
        self.set_report(device, 11, 4, bytes([4, 0x55]))
        rid, err = self.set_reply(device)
        self.assertEqual(rid, 11)
        self.assertNotEqual(err, 0)
        self.send(frame(INPUT, 8, bytes([1] * 8)))
        self.assertEqual(struct.unpack_from("<I", device.recv(8192))[0], UHID_INPUT2)  # nothing came before

    def test_accept_rule_acknowledges_and_forwards(self):
        self.put_rule(8, 0, SET, FEATURE_TYPE, 4, ACCEPT)
        device = self.open_device(8)
        self.set_report(device, 11, 4, bytes([4, 0x55]))
        self.assertEqual(self.set_reply(device), (11, 0))
        kind, node, body = self.out.frame()
        self.assertEqual((kind, node, body[0], body[1], body[2], body[3]), (OUTPUT, 8, OUT_SET_REPORT, FEATURE_TYPE, 4, 0))
        self.assertEqual(body[4:], bytes([4, 0x55]))

    def test_ask_get_report_waits_for_the_reply(self):
        self.put_rule(6, 0, GET, FEATURE_TYPE, 7, ASK, timeout_ms=2000, when_late=LATE_STALL)
        device = self.open_device()
        self.get_report(device, 21, 7)
        kind, node, body = self.out.frame()
        self.assertEqual((kind, node, body[0], body[1], body[2]), (OUTPUT, 6, OUT_GET_REPORT, FEATURE_TYPE, 7))
        token = body[3]
        self.assertNotEqual(token, 0)
        self.assertEqual(body[4:], b"")
        self.assert_silent(device)  # the kernel is waiting
        self.send(frame(REPLY, 6, struct.pack("<BBH", token, REPLY_ANSWER, 3) + bytes([7, 1, 2])))
        self.assertEqual(self.get_reply(device), (21, 0, bytes([7, 1, 2])))

    def test_ask_set_report_carries_the_data_and_a_token(self):
        self.put_rule(6, 0, SET, ANY_TYPE, None, ASK, timeout_ms=2000, when_late=LATE_STALL)
        device = self.open_device()
        self.set_report(device, 31, 2, bytes([2, 0x09]))
        kind, node, body = self.out.frame()
        self.assertEqual((kind, node, body[0], body[2]), (OUTPUT, 6, OUT_SET_REPORT, 2))
        token = body[3]
        self.assertNotEqual(token, 0)
        self.assertEqual(body[4:], bytes([2, 0x09]))
        self.assert_silent(device)
        self.send(frame(REPLY, 6, struct.pack("<BBH", token, REPLY_ANSWER, 0)))
        self.assertEqual(self.set_reply(device), (31, 0))

    def test_reply_stall_and_drop(self):
        self.put_rule(6, 0, GET, ANY_TYPE, None, ASK, timeout_ms=2000, when_late=LATE_STALL)
        device = self.open_device()
        self.get_report(device, 1, 1)
        token = self.out.frame()[2][3]
        self.send(frame(REPLY, 6, struct.pack("<BBH", token, REPLY_STALL, 0)))
        rid, err, _ = self.get_reply(device)
        self.assertEqual(rid, 1)
        self.assertNotEqual(err, 0)
        self.get_report(device, 2, 1)
        token = self.out.frame()[2][3]
        self.send(frame(REPLY, 6, struct.pack("<BBH", token, REPLY_DROP, 0)))
        self.assert_silent(device)  # nothing is sent: the kernel gives up by itself

    def test_ask_stalls_when_late(self):
        self.put_rule(6, 0, GET, ANY_TYPE, None, ASK, timeout_ms=50, when_late=LATE_STALL)
        device = self.open_device()
        self.get_report(device, 8, 1)
        token = self.out.frame()[2][3]
        rid, err, _ = self.get_reply(device)  # the agent's own answer, with no help from the host
        self.assertEqual(rid, 8)
        self.assertNotEqual(err, 0)
        # A reply that comes later is ignored, and the agent still works.
        self.send(frame(REPLY, 6, struct.pack("<BBH", token, REPLY_ANSWER, 1) + b"x"))
        self.send(frame(INPUT, 6, bytes([1] * 8)))
        self.assertEqual(struct.unpack_from("<I", device.recv(8192))[0], UHID_INPUT2)

    def test_ask_drops_when_late_if_the_rule_says_so(self):
        self.put_rule(6, 0, GET, ANY_TYPE, None, ASK, timeout_ms=50, when_late=LATE_DROP)
        device = self.open_device()
        self.get_report(device, 8, 1)
        self.out.frame()
        self.assert_silent(device, 0.4)

    def test_tokens_are_unique_among_held_requests(self):
        self.put_rule(6, 0, GET, ANY_TYPE, None, ASK, timeout_ms=3000, when_late=LATE_STALL)
        device = self.open_device()
        tokens = set()
        for i in range(16):
            self.get_report(device, 100 + i, 1)
            tokens.add(self.out.frame()[2][3])
        self.assertEqual(len(tokens), 16)
        self.assertNotIn(0, tokens)
        # The 17th cannot be held and is refused at once.
        self.get_report(device, 200, 1)
        rid, err, _ = self.get_reply(device)
        self.assertEqual(rid, 200)
        self.assertNotEqual(err, 0)

    def test_start_and_stop_are_forwarded(self):
        device = self.open_device()
        device.send(struct.pack("<IQ", UHID_START, 0x05))
        kind, node, body = self.out.frame()
        self.assertEqual((kind, node, body[0], body[1]), (OUTPUT, 6, OUT_START, 5))
        device.send(struct.pack("<I", UHID_STOP))
        kind, node, body = self.out.frame()
        self.assertEqual((kind, node, body[0]), (OUTPUT, 6, OUT_STOP))

    def test_malformed_frame_ends_the_agent(self):
        self.send(struct.pack("<HBB", 1, INPUT, 0))  # the length cannot hold type and node
        self.assertEqual(self.agent.wait(timeout=5), 3)

    def test_oversized_length_ends_the_agent(self):
        self.send(struct.pack("<HBB", 60000, INPUT, 0))
        self.assertEqual(self.agent.wait(timeout=5), 3)

    def test_node_out_of_range_ends_the_agent(self):
        self.send(frame(INPUT, 64, bytes([1])))
        self.assertEqual(self.agent.wait(timeout=5), 3)

    def test_eof_destroys_devices_and_exits_zero(self):
        self.create(node=0)
        device = self.uhid.connection(1)
        device.recv(8192)
        self.agent.stdin.close()
        self.assertEqual(self.agent.wait(timeout=5), 0)
        self.assertEqual(struct.unpack_from("<I", device.recv(8192))[0], UHID_DESTROY)

    def test_bad_descriptor_length_is_refused(self):
        payload = create_payload()
        self.send(frame(CREATE, 0, payload[:-1]))  # one descriptor byte short
        _, _, body = self.out.frame()
        self.assertEqual(struct.unpack("<BBHI", body)[3], 71)  # EPROTO

    def test_probe_failure_is_reported_in_hello(self):
        self.agent.stdin.close()
        self.agent.wait(timeout=5)
        process = subprocess.Popen([AGENT, "--uhid", "unix:" + os.path.join(self.directory.name, "none")],
                                   stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0)
        kind, _, body = Pipe(process.stdout).frame()
        self.assertEqual(kind, HELLO)
        self.assertEqual(struct.unpack("<BBBBII", body)[5], 2)  # ENOENT
        process.stdin.close()
        process.wait(timeout=5)
        process.stdout.close()


if __name__ == "__main__":
    AGENT = sys.argv.pop(1)
    unittest.main(verbosity=2)
