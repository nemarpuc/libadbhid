# Architecture

This document describes how libadbhid is put together. It is for contributors
and for users who need to reason about threading, lifetimes, or failure
handling. For the wire protocol see [PROTOCOL.md](PROTOCOL.md); for the full
function reference see [API.md](API.md); for the implementation behind it
(locks, the send path, teardown) see [INTERNALS.md](INTERNALS.md).

libadbhid is the sibling of [libaoahid](https://github.com/nemarpuc/libaoahid): the C ABI, the
profiles, the descriptor generator, the registration model and the bindings are the same
design; only the transport differs. libaoahid registers HID devices with the phone's USB
accessory driver over a USB cable; libadbhid starts an agent on the phone through adb and
creates the devices with `uhid`.

## Layers

```
application
   │  C ABI (include/adbhid.h)  or  C++ header (include/adbhid.hpp, namespace adbhid)
   ▼
src/api        ABI boundary: argument/struct validation, handle lifetimes, error records
src/profiles   immutable Spec per profile + per-Node report state machines
src/hid        HID report descriptor writer, builder, validator
src/transport  adb: sockets, smart-socket / shell / sync framing, the agent's frames
   │                                       proto/adbhid_frames.h (shared with the agent)
   ▼
adb server ── adbd ── agent/main.c ── /dev/uhid
```

No socket or C++ type crosses the public header. `src/transport/transport.hpp` is the internal
boundary: the layers above it see only plain host-side values.

## Object model

| Object | Created by | Owns / borrows |
| --- | --- | --- |
| Context | `adbhid_context_create` | The adb server's address, the event mode, the optional event thread, and a graveyard for teardown that could not finish in time. |
| Discovery | `adbhid_discover` | A snapshot of the devices the adb server listed. Independent lifetime. |
| Device | `adbhid_device_open` | One connection to one phone: a `shell,v2:` stream to a running agent, the read buffer, and a queue of output events for each Node. |
| Spec | `adbhid_spec_create_*` | An immutable, reference-counted profile description and its generated HID report descriptor. Not tied to a Context. |
| Node | `adbhid_node_open(device, spec, placement, timeouts, ...)` | One Spec's report state, a member of the registration named by the placement. Retains its Spec. |

Relationships: Context → Device → Registration → Node…. A registration is not a handle: it is
the Nodes the caller gave one registration number, and it owns the one uhid device the phone has
for them (see below). Closing a Device closes every Node still open on it; destroying a Context
tears down every child graph.

### uhid device numbers

The library numbers its uhid devices per Device from a monotonic counter starting at 1, so a number is
never reused while the Device is open, even when a registration is replaced. The agent has a table of
64 slots; the library maps a uhid device number to a slot while the device exists (`ADBHID_ERR_OVERFLOW`
when 64 exist at once). A uhid device belongs to a registration, not to a Node: `adbhid_node_id` returns
the library's number of a Node, and the uhid device number appears in `adbhid_error_detail.hid_id` and the log.

### Registrations

A Device holds registrations; each has the Nodes (in open order) that share one uhid device. uhid has no
request to extend a created device's descriptor ([PROTOCOL.md](PROTOCOL.md#uhid)), so any change of the set is
applied by replacing the device: the Nodes' neutral reports (one shared drain deadline), a `DESTROY` frame for the
old device, then `FEATURE` frames and a `CREATE` frame with the joined descriptor under a new number. Registrations
are applied one at a time; a failure leaves the registration stale, and `adbhid_device_commit` applies it again. The
rules for joining descriptors are pure code in `src/profiles/hid_layer.cpp`; the frames are in
`src/api/registration_ops.cpp`. A batch only defers the applying, so a set of Nodes costs one device instead of one per Node.

The identity (name, bus, vendor, product, version, country, phys, uniq) and the GET_REPORT answers are part of the Node's
placement, not of its Spec: a Spec says what the device reports, the placement says who it claims to be and where. Nodes of one
registration must have equal identities because they are one uhid device.

## Event modes and threading

The mode is fixed at `adbhid_context_create`:

| Mode | Who reads the connections | Locking |
| --- | --- | --- |
| `ADBHID_EVENT_CALLER_POLL` | The caller, through `adbhid_context_poll`. Frames from the agent are processed inside that call. No library thread is created. | No internal lock. |
| `ADBHID_EVENT_INTERNAL_THREAD` | One library thread, which waits in `poll(2)` (`WSAPoll` on Windows) on every Device's socket and a wake-up socket. | Device state shared with the thread is under a mutex per Device. |

What the reading side does: it splits the shell stream into packets and the standard-output bytes into frames, answers nothing
itself, completes `STATUS` frames for the call waiting for them, puts `OUTPUT` frames in the Node's queue (64 events, oldest
dropped), records `ERROR` frames as latched errors, and notes end of file as `ADBHID_ERR_NO_DEVICE`. Sends are the application's
calls writing to the socket directly, so reports do not wait for the thread.

