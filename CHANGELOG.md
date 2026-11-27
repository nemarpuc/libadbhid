# Changelog

All notable changes to libadbhid are recorded here. This project follows
[Semantic Versioning](https://semver.org/spec/v2.0.0.html). A release section
is dated and states whether the release was verified on hardware.

## [Unreleased]

## [0.1.2] - 2026-11-27

**Not hardware-verified.** This release was tested against the fake adb server and the agent against a stand-in for
`/dev/uhid`, with no phone. It breaks the ABI and the source API of 0.1.1 (the library is below 1.0.0); the agent
frame version is still 2.

### Changed

- `ADBHID_ERR_PROTOCOL` is 4, the number `MIMUSB_ERR_PROTOCOL` has; `ADBHID_ERR_NO_SERVER` is 20.
- Control rules and replies take libmimusb's names and types. `adbhid_control_rule.bytes` is `data`, `length` and
  `adbhid_node_placement.rule_count` are `size_t`, the domain fields are typed, and the rule's `reserved` field is
  gone. The actions are `ADBHID_CONTROL_ANSWER` (1), `_ACCEPT` (3), `_ASK` (4) and `_STALL` (5).
- `adbhid_reply_action` and `adbhid_control_late_action` are one `adbhid_control_action`:
  `ADBHID_CONTROL_ACTION_ANSWER` (2), `_STALL` (3) and `_DROP` (4).
- `adbhid_node_reply` is `adbhid_device_control_reply`. Its token is the event's `control_token`, which names the uhid
  device, so it needs no Node; it may be called from the event sink or from any thread while the Device is open.
- `adbhid_node_poll_output` is `adbhid_node_poll_event`, and `adbhid_output_event` is `adbhid_event`, which also
  carries the `registration`, `value` (the device flags of `START`, which `report_type` held) and `data`. The
  `ADBHID_OUTPUT_*` kinds are `ADBHID_EVENT_*`, and the Output report kind is `ADBHID_EVENT_OUTPUT_REPORT`.

### Added

- `adbhid_device_options.event_sink` and `event_user`: events reach a callback as they are read, without a queue or a
  copy, as in libmimusb.

### Fixed

- A failed allocation ended the process: while opening a Device, or while a uhid device was created or destroyed, a `std::bad_alloc` left a `noexcept` function. The calls now return `ADBHID_ERR_INTERNAL`, or `ADBHID_ERR_NO_DEVICE` when the failure lost the connection.
- An allocation or stream failure while the agent started was reported as `ADBHID_ERR_AGENT_EXEC`; it is now `ADBHID_ERR_INTERNAL` or `ADBHID_ERR_PROTOCOL`.
- After a Device was lost to an error other than `ADBHID_ERR_NO_DEVICE`, a second `adbhid_device_latched_error` returned `ADBHID_OK`. It now returns `ADBHID_ERR_NO_DEVICE`.
- `adbhid_node_open` succeeded on a device that was already gone, returning a Node whose reports failed with `ADBHID_ERR_BUSY` and advice to commit, which did nothing. It now returns `ADBHID_ERR_NO_DEVICE`, and so does a send on a Node that was staged when the device left.
- A null options, placement or timeouts structure returned `ADBHID_ERR_PARAM` without recording it, so `adbhid_last_error` still described success. It now names the structure.
- A Device whose connection closed is no longer polled. Its socket stayed readable, so the event thread spun on one
  CPU core until the Device was closed, and `adbhid_context_poll` returned at once.
- The agent no longer sleeps without a limit when an `ASK` request's time passes between two of its steps; the
  `when_late` reply was then delayed until other input arrived.
- `adbhid_device_open` fails when the Device cannot be added to the Context, instead of opening a Device whose events
  are never read.
- In caller-poll mode, `adbhid_node_submit_blocking` no longer waits up to 1 ms after writing a report.
- `adbhid_node_submit_blocking` returns `ADBHID_ERR_BUSY` at once for a Node whose registration is staged, instead of
  retrying until `ADBHID_ERR_TIMEOUT`.
- Errors of an unfinished report name the `INPUT` frame in `request`, not an AOA request number.

## [0.1.1] - 2026-11-23

Partially hardware-verified: the v2 agent, a mouse Node and the latency run were checked on one Samsung tablet
(SM-X730); control rules answered through hidraw on a phone were not. See
[docs/TARGET_MATRIX.md](docs/TARGET_MATRIX.md#recorded-results).

### Added

- A raw descriptor may declare Output and Feature items: `requires_output` and `requires_feature_response` in
  `adbhid_raw_options` accept them (libmimusb's design). Output reports reach `adbhid_node_poll_output`. Generated
  profiles are unchanged and declare Input items only.
- Control rules decide the phone's `GET_REPORT` and `SET_REPORT` the way libmimusb's control rules decide a control
  request (`adbhid_control_rule`, in `adbhid_node_placement.rules`): `ANSWER` replies with bytes the agent holds,
  `ACCEPT` replies with success and passes the data on, `ASK` holds the request until `adbhid_node_reply` answers it
  (the event carries a `token`; `timeout_ms` is 1 to 5000 and `when_late` says what happens after it), `STALL`
  replies with an error. A rule matches a direction, optionally a report type and a Report ID; the first match
  decides and a request no rule matches is refused. `adbhid_node_set_rule_data` changes an `ANSWER` rule's bytes at
  any time. The C++, Python, C# and Rust bindings have both calls.
- `adbhid_node_poll_output` also returns `ADBHID_OUTPUT_GET_REPORT` (a held `GET_REPORT`), `ADBHID_OUTPUT_START` and
  `ADBHID_OUTPUT_STOP` (the kernel bound or unbound the device).
- `adbhid_report_type` names the uhid report type of an output event.
- Example `adbhid_verify_raw_leds`: a raw keyboard whose Caps Lock LED comes back as an Output report.

### Changed

- Frame version 2: `FEATURE` became `RULE` (one control rule, put at an index of the agent's table of 16, before or
  after `CREATE`), `REPLY` is new, and the `OUTPUT` frame carries the token of a held request. An agent of version 1
  is `ADBHID_ERR_AGENT_VERSION`.
- A `SET_REPORT` the phone sends is no longer acknowledged by default: with no rule that accepts or asks, it is
  refused. Nothing is answered that the program did not say to answer.
- `adbhid_output_event.reserved` is now `token`; `adbhid_node_placement.features` is `rules`.
- `adbhid_spec_create_raw` no longer judges the descriptor. It reads item boundaries (short and long items) and
  works out the wire length of each report, and refuses only what it cannot represent: an item that runs past the
  end, a Report ID outside 1-255 or after unnumbered data, an arithmetic overflow, a table that does not match the
  Input reports, Output or Feature items without `requires_output` / `requires_feature_response`. Usages, Logical
  and Physical extents, Units, Collections, Delimiters, reserved tags and flag bits, field widths and spans are the
  phone's HID parser's to judge when the device is created. A descriptor with no Input report takes an empty
  accepted-report table. Generated profiles are validated as before.

## [0.1.0] - 2026-11-22

First release. Partially hardware-verified: the transport (agent push and start, uhid create and
destroy, clean shutdown) and the built-in/external classification were checked on one Samsung
tablet (SM-X730); see [docs/TARGET_MATRIX.md](docs/TARGET_MATRIX.md#recorded-results) for what has run
on a phone.

### Added

- A C++20 library that presents HID devices to an Android phone through `uhid`, reached over the adb server, behind a
  stable C ABI (`adbhid.h`) with a header-only C++ facade (`adbhid.hpp`). It is the sibling of libaoahid: the profiles,
  the descriptor generator, the registration model (Nodes with the same registration are one uhid device) and the
  bindings are the same design; only the transport differs.
- The agent (`agent/main.c`, about 10 KB for each of `arm64-v8a`, `armeabi-v7a`, `x86_64` and `x86`): built with the
  NDK, embedded in the library, pushed to the phone through `sync:` and run through `shell,v2:`. It exits and destroys
  its devices when the connection closes. The frames between library and agent are in `proto/adbhid_frames.h`.
- The identity of a device (name, bus, vendor, product, version, country, phys, uniq) is part of the Node's placement,
  so a program chooses what Android sees, including `BUS_I2C` for a built-in device
  ([docs/PROTOCOL.md](docs/PROTOCOL.md#built-in-or-external)).
- Output reports, `SET_REPORT`, open and close events come back through `adbhid_node_poll_output`; `GET_REPORT` is
  answered from the Feature values given in the placement.
- Profiles: Keyboard, Mouse, Touchscreen, Touchpad, Pen, Digitizer, Gamepad, Toggle, Raw, and the battery report.
- Python, C# and Rust bindings generated from the header, with owning `Session`, `AdbSession` and `Context` types; the
  Python and Rust tests run against a fake adb server (`tests/fake_adbd/`).
- Tests: unit, sim (the fake adb server), the real agent against a stand-in for `/dev/uhid`, the C and C++ ABI, golden
  descriptors, package layout; CI for Linux (glibc and musl), Windows and macOS.
- Documentation in `docs/`, generated API reference (`tools/docs/generate_api_reference.py`).

### Hardware

- One Samsung Galaxy Tab S11 (Android 16): the agent runs from `/data/local/tmp`, creates a uhid keyboard, and Android
  lists it as external for `bus` 3 and as built-in for `bus` 0x18. Nothing else has run on a phone.
