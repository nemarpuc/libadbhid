# Protocol: adb, the agent and uhid

libadbhid reaches an Android phone through the adb server on the computer. It starts a
small program, the *agent*, on the phone, and the agent creates input devices with
Linux's `uhid` interface. This document explains each layer as libadbhid uses it, which
source defines it, and which library function sends what.

```
your program ── libadbhid ── TCP ── adb server ── USB/Wi-Fi ── adbd ── agent ── /dev/uhid ── kernel HID ── Android input
```

## The adb server: smart sockets

The library speaks to the adb server on a TCP socket (`127.0.0.1` port `5037` unless the
options say otherwise). A request is the length of the text as four hexadecimal digits,
then the text; the server answers `OKAY` or `FAIL` followed by a length-prefixed message
([adb `OVERVIEW.TXT`](https://android.googlesource.com/platform/packages/modules/adb/+/refs/heads/main/OVERVIEW.TXT)
and [`SERVICES.TXT`](https://android.googlesource.com/platform/packages/modules/adb/+/refs/heads/main/SERVICES.TXT),
AOSP `platform/packages/modules/adb`). The library uses these services:

| Service | Used by | Purpose |
|---|---|---|
| `host:devices-l` | `adbhid_discover` | The devices the server knows: serial, state (`device`, `unauthorized`, `offline`), and `product:`, `model:`, `device:`, `transport_id:` |
| `host:transport:<serial>` | `adbhid_device_open` | Switches the connection to one device; every later service on that connection goes to it |
| `shell,v2:<command>` | `adbhid_device_open` | Runs a command with the shell protocol (below) |
| `sync:` | `adbhid_device_open` | File transfer: pushes the agent |

An unreachable server is `ADBHID_ERR_NO_SERVER`, a device in state `unauthorized` is
`ADBHID_ERR_UNAUTHORIZED`, a malformed answer is `ADBHID_ERR_PROTOCOL`. Each service gets a
connection of its own, except the one that carries the agent, which stays open for the life
of the Device.

## The shell protocol {#the-shell-protocol}

`shell,v2:` (Android 7 and later; `SERVICES.TXT`, "shell,v2") multiplexes standard input,
output, error and the exit code over one stream. Every packet is a one-byte id, a four-byte
little-endian length and that many bytes: id 0 is standard input, 1 standard output, 2 standard
error, 3 the exit code, 4 closes standard input (`shell_protocol.h` in the same directory of
AOSP). The library uses it for two things: reading `ro.product.cpu.abilist` with
`getprop`, and carrying the agent's frames in standard input (host to agent) and standard
output (agent to host). A frame stream through a plain pipe would also work, but `shell,v2:`
is binary-safe where the old `shell:` service is not (it can rewrite line endings on a tty).

Closing the connection closes the agent's standard input. The agent treats end of file as
"the host is gone", destroys every uhid device it made and exits, so a program that crashes
leaves nothing on the phone.

## Pushing the agent {#pushing-the-agent}

`adbhid_device_open` picks the embedded agent for the first ABI of the phone's
`ro.product.cpu.abilist` the build has one for, and puts it in `agent_directory` under
`adbhid_agent-<hash>`, where `<hash>` is the first 16 hex digits of the agent's SHA-256. If
a file of that name and size is already there (a `STAT` on the `sync:` service) nothing is
pushed. Otherwise a `SEND` with mode `0100755` and the file's data in `DATA` chunks of up to
64 KiB, then `DONE`, copies it (`sync` protocol, [`SYNC.TXT`](https://android.googlesource.com/platform/packages/modules/adb/+/refs/heads/main/SYNC.TXT)).
Then `shell,v2:` runs `<agent_directory>/adbhid_agent-<hash>`.

`/data/local/tmp` is the directory the adb shell user can write and execute from (it is the
directory `adb` tools use for their own helper programs); a mount with `noexec` makes the
start fail with `ADBHID_ERR_AGENT_EXEC`.

## Frames {#frames}

Host and agent exchange frames inside the shell stream. `proto/adbhid_frames.h` is
compiled into both sides, so the layouts below cannot differ between them. Every
multi-byte value is little-endian. A frame is `length u16 | type u8 | node u8 | payload`;
`length` counts the type, node and payload bytes. The limit is 8192 bytes; a report,
descriptor, or the bytes of a rule or a reply is at most 4096 bytes.

| Type | Direction | Payload | Answer |
|---|---|---|---|
| `HELLO` (1) | agent to host, first frame | version u8, sdk u8, max nodes u8, reserved u8, uid u32, uhid errno u32 | none |
| `CREATE` (2) | host to agent | bus u16, reserved u16, vendor u32, product u32, version u32, country u32, name[128], phys[64], uniq[64], descriptor length u16, descriptor | `STATUS` |
| `RULE` (3) | host to agent, before or after `CREATE` (puts one control rule at an index of the agent's table, at most the number of rules held, so a rule is appended or replaced) | index u8, direction u8 (0 GET, 1 SET), report type u8 (0 Feature, 1 Output, 2 Input, 255 any), match report id u8, report id u8, action u8 (1 ANSWER, 2 ACCEPT, 3 ASK, 4 STALL), when late u8 (1 STALL, 2 DROP), reserved u8, timeout ms u16, length u16, bytes | `STATUS` |
| `INPUT` (4) | host to agent | the report, the Report ID first when the descriptor has them | none |
| `DESTROY` (5) | host to agent | none | `STATUS` |
| `STATUS` (6) | agent to host | request type u8, reserved u8 + u16, errno u32 | |
| `OUTPUT` (7) | agent to host | kind u8 (0 Output report, 1 SET_REPORT, 2 open, 3 close, 4 GET_REPORT, 5 start, 6 stop), report type u8, report id u8, token u8, bytes | |
| `ERROR` (8) | agent to host | request type u8, reserved u8 + u16, errno u32 | |
| `REPLY` (9) | host to agent, the answer to a held request | token u8, action u8 (1 ANSWER, 2 STALL, 3 DROP), length u16, bytes | none |

`node` is the agent's index for one uhid device (1 to 64); the library chooses it. The agent
opens `/dev/uhid` once for each node, so one device's reports never wait behind another's.
`HELLO` tells the library what the agent found: the frame version (a different one is
`ADBHID_ERR_AGENT_VERSION`), the Android SDK level, and the `errno` of a trial open of
`/dev/uhid` (nonzero is `ADBHID_ERR_NO_UHID`, with `transport_status` set to it).

`INPUT` is fire-and-forget: the agent writes `UHID_INPUT2` and sends nothing back unless
the write fails, which it reports with an `ERROR` frame that the library returns from a later
call ([API.md](API.md#submission)). `OUTPUT` frames become `adbhid_event`s
([API.md](API.md#events)).

## uhid {#uhid}

`/dev/uhid` lets a user-space program create a HID device whose reports it supplies
([`Documentation/hid/uhid.rst`](https://docs.kernel.org/hid/uhid.html) and the structures in
[`include/uapi/linux/uhid.h`](https://github.com/torvalds/linux/blob/master/include/uapi/linux/uhid.h)).
The agent uses these events:

| Frame | uhid event | Notes |
|---|---|---|
| `CREATE` | `UHID_CREATE2` | name, phys, uniq, bus, vendor, product, version, country and the report descriptor |
| `INPUT` | `UHID_INPUT2` | the report, up to 4096 bytes (`UHID_DATA_MAX`) |
| `DESTROY` | `UHID_DESTROY` | removes the device |
| `OUTPUT` | `UHID_OUTPUT`, `UHID_OPEN`, `UHID_CLOSE` | what the system sends to the device |
| | `UHID_GET_REPORT` | decided by the first matching `RULE`: answered with `UHID_GET_REPORT_REPLY` from its bytes, or held until a `REPLY` or the rule's timeout, or refused |
| | `UHID_SET_REPORT` | the same, with `UHID_SET_REPORT_REPLY`; the data is passed on in an `OUTPUT` frame when a rule accepts or asks |
| `OUTPUT` | `UHID_START`, `UHID_STOP` | the kernel bound or unbound a driver (start carries the device flags) |

Unlike AOA's `ACCESSORY_REGISTER_HID` (see libaoahid), the device exists as soon as the
agent's `UHID_CREATE2` returns, and its name, bus and ids are the caller's. The kernel's HID
core then binds a driver and creates `evdev` nodes as for any HID device. Two limits come from
the kernel and not from this library: uhid cannot add a report descriptor to a created device,
so a registration with more Nodes is a new uhid device (see
[API.md](API.md#shared-registrations)); and the shell user must be allowed to open
`/dev/uhid` (on most Android builds it is group `uhid`, and the shell user is in it; some
builds forbid it with SELinux, which is `ADBHID_ERR_NO_UHID`).

## Built-in or external {#built-in-or-external}

Android's `EventHub` decides whether an input device is built in or external when it opens the
`evdev` node. In `EventHub::isExternalDeviceLocked` a device is *external* when its input
device configuration (`.idc` file) does not say `device.internal`, and its bus is `BUS_USB`
or `BUS_BLUETOOTH`
([`EventHub.cpp`](https://android.googlesource.com/platform/frameworks/native/+/4f463a6b1de9198963dc6aff74154a504ba3f8f6/services/inputflinger/reader/EventHub.cpp),
`frameworks/native` commit `4f463a6b1de9198963dc6aff74154a504ba3f8f6`, `isExternalDeviceLocked`; read
from memory of that commit's structure, so check the function if you rely on its exact test);
the input device's `bus` is what `UHID_CREATE2` gave the kernel, which `evdev` reports as
`input_id.bustype`. The library does not choose it: `adbhid_identity.bus` is required.

Observed on one tablet (SM-X730, `adb shell dumpsys input`): a uhid keyboard with `bus` 3 is listed with
`IsExternal: true`; the same keyboard with `bus` 0x18 (`BUS_I2C`) is listed with `IsExternal: false`
and a different key layout file. [TARGET_MATRIX.md](TARGET_MATRIX.md) records it. What Android then does
differently for a built-in device (key layout, whether the on-screen keyboard is hidden for a hardware
keyboard, per-device settings) depends on the release.

## How Android sees the device

After `UHID_CREATE2` the Linux HID core (`drivers/hid/hid-core.c`, `drivers/hid/hid-input.c`,
`drivers/hid/hid-multitouch.c`) binds a HID driver and creates `evdev` `/dev/input/event*` nodes.
Android's `EventHub::openDeviceLocked` opens those nodes and assigns input device classes, and
`InputReader::createDeviceLocked` attaches the input mappers that turn kernel events into
Android `KeyEvent` and `MotionEvent` streams (both in
[`frameworks/native`](https://android.googlesource.com/platform/frameworks/native/+/4f463a6b1de9198963dc6aff74154a504ba3f8f6/services/inputflinger/reader/),
commit `4f463a6b1de9198963dc6aff74154a504ba3f8f6`;
[Android Input overview](https://source.android.com/docs/core/interaction/input)). Which kernel
driver binds, and how Android classifies the device, depends on the descriptor and on that
device's kernel and Android version. See [PROFILES.md](PROFILES.md) and [TARGET_MATRIX.md](TARGET_MATRIX.md).

### Report IDs and HID devices {#report-ids-and-hid-devices}

- **Report IDs work.** A descriptor with Report IDs is parsed by the ordinary HID core. In
  `hid_get_report` (`drivers/hid/hid-core.c`, tag v6.12) the report number is `data[0]` when
  `report_enum->numbered` is set, and `hid_report_raw_event` skips that byte. So the payload of an
  `INPUT` frame starts with the Report ID, and an ID the descriptor does not declare is dropped
  with a debug message only.
- **A joined descriptor becomes one input device for each Application Collection, as far as read.**
  `hid_generic_probe` (`drivers/hid/hid-generic.c`) sets `HID_QUIRK_INPUT_PER_APP`. In
  `hidinput_connect` (`drivers/hid/hid-input.c`, tag v6.12) a report is attached to an existing input
  device by `hidinput_match_application` when `hid->maxapplication > 1` and the quirk is set. That
  function matches on the report's application, so Report IDs of the same application share one input
  device. It also keeps System Control and Consumer Control reports with an earlier Keyboard
  application, so a keyboard and a media-key Node of one registration reach Android as one input
  device. `hidinput_allocate` appends a suffix to the input device's name (`Keyboard`, `Keypad`,
  `Mouse`, `Stylus`, `Pen`, `Touchscreen`, `Touchpad`) only when the quirk is set and
  `maxapplication > 1`. This was read for `hid-generic`; `hid-multitouch` was not.
- **Android classifies the `evdev` device, not the HID device.** In `EventHub::openDeviceLocked` the
  class comes from the key, relative and absolute bits: `KEYBOARD` from keys below `BTN_MISC` or from
  `BTN_WHEEL` up, `CURSOR` from `BTN_MOUSE` with `REL_X` and `REL_Y`, `TOUCH_MT` from
  `ABS_MT_POSITION_X` and `_Y` (`EventHub.cpp`, same commit).
- **Identity.** Android's identifier hashes vendor, product, `uniqueId` and `nonce`, and uses the name
  and location only when vendor and product are both 0 (`generateDescriptor` in `EventHub.cpp`, same
  commit). So two devices with the same vendor, product and no `uniq` get the same descriptor apart
  from the nonce, which depends on the order in which they were connected. Give each device a `uniq`
  (or different ids) when you need Android to tell them apart across reconnects.

A descriptor with several Report IDs in one device is also possible with `adbhid_spec_create_raw`.

## Host-side caveats {#host-side-caveats}

- **One adb server, many clients.** The adb server is shared, so `adb` itself, Android Studio and
  libadbhid can use the same phone at once; there is no exclusive access, which was the limit of
  the USB-based libaoahid. The agent is one more process in the phone's shell.
- **Wireless debugging** (Android 11 and later) and `adb connect` give the same `host:devices-l`
  entries, so the library does not care how the phone is attached.
- **Windows.** The adb server listens on the loopback address there too; the library uses Winsock
  and `WSAPoll`. A phone needs a working adb driver (the maker's, or Google's USB driver for Google
  devices) to be listed by the server at all.
- **adb server version.** The library uses services that all supported `adb` versions have
  (`host:devices-l`, `host:transport:`, `shell,v2:` since Android 7's adbd, `sync:`). It does not
  start the server; run `adb start-server`.

## What libadbhid does, and where

| Step | Function | What goes over adb |
| --- | --- | --- |
| Find devices | `adbhid_discover` | `host:devices-l` |
| Open the device | `adbhid_device_open` | `host:transport:`, `shell,v2:getprop ro.product.cpu.abilist`, `sync:` (`STAT`, `SEND`, `DATA`, `DONE`) unless the file is there, `shell,v2:<agent>` and the `HELLO` frame |
| Create a uhid device | `adbhid_node_open`, `adbhid_device_batch_end`, `adbhid_device_commit` | For each registration that changes: `DESTROY` for the device it had, then `RULE` frames and `CREATE` with the joined descriptor under a new node |
| Send input | `adbhid_node_submit`, `adbhid_node_submit_blocking`, `adbhid_raw_submit` | `INPUT` |
| Receive output | The event sink, or `adbhid_node_poll_event` and `adbhid_context_poll` | `OUTPUT` frames, passed to the sink or queued per uhid device |
| Remove | `adbhid_node_close`, `adbhid_device_close`, context destroy | Neutral reports as needed, then `DESTROY`; closing the connection ends the agent |

The implementations are in `src/transport/` (`net.cpp` the sockets, `adb_wire.cpp` the smart-socket,
shell and sync framing, `transport.cpp` the frames and the Device) and `agent/main.c`.

## Primary sources

- **adb protocol**: AOSP `platform/packages/modules/adb`,
  [`OVERVIEW.TXT`](https://android.googlesource.com/platform/packages/modules/adb/+/refs/heads/main/OVERVIEW.TXT)
  (smart sockets),
  [`SERVICES.TXT`](https://android.googlesource.com/platform/packages/modules/adb/+/refs/heads/main/SERVICES.TXT)
  (`host:` services, `shell,v2:`),
  [`SYNC.TXT`](https://android.googlesource.com/platform/packages/modules/adb/+/refs/heads/main/SYNC.TXT)
  (`sync:`). The branch moves; the services above are old and stable. The shell protocol's packet ids
  are in `shell_protocol.h` of the same tree.
- **uhid**: [`Documentation/hid/uhid.rst`](https://docs.kernel.org/hid/uhid.html) and
  [`include/uapi/linux/uhid.h`](https://github.com/torvalds/linux/blob/master/include/uapi/linux/uhid.h)
  (`UHID_CREATE2`, `UHID_INPUT2`, `UHID_DESTROY`, `UHID_OUTPUT`, `UHID_GET_REPORT`, `UHID_SET_REPORT`,
  `UHID_DATA_MAX`).
- **Linux HID subsystem**: `drivers/hid/hid-core.c`, `drivers/hid/hid-generic.c`,
  `drivers/hid/hid-input.c` (tag v6.12) and `drivers/hid/hid-multitouch.c`.
- **Android input**: `platform/frameworks/native` commit `4f463a6b1de9198963dc6aff74154a504ba3f8f6`,
  [`services/inputflinger/reader/EventHub.cpp`](https://android.googlesource.com/platform/frameworks/native/+/4f463a6b1de9198963dc6aff74154a504ba3f8f6/services/inputflinger/reader/EventHub.cpp)
  (`EventHub::openDeviceLocked`) and
  [`InputReader.cpp`](https://android.googlesource.com/platform/frameworks/native/+/4f463a6b1de9198963dc6aff74154a504ba3f8f6/services/inputflinger/reader/InputReader.cpp)
  (`InputReader::createDeviceLocked`), and the [Android Input overview](https://source.android.com/docs/core/interaction/input).
- **Android Debug Bridge**: <https://developer.android.com/tools/adb>.

## Hardware status

Which devices, hosts, and profiles have been confirmed on real hardware is
recorded in [TARGET_MATRIX.md](TARGET_MATRIX.md).

See also: [README.md](https://github.com/nemarpuc/libadbhid#readme), [ARCHITECTURE.md](ARCHITECTURE.md),
[QUICKSTART.md](QUICKSTART.md), [LIMITS.md](LIMITS.md).