Serialization rules, from the header contracts:

- Every application call that touches one Context (including its Devices and Nodes) must be serialized by the caller. The library
  does not make concurrent application calls on one Context safe, in either mode.
- Separate Contexts are independent.
- Spec objects are immutable; concurrent reads are allowed while each reader holds a reference (`adbhid_spec_retain` / `adbhid_spec_release`).
- `adbhid_last_error` is thread-local and valid until that thread's next call.
- Never call close/destroy functions from the log sink.

### Checking the serialization rule {#checking-the-serialization-rule}

Breaking the first rule is undefined behavior that usually shows up far from its cause. A library built with
`-DADBHID_CHECK_SERIALIZATION=ON` (off by default; on in the `dev` preset) ends the process, with a line on stderr that names the
second call (the function, or for the report-state calls their field name, such as `mouse.move`), when a thread enters a call on a
Context while another thread is inside one. It is a debugging aid, not a lock: it adds an atomic exchange to every checked call and
is not meant for release builds, whose code it does not change when off. It is left out of the `tsan` preset: its own atomic orders
the calls of different threads, which would hide from ThreadSanitizer the unsynchronized calls that happen not to overlap.

It checks the calls whose contract in `adbhid.h` says they must be serialized with every other call on the Context. It does not check:

- `adbhid_node_id` and `adbhid_node_manifest`, which only have to be kept apart from the Node's teardown;
- the Spec functions and the discovery snapshot readers;
- a call on a null or closed handle;
- a call made from inside another call on the same thread (the log sink must not call into its Context, and this does not catch it);
- a call that enters after `adbhid_context_destroy` or `adbhid_context_destroy_blocking` has started: those two only look, on entry, for a thread already inside.

## Send path

Each Node has at most one report in flight.

1. **Update.** A profile call (`adbhid_keyboard_key`, `adbhid_touchscreen_contact`, `adbhid_mouse_move`, `adbhid_gamepad_axis`, …)
   changes the Node's state. It does not block, allocate, log, or do I/O. It returns `ADBHID_ERR_BUSY` while a report (or a
   multi-packet touch frame) is in flight.
2. **Submit.** `adbhid_node_submit` serializes the dirty state into the Device's send buffer as an `INPUT` frame inside one shell
   packet and writes it to the socket in one call, waiting at most `send_timeout_ms` when the socket is full. The report is
   *accepted* when the write has returned. `adbhid_node_submit_blocking` repeats this until every dirty report has been written.
   `adbhid_raw_submit` copies caller bytes for a Raw Node.
3. **On the phone.** adbd hands the bytes to the agent's standard input; the agent does one `write()` of `UHID_INPUT2` to the
   node's `/dev/uhid` descriptor. A failed write is an `ERROR` frame, latched on the Device and reported by the next call or by
   `adbhid_device_latched_error`.

With `validate_reports = 1` in `adbhid_device_options`, each generated report is decoded again against the Spec before it is sent.
The path allocates nothing: the send buffer is part of the Device, sized from `maximum_report_bytes`.

### Registration and close

`adbhid_node_open` adds the Node to its registration and applies it: a `DESTROY` frame first when the registration already had a
uhid device, then `FEATURE` frames, then one `CREATE` frame with the descriptor, whose `STATUS` answer the call waits for within the
`control_timeout_ms` of its `adbhid_commit_timeouts`. If creating fails, the registration is put back as it was. A `DESTROY` that
fails is remembered and sent first the next time the registration is applied, or at Device teardown.

`adbhid_node_close` waits up to the `drain_timeout_ms` of its `adbhid_commit_timeouts` (zero is `ADBHID_ERR_UNSET_FIELD`) for the
pending report, finishes any touch frame, sends the neutral reports the profile requires (every key and button up, contacts lifted,
axes at rest), and then applies the registration without the Node: `DESTROY` for the last Node, else a replacement. A failed step does
not stop the next one. If a report is still being written at the deadline, the Node close returns `ADBHID_CLOSE_PENDING` and the
Node stays the caller's; a Device close instead closes the connection, which makes the agent destroy every uhid device and exit.

