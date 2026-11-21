#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
"""A fake adb server with one phone, for the binding tests (Python, C#, Rust).

The C++ twin in fake_adbd.cpp serves the library's own tests; this one is a separate process, so
a test in any language can start it, read the port, run its session and read what the fake agent
saw. It speaks what the library uses: smart sockets, host:devices-l, host:transport, shell,v2
(getprop and the agent) and sync (STAT, SEND). The agent speaks the frames of proto/adbhid_frames.h.

    fake_adbd.py [--serial SERIAL] [--abilist LIST]

On start it prints "PORT <n>" and flushes. Then one line per event, flushed:
    CREATE <node> <bus> <name> <descriptor hex>
    INPUT <node> <report hex>
    DESTROY <node>
    PUSH <path> <size>
    AGENT start | AGENT exit
It exits when its standard input reaches end of file.
"""

import argparse
import os
import socket
import struct
import sys
import threading

FRAME_HELLO, FRAME_CREATE, FRAME_FEATURE, FRAME_INPUT, FRAME_DESTROY, FRAME_STATUS = 1, 2, 3, 4, 5, 6
CREATE_FIXED = 20 + 128 + 64 + 64 + 2
lock = threading.Lock()
pushed = {}


def emit(text):
    with lock:
        print(text, flush=True)


def read_exact(conn, count):
    data = b""
    while len(data) < count:
        chunk = conn.recv(count - len(data))
        if not chunk:
            raise EOFError
        data += chunk
    return data


def smart(conn):
    return read_exact(conn, int(read_exact(conn, 4), 16)).decode()


def reply_fail(conn, message):
    conn.sendall(b"FAIL" + b"%04x" % len(message) + message.encode())


def shell_packet(ident, data):
    return struct.pack("<BI", ident, len(data)) + data


def frame(kind, node, payload):
    return struct.pack("<HBB", len(payload) + 2, kind, node) + payload


def status(request, node, error=0):
    return frame(FRAME_STATUS, node, struct.pack("<BBHI", request, 0, 0, error))


def cstring(data):
    return data.split(b"\0", 1)[0].decode()


def run_agent(conn):
    emit("AGENT start")
    conn.sendall(shell_packet(1, frame(FRAME_HELLO, 0, struct.pack("<BBBBII", 1, 36, 64, 0, 2000, 0))))
    stream = b""
    try:
        while True:
            header = read_exact(conn, 5)
            ident, length = struct.unpack("<BI", header)
            data = read_exact(conn, length)
            if ident == 4:
                break
            if ident != 0:
                continue
            stream += data
            while len(stream) >= 2:
                counted = struct.unpack_from("<H", stream)[0]
                if len(stream) < 2 + counted:
                    break
                kind, node = stream[2], stream[3]
                payload = stream[4:2 + counted]
                stream = stream[2 + counted:]
                if kind == FRAME_CREATE and len(payload) >= CREATE_FIXED:
                    bus = struct.unpack_from("<H", payload)[0]
                    name = cstring(payload[20:148])
                    count = struct.unpack_from("<H", payload, CREATE_FIXED - 2)[0]
                    emit(f"CREATE {node} {bus} {name.replace(' ', '_')} {payload[CREATE_FIXED:CREATE_FIXED + count].hex()}")
                    conn.sendall(shell_packet(1, status(FRAME_CREATE, node)))
                elif kind == FRAME_FEATURE:
                    conn.sendall(shell_packet(1, status(FRAME_FEATURE, node)))
                elif kind == FRAME_INPUT:
                    emit(f"INPUT {node} {payload.hex()}")
                elif kind == FRAME_DESTROY:
                    emit(f"DESTROY {node}")
                    conn.sendall(shell_packet(1, status(FRAME_DESTROY, node)))
    except (EOFError, OSError):
        pass
    emit("AGENT exit")
    try:
        conn.sendall(shell_packet(3, b"\0"))
    except OSError:
        pass


def sync(conn):
    path, mode, blob, receiving = "", 0, b"", False
    while True:
        ident, value = struct.unpack("<4sI", read_exact(conn, 8))
        if ident == b"STAT":
            name = read_exact(conn, value).decode()
            known = pushed.get(name)
            conn.sendall(struct.pack("<4sIII", b"STAT", known[1] if known else 0, len(known[0]) if known else 0, 0))
        elif ident == b"SEND":
            target = read_exact(conn, value).decode()
            path, _, mode_text = target.rpartition(",")
            mode, blob, receiving = int(mode_text), b"", True
        elif ident == b"DATA" and receiving:
            blob += read_exact(conn, value)
        elif ident == b"DONE" and receiving:
            pushed[path] = (blob, mode)
            emit(f"PUSH {path} {len(blob)}")
            conn.sendall(b"OKAY" + b"\0\0\0\0")
            receiving = False
        else:
            return


def serve(conn, args):
    try:
        while True:
            request = smart(conn)
            if request == "host:devices-l":
                text = f"{args.serial}\tdevice product:fake model:Fake_Phone device:fake transport_id:1\n"
                conn.sendall(b"OKAY" + b"%04x" % len(text) + text.encode())
                return
            if request.startswith("host:transport:"):
                if request[15:] != args.serial:
                    reply_fail(conn, f"device '{request[15:]}' not found")
                    return
                conn.sendall(b"OKAY")
                continue
            if request == "sync:":
                conn.sendall(b"OKAY")
                sync(conn)
                return
            if request.startswith("shell,v2:"):
                command = request[9:]
                conn.sendall(b"OKAY")
                if command.startswith("getprop ro.product.cpu.abilist"):
                    conn.sendall(shell_packet(1, (args.abilist + "\n").encode()) + shell_packet(3, b"\0"))
                elif command in pushed:
                    run_agent(conn)
                else:
                    conn.sendall(shell_packet(2, b"not found\n") + shell_packet(3, b"\x7f"))
                return
            reply_fail(conn, "unknown service")
            return
    except (EOFError, OSError):
        pass
    finally:
        conn.close()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--serial", default="fake-serial")
    parser.add_argument("--abilist", default="arm64-v8a,armeabi-v7a")
    args = parser.parse_args()
    listener = socket.socket()
    listener.bind(("127.0.0.1", 0))
    listener.listen(16)
    print(f"PORT {listener.getsockname()[1]}", flush=True)

    def stop_at_end_of_input():
        sys.stdin.read()
        os._exit(0)  # closing the listener would not wake accept() on every platform

    threading.Thread(target=stop_at_end_of_input, daemon=True).start()
    while True:
        conn, _ = listener.accept()
        threading.Thread(target=serve, args=(conn, args), daemon=True).start()


if __name__ == "__main__":
    main()
