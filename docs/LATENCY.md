# Latency

The send path is built for bounded, allocation-free work per report. This file
makes no timing claims that were not measured; nothing about the adb link's
latency has been measured yet (see [Not measured](#not-measured)).

## What the implementation minimizes

- A report is serialized in place: `scratch_` of the Device has room for the
  shell header and the frame header in front of the payload, so the profile
  code writes the report where it will be sent, and the headers are filled in
  afterwards. Raw reports are copied once.
- One report is one `send_all` of one shell packet holding one `INPUT` frame.
  Reports are never split, and no acknowledgement is waited for.
- The send path allocates nothing. It takes two mutexes of the Device, one to check the
  connection and one to write, which nothing else holds unless the reader thread or a
  control reply is active at that moment. The reader thread never touches Node state.
- On the phone, the agent does one `read()` of standard input and one `write()` of
  `UHID_INPUT2` per report. It has one thread and a `poll(2)` loop; nothing is
  queued inside it.
- Caller-poll mode creates no library thread and takes no Context mutex.
  `adbhid_node_submit_blocking` reads only what has already arrived, so it adds no wait.
  Internal-thread mode adds the Context mutex and a mutex per Device for the
  state the reader thread shares.
- The internal thread waits in `poll(2)` until a Device's socket or the wake-up
  socket is readable; the 60-second bound is only a safety net, and teardown writes the
  wake-up socket, so it does not wait for it.
- The library never retries a report and never sleeps. A report the library
  refused before writing stays pending for the caller's own resend
  ([API.md](API.md#submission)).
- Relative axes retain 64-bit pending totals and emit bounded field-sized fragments; a
  completed write consumes exactly what it carried.
- Sticky device loss (`ADBHID_ERR_NO_DEVICE`) stops work from accumulating for a lost connection.
- An internal event-pump failure is followed by an interruptible 10 ms wait, so a
  failing socket does not become a busy loop.

## Initial values and their cost model

`adbhid_device_options_init` selects a 1024-byte maximum report buffer, the Linux
HID parser limits, and `ADBHID_CONNECT_TIMEOUT_MS`; `ADBHID_CONTROL_TIMEOUT_MS`
is 2000 ms, `ADBHID_SEND_TIMEOUT_MS` 500 ms and `ADBHID_DRAIN_TIMEOUT_MS` 1000 ms.
A required value left zero is refused, never replaced. These are project choices,
not measured optima.

A timeout is a failure deadline, not an intentional delay: a write or an answer
completes when it is ready and does not wait out the rest of the budget. The
`scratch_` buffer is `maximum_report_bytes` plus 9 bytes of headers; a smaller
explicit maximum reduces it.

There is no basis for fixed latency predictions across Linux, Windows and macOS,
across x86-64 and ARM64, or across adb server versions. Numbers are meaningful
only from a reproducible benchmark on that exact computer, cable (or Wi-Fi),
phone, kernel and Android version.

## What sits between a report and the input system

These are facts about the structure of the path, not measurements:

| Hop | What happens | What cannot be inferred |
|---|---|---|
| Library to adb server | A write to a loopback TCP socket. | The server's scheduling and its copy of the bytes. |
| adb server to adbd | The server forwards the stream's packets over its transport (USB or TCP). | The transport's latency; USB and wireless debugging differ. |
| adbd to agent | adbd copies standard input bytes to the agent's pipe or pty-less stream. | Whether `shell,v2:` and `exec:` differ in latency (not measured). |
| Agent to kernel | One `write()` of `UHID_INPUT2` to `/dev/uhid`. | The kernel HID core's and `evdev`'s cost. |
| Kernel to Android | `EventHub` reads the `evdev` node and `InputReader` processes it. | The reader's batching and the display's frame timing. |

Every hop except the first is outside this library, which is why the end-to-end
value must be measured with a clock that sees both ends.

## Measurement model

Instrument these boundaries on a release build instead of assigning guessed constants:

| Timestamp | Boundary |
|---|---|
| `t0` | Entry to the profile mutation/submit call on the host |
| `t1` | Immediately before `send_all` |
| `t2` | Return from `send_all` |
| `t3` | The agent reads the frame (`strace` or a timestamp in a test agent) |
| `t4` | The agent's `write()` to `/dev/uhid` returns |
| `t5` | `adb shell getevent -t` shows the event on the phone |
| `t6` | The intended Android consumer observes the input event |

`t1-t0` is library preparation and `t2-t1` the write. The intervals after `t2` cross
two machines, so comparing them with host timestamps needs a synchronized clock or a
separately characterized correlation method. `adb shell getevent -t` timestamps events
on the phone's own clock, which is the usual way to take `t5`.

Caller-poll mode has one conditional scheduling bound: output events and `STATUS` answers
are read only inside `adbhid_context_poll` (and inside `adbhid_node_submit_blocking` and the calls that wait for the agent). If the
application guarantees a poll no later than `G` after an event arrives, the delay from
arrival to handling is in `[0, G]`. Sending reports does not depend on polling. Internal-thread
mode removes the `G` term and substitutes the operating system's scheduling of the library's thread.

## What the tests show

| Check | What a passing test establishes | What it does not establish |
|---|---|---|
| `sim_adb` against the fake adb server | The bytes a report puts on the connection: one shell packet, one `INPUT` frame, with the Report ID first when the descriptor has IDs. A refused report stays pending; a half-written packet loses the connection. | It does not measure time, and the fake server is not adbd. |
| `adbhid.agent` | The real agent turns `INPUT` frames into `UHID_INPUT2` writes in order, answers `GET_REPORT` from the feature table, and exits and destroys its devices at end of input. | It runs on the host against a stand-in for `/dev/uhid`, not on a phone. |
| Linux ThreadSanitizer suite | The deterministic suite executes with ThreadSanitizer instrumentation and fails if TSan reports an observed data race. | TSan is schedule-dependent and does not prove race freedom; it does not validate Android or Windows. |

Run the race-detection build on Linux with GNU or Clang:

```sh
cmake --preset tsan
cmake --build --preset tsan
ctest --preset tsan
```

ThreadSanitizer adds substantial instrumentation and scheduling overhead, so its wall
time, CPU use, and latency must never be reported as release-build performance.

## Choosing the lower-overhead path

Use caller-poll mode when the application already has an event loop and can serialize every
call for the Context. It creates no library thread, so no lock is contended. The application must
call `adbhid_context_poll` often enough for output events and `STATUS` answers to be read when it
uses them.

Use internal-thread mode when independent progress is more important than avoiding one thread
and its synchronization.

Keep specs and Nodes alive instead of rebuilding them per report: creating a Node creates or
replaces a uhid device on the phone, which is a round trip and a change the input system
notices. Choose the smallest maximum report that covers the application, and leave logging
disabled on latency-sensitive deployments. `validate_reports=1` adds a second linear scan of each
generated report; disable it only after the same immutable specs have been tested against the target.

## Measured on one tablet {#measured}

Samsung Galaxy Tab S11 (SM-X730), Android 16, over USB from an Arch Linux host, on 2026-11-23. The PC starts a
timer right before it sends one mouse report (REL_X of 1 or -1) and stops it when it reads the matching line from
`adb shell getevent -t`. Every path is read through the same adb stream, so the return path adds the same cost to each and
only the differences between rows mean anything; the absolute values are higher than the true send latency.
300 single reports 20 ms apart, then 2000 reports at 1000 us. Two runs of each path:

| Path | Latency p50 | p90 | p99 | Burst arrival-interval error p50 |
|---|---|---|---|---|
| libaoahid (AOA over USB) | 3.4 to 3.5 ms | 5.1 to 5.6 ms | 6.9 to 7.9 ms | about 117 us |
| libadbhid (this library) | 5.0 ms | 6.9 to 7.3 ms | 8.8 to 9.7 ms | about 735 us |
| `adb shell` and one `UHID_INPUT2` write per byte | 5.1 ms | 7.1 to 7.5 ms | 9.3 to 11 ms | about 730 us |

`adbhid_node_submit` itself took about 90 us (p50). The library adds almost nothing to what an
adb shell stream costs; it is about 1.5 ms behind AOA, and at 1 kHz the reports arrive in clumps because
the adb stream batches them. The bench is `apps/aoahid_uhid_latency` in the author's workspace; it is not part of this repository.

## Not measured

- The latency of `shell,v2:` against `exec:` (design goal G2).
- End-to-end latency over wireless debugging.
- The round trip of an `ASK` control rule (a `GET_REPORT` held until `adbhid_device_control_reply`).
- The cost of `validate_reports`.

[TARGET_MATRIX.md](TARGET_MATRIX.md) lists what was confirmed on hardware.