## Design decisions {#design-decisions}

Each decision has three lines: **Decision**, **Reason** and **Rejected**. The first seven were made in libaoahid, whose
ARCHITECTURE.md records their reasons with commits; they are kept here because this library is built on them. Where a reason is
not recorded, it says so.

### Zero inference {#zero-inference}

**Decision:** Usages, logical ranges, bit widths, Report IDs, Linux HID parser limits, timeouts, agent directory, adb server address
and the device's bus are caller inputs. A required field or timeout left zero is `ADBHID_ERR_UNSET_FIELD` (or `ADBHID_ERR_PARAM`)
before any I/O, and every enumeration starts at `1`, so a zeroed enum field is refused too. The `adbhid_*_options_init` functions and
the `ADBHID_*_TIMEOUT_MS` constants give one working set of values the caller can read and change; the library never puts its own value
in place of a zero.

**Reason:** libaoahid made zero `ADBHID_ERR_UNSET_FIELD` "instead of a library-chosen value" and moved every timeout into the
arguments of the call that waits. Why a library-chosen value was unwanted is not recorded beyond that.

**Rejected:** Zero selecting a library-chosen value in `adbhid_device_open` or the profile factories, and timeouts kept in
`adbhid_device_options`.

### No convenience names

**Decision:** No exported function name contains `default`, `preset`, `standard` or `typical` as an underscore-separated word.
`tools/symbol-lint/symbol_lint.py` checks the names (`BANNED_CONVENIENCE_RE`) and calls `adbhid_context_create` and every
`adbhid_spec_create_*` with an all-zero options structure, failing if one accepts it.

**Reason:** Not recorded; the check enforces [Zero inference](#zero-inference) on the names.

**Rejected:** Factory functions in the C ABI that pick product or target values behind such a name.

### One immutable Spec, shared by Nodes

**Decision:** `adbhid_spec_create_*` builds the report descriptor and its `ReportLayout` in one pass (`DescriptorBuilder` in
`src/hid/descriptor_builder.cpp`), validates them before any I/O, and returns an immutable `adbhid_spec` whose atomic `references`
count each Node that uses it raises. Nodes on different Devices can share one Spec.

**Reason:** Not recorded. The code says only that the builder makes "a report descriptor and its input layout in the same pass".

**Rejected:** None recorded.

### Two event modes

**Decision:** Each Context picks `ADBHID_EVENT_CALLER_POLL` (no library thread, no lock) or `ADBHID_EVENT_INTERNAL_THREAD` (one thread
reads every Device's connection and shared state is under a mutex per Device).

**Reason:** Why both modes are offered is not recorded (libaoahid had both for its libusb event loop). Caller-poll lets an application
that already owns an event loop, or must not create threads, drive the library.

**Rejected:** A fixed polling interval on the thread: it waits in `poll(2)` until a socket is readable or the wake-up socket is written.

### No retry

**Decision:** Every frame is sent once. A report that failed on the phone is reported, never resent: it may have been delivered, and a
resend could repeat a key press, contact or relative motion. A report the library refused before writing stays pending, so the caller's
next submit sends it again.

**Reason:** libaoahid's rule, kept: "the library never retries a transfer". An unconfirmed automatic retry was reverted there.

**Rejected:** Automatic resend after an error, and waiting for the phone to reconnect.

### A C ABI with C++ forwarders and generated bindings

**Decision:** The binary boundary is 53 C functions with `struct_size`-prefixed option structures and opaque handles; exceptions stop at
the boundary (`ADBHID_C_*_CATCH` in `src/api/support.hpp`) and the C++ runtime is linked statically. `include/adbhid.hpp` forwards every
function under namespace `adbhid` and adds the option functions (`adbhid::device_options` and the others) and `SpecPtr` / `DiscoveryPtr`.
`tools/bindings/generate.py` writes the Python, C# and Rust declarations from `include/adbhid.h`.

**Reason:** The header "forwards every function of adbhid.h unchanged"; the generator is shared with libaoahid and libmimusb. The C++
runtime was linked statically in libaoahid without a recorded reason.

**Rejected:** Typed C++ node references, and hand-maintained per-language declarations.

### NKRO keyboard and Game Pad collection only

**Decision:** The Keyboard profile emits a one-bit-per-Usage Variable bitmap only, and the Gamepad profile always emits the Generic Desktop
Game Pad Application Collection.

**Reason:** With the bitmap "any number of simultaneously pressed keys up to the declared range is reported at once, so there is no Array
slot count and no ErrorRollOver (0x01) overflow encoding". The Joystick collection was removed after a source audit: Linux `hid-input.c`
maps Joystick buttons to `BTN_JOYSTICK` and Game Pad buttons to `BTN_GAMEPAD`
([hid-input.c](https://git.kernel.org/pub/scm/linux/kernel/git/torvalds/linux.git/tree/drivers/hid/hid-input.c?h=v6.18)), AOSP `Generic.kl`
maps only codes 304 and up to the named `BUTTON_A`, `BUTTON_B` and following keycodes and 288 to 303 to `BUTTON_1` to `BUTTON_16`
([Generic.kl](https://android.googlesource.com/platform/frameworks/base/+/1cdfff555f4a21f71ccc978290e2e212e2f8b168/data/keyboards/Generic.kl)),
and `EventHub.cpp` classifies a device as a gamepad when it has any of the gamepad keycodes (`openDeviceLocked` in
[EventHub.cpp](https://android.googlesource.com/platform/frameworks/native/+/4f463a6b1de9198963dc6aff74154a504ba3f8f6/services/inputflinger/reader/EventHub.cpp)).

**Rejected:** The Array keyboard with ErrorRollOver and the Joystick Application Collection.

### adb as the transport, and an agent in C

**Decision:** The library talks to the adb server over a TCP socket and runs one small C program on the phone, instead of using libusb
and the accessory driver, or `adb shell` with `input` commands, or an Android app.

**Reason:** The adb server is already running for anyone who debugs a phone; it needs no driver changes on Windows, no exclusive USB
access, and no udev rule. uhid lets the caller choose the device's name, bus and ids, and returns Output reports, which AOA's HID
cannot. The agent is C with no dependency beyond bionic, about 10 KB per ABI, because it is pushed on every new library version and
has to start fast.

**Rejected:** Reimplementing the adb USB protocol (a second user of the USB interface, and no Windows without a driver), the `input`
shell command (a process start per event; no multi-touch or pen), and an APK (needs installation and a permission that grants uhid).

### The shell service `shell,v2:`, and frames over it

**Decision:** Frames travel in the standard input and output of `shell,v2:`, which needs Android 7 or later. A frame has a 16-bit
length, a type and a node index; both sides compile the same header, `proto/adbhid_frames.h`.

**Reason:** `shell,v2:` is binary-safe and carries the exit code and end of file, so the agent can tell that the host is gone and clean up
(PROTOCOL.md, "The shell protocol"). A single header compiled by both sides keeps them from disagreeing.

**Rejected:** The old `shell:` service (a tty may rewrite bytes), `exec:` (it works, but nothing tells the agent when the connection
closes on every adbd version; not measured here), and a second TCP port forwarded with `adb forward` (an extra step with its own
failure modes). The latency of `shell,v2:` against `exec:` has not been measured (docs/LATENCY.md).

### Synchronous completion

**Decision:** A report is accepted when its bytes have been written to the adb connection. There is no transfer pool and no
asynchronous completion; a failure on the phone comes back from a later call.

**Reason:** adb gives the sender no per-report acknowledgement worth waiting for, and a round trip for each report would add the latency
the library exists to avoid. `INPUT` frames therefore have no answer.

**Rejected:** An acknowledgement frame for each report.

## Error model

- Every fallible function returns `adbhid_result` (`int32_t`). `ADBHID_OK` is 0; errors are the `ADBHID_ERR_*` constants;
  `ADBHID_CLOSE_PENDING` means a close could not finish within its budget and the handle is still the caller's. Every close and destroy
  follows the same ownership rule ([API.md](API.md#close-and-destroy)).
- `adbhid_last_error()` returns a thread-local `adbhid_error_detail`: code, the field name, a reason string, the system error number,
  the frame type, uhid device number, Report ID, and offset/length where relevant.
- `adbhid_result_name()` maps a code to its name.
- Failures on the phone's side are latched per Device. `ADBHID_ERR_NO_DEVICE` is sticky; other latched errors are consumed when reported.
- C++ exceptions never cross the ABI. Allocation failure and unexpected exceptions become `ADBHID_ERR_INTERNAL`.

## ABI stability

- All public enums are `int32_t` typedefs with anonymous-enum constants, so struct layout does not depend on compiler enum sizing.
- Every options struct starts with `uint32_t struct_size`, which must equal `sizeof` the struct in the release the caller links against; a
  mismatch returns `ADBHID_ERR_PARAM`. Most also carry a `reserved` field that must be zero.
- Handles are opaque pointers. The `*_init` functions are `static inline` in the header, so they add nothing to the binary ABI.
- `ADBHID_VERSION_MAJOR/MINOR/PATCH` and `adbhid_version()` report the version.
- Layout is guarded by `tests/abi` (C and C++ ABI tests, a layout oracle, and `check_abi_golden.py`) and by the generated bindings: the
  Python, C#, and Rust declarations come from `adbhid.h` through `tools/bindings/generate.py`, and each language compares its layout with the oracle.
- The library is built with `-fvisibility=hidden`; only `ADBHID_API` symbols are exported.
- The frame layout between library and agent is not part of the ABI: the two are shipped together, and the agent file name carries its hash.
  `ADBHID_FRAME_VERSION` is in `HELLO` so a mismatch is `ADBHID_ERR_AGENT_VERSION` and not a misread.

## Source tree

| Path | Contents |
| --- | --- |
| `include/adbhid.h` | The stable C ABI, with per-function ownership, blocking, synchronization, and result contracts. |
| `include/adbhid.hpp` | Header-only C++ forwarders to the C ABI (namespace `adbhid`). |
| `proto/adbhid_frames.h` | The frames between library and agent; compiled into both. |
| `agent/` | `main.c`, the program that runs on the phone, and its CMake project for the NDK. |
| `src/api/` | The ABI boundary (except the profile entry points, in `src/profiles/`) in `c_api_context.cpp` (Context and event thread), `c_api_device.cpp` (discovery, Devices), `c_api_node.cpp` and `c_api_send.cpp`; their shared internals in `context_ops.cpp` (deferred errors, option checks, graveyard), `device_ops.cpp`, `registration_ops.cpp` (applying registrations) and `node_ops.cpp` (report state, drain and teardown), declared in `support.hpp` and `internal.hpp`; `error_detail.cpp` (thread-local error record, struct validation). |
| `src/hid/` | Item writer, descriptor builder, descriptor validator, report layout. |
| `src/profiles/` | One `spec_<profile>.cpp` (Spec factory and descriptor generation) and one `state_<profile>.cpp` (that profile's mutators) per profile, which are also where those C entry points are defined; `spec.cpp` and `state.cpp` hold what every profile shares, and `spec_support.hpp` / `state_support.hpp` the checks and helpers the profile files use. |
| `src/transport/` | `net.cpp` (sockets), `adb_wire.cpp` (smart-socket, shell and sync framing), `transport.cpp` (the Device: frames, send path, reading, output queues). |
| `bindings/` | Python, C#, and Rust bindings over the C ABI. |
| `tests/` | `unit/`, `sim/` and `fake_adbd/` (the fake adb server with a fake agent, in C++ for the library's tests and in Python for the bindings'), `agent/` (the real agent against a fake uhid socket), `abi/`, `golden/` (expected descriptors as hex), `fuzz/`, `cmake/` (package tests), `hidtools/`, `release/`. |
| `tools/` | `symbol-lint/`, `check_*.py` contract and license checks, `generate-support-table/`, `bindings/`, `proto/` (embeds the agents), `release/`, `docs/`. |

## Building and checking

```sh
cmake --preset dev && cmake --build --preset dev && ctest --preset dev
cmake --preset tsan && cmake --build --preset tsan && ctest --preset tsan
./build/dev/adbhid_tests profiles   # only the named suites: item_writer, profiles, spec_options, raw_descriptor, hid_layer, sim_adb
```

Tests run against the fake adb server and never need a phone or `adb`. `-DADBHID_SANITIZE=ON` enables ASan and UBSan. Library code
compiles with `-Werror -Wconversion -Wsign-conversion -fno-rtti`. CI also runs clang-format, clang-tidy, the symbol lint, and the
`tools/check_*.py` scripts.

## Hardware status

Which devices, hosts, and profiles have been confirmed on real hardware is recorded in [TARGET_MATRIX.md](TARGET_MATRIX.md); the
profiles are described in [PROFILES.md](PROFILES.md).
