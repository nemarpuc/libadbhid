# C API

`include/adbhid.h` is the stable C ABI. It exposes opaque handles and
fixed-width types only; no C++ or socket type crosses the boundary. Each
exported function has an Ownership / Blocking / Synchronization / Returns
contract in the header; this page explains how the pieces fit together and
ends with a [reference entry for each function](#function-reference). For
the object model and threading internals see [ARCHITECTURE.md](ARCHITECTURE.md);
for the adb, agent and uhid details see [PROTOCOL.md](PROTOCOL.md).

Every result and option domain (`adbhid_result`, `adbhid_event_mode`,
`adbhid_profile_kind`, ...) is an `int32_t` typedef with integral constants, so
structure layout does not change when a compiler uses short enums.
`tests/abi/test_c_abi.c` asserts every domain width.

## Structure rules

- Every top-level options structure starts with `struct_size` and `reserved`.
  `struct_size` is `sizeof(struct_type)` and every `reserved*` field is zero.
  A size mismatch fails with `ADBHID_ERR_PARAM`, so an old binary and a new
  header never silently reinterpret a structure.
- Each options structure has an initializer, `adbhid_<structure>_init`, that
  sets `struct_size`, zeroes the rest and fills in working values (see
  [Initial values](#initial-values)). Start from it and change only what you need.
- A required field left zero is refused with `ADBHID_ERR_UNSET_FIELD`; the
  library never puts a value of its own in its place. Every enumeration starts
  at 1, so a zeroed enumeration field is always refused rather than read as a
  choice. Where zero is a real value (a logical minimum, a neutral axis value,
  a vendor id of 0, a count of optional barrel buttons) the field has no
  "unset" meaning, and what is optional has its own `enable_*` flag or count.
- `enable_*`, `has_*` and the other flags are exactly 0 or 1. A disabled
  field's declaration must be all zero.

## Initial values {#initial-values}

The initializers are `static inline` functions in `adbhid.h`, so they are not
in the binary ABI. `adbhid.hpp` adds one function per initializer that
returns the initialized structure (`adbhid::device_options` returns what
`adbhid_device_options_init` fills in; see [C++ header](#c-header)). The
Python, C# and Rust bindings carry the same values (`adbhid.initial`, the
`Init()` methods, `Default`), and a test in each compares them byte for byte
with the compiled C initializers; the generated structures alone, such as a
Python `ctypes` structure created without arguments, set only `struct_size`.

| Initializer | What it fills in |
|---|---|
| `adbhid_context_options_init` | `ADBHID_EVENT_INTERNAL_THREAD`, `ADBHID_LOG_DISABLED`. The adb server's address (`server_host`, `server_port`) is yours: adb's own default is `127.0.0.1` port `5037`. |
| `adbhid_device_options_init` | A 10 s connect timeout; reports up to 1024 bytes; the Linux HID limits of [LIMITS.md](LIMITS.md) (4096, 256, 4, 256, 12288, 65528); `validate_reports = 0`. `agent_directory` is yours. |
| `adbhid_node_placement_init`, `adbhid_commit_timeouts_init` | `struct_size` only: the registration number, the identity (name and bus are required) and the two waits are the caller's. |
| `adbhid_keyboard_options_init` | Usages `0x04` (Keyboard a) to `0xDD` (Keypad Hexadecimal), plus the modifiers. |
| `adbhid_mouse_options_init` | 5 buttons; X and Y -32767..32767 in 16 bits; wheel and pan -127..127 in 8 bits. |
| `adbhid_toggle_options_init` | Consumer Control (`0x0C/0x01`, field page `0x0C`). The four parallel arrays (`allowed_usages`, `usage_semantics`, `expected_linux_event_types`, `expected_linux_codes`) and `allowed_usage_count` are yours to set. |
| `adbhid_gamepad_options_init` | Axes X, Y, Z, Rz (-127..127 in 8 bits, at rest at 0), 12 buttons from Button 1, an eight-way Hat. |
| `adbhid_touchscreen_options_init` | 10 contacts in one report; Contact ID 0..15 in 4 bits; X and Y 0..32767 in 16 bits; Contact Count 0..10 in 4 bits. |
| `adbhid_touchpad_options_init` | As the touchscreen with 5 contacts, plus one click button. |
| `adbhid_pen_options_init`, `adbhid_digitizer_options_init` | X and Y 0..32767 in 16 bits; pressure 0..4095 in 12 bits; one Barrel Switch; hover. |
| `adbhid_raw_options_init`, `adbhid_capability_manifest_init` | `struct_size` only. |

`adbhid_integer_field_make(minimum, maximum, bits)` builds one field without
physical units.

The timeouts are arguments, not options. `ADBHID_CONNECT_TIMEOUT_MS` (10000),
`ADBHID_CONTROL_TIMEOUT_MS` (2000), `ADBHID_SEND_TIMEOUT_MS` (500) and
`ADBHID_DRAIN_TIMEOUT_MS` (1000) are values that work with the same phones; the
library never uses them by itself.

## Handles and ownership

| Handle | Owns | Lifetime |
|---|---|---|
| `adbhid_context` | The adb server's address, optionally one event thread, and a graveyard for Devices that are still closing. | Destroy last. |
| `adbhid_discovery` | A point-in-time list of the devices the adb server shows, and every string returned by `adbhid_discovery_get`. | Independent of the Context once created. |
| `adbhid_device` | One adb connection to one phone (a `shell,v2:` stream to the agent), its Nodes and their output queues. | Closed by `adbhid_device_close`, which also closes its children. |
| `adbhid_spec` | An immutable descriptor and report layout. Reference-counted (`adbhid_spec_retain` / `adbhid_spec_release`); usable on any number of Devices and Contexts. | Until the last reference is released. |
| `adbhid_node` | Mutable profile state, a member of one registration. Retains its Spec. | Until `adbhid_node_close` returns anything but `ADBHID_CLOSE_PENDING`, or its Device closes. |

A *registration* is the set of Nodes the caller gave one registration number: the
phone sees them as one uhid device ([Shared registrations](#shared-registrations)).
A Node number (`adbhid_node_id`) names a Node on its Device: from 1, unique, never
reused while the Device is open. It is not the uhid device number.

The library numbers its uhid devices per Device, starting at 1, and never reuses a
number while the Device is open, also when a registration is replaced.
`adbhid_error_detail.hid_id` reports the one an error concerns. The agent on the phone
keeps at most 64 uhid devices at a time.

`adbhid_spec_descriptor` and `adbhid_spec_manifest` pointers stay valid while
the Spec reference is held. `adbhid_node_manifest` pointers stay valid until the
Node closes.

## Event modes and threading {#event-modes-and-threading}

`adbhid_context_options.event_mode` is one of two modes
(`adbhid_context_options_init` selects the internal thread):

- `ADBHID_EVENT_CALLER_POLL`: the library creates no thread and takes no
  send-path lock. The application serializes every call on the Context and
  reads what the phones sent (replies, events, a lost connection) with
  `adbhid_context_poll(context, timeout_ms)` (`timeout_ms = 0` does not wait).
  Calling `adbhid_context_poll` in the other mode returns `ADBHID_ERR_UNSUPPORTED`.
- `ADBHID_EVENT_INTERNAL_THREAD`: the Context runs one thread that reads every
  Device's connection with `poll(2)` (`WSAPoll` on Windows) and a wake-up socket.
  The application must still serialize its own calls on one Context; the thread
  only reads what the phone sends, and calls the log sink and a Device's event sink.

An event or log sink runs on the thread that reads the connection (the internal
thread, or inside the call that reads it) or on the calling thread. It must not
call back into the library, with one exception: an event sink may call
`adbhid_device_control_reply`, which may also be called from any thread while the
Device is open. A sink that blocks delays every Device of its Context.

A Node has at most one report in flight. A state call made while it is in
flight returns `ADBHID_ERR_BUSY`, so a completion never consumes a newer
relative delta or lifecycle edge. A report is *accepted* when its bytes have been
written to the adb connection, which is when the submit call completes; the
library has no transfer pool and no asynchronous completion to wait for.

`cmake --preset tsan && cmake --build --preset tsan && ctest --preset tsan`
runs the test suite under ThreadSanitizer. It covers only the concurrency the
API allows; calls the caller must serialize are still the caller's responsibility.

## Functions {#functions}

| Group | Functions |
|---|---|
| Diagnostics | `adbhid_last_error`, `adbhid_result_name`, `adbhid_version` |
| Context | `adbhid_context_create`, `adbhid_context_poll`, `adbhid_context_destroy`, `adbhid_context_destroy_blocking` |
| Discovery | `adbhid_discover`, `adbhid_discovery_count`, `adbhid_discovery_get`, `adbhid_discovery_destroy` |
| Device | `adbhid_device_open`, `adbhid_device_close`, `adbhid_device_batch_begin`, `adbhid_device_batch_end`, `adbhid_device_commit`, `adbhid_device_latched_error` |
| Spec factories | `adbhid_spec_create_keyboard`, `_mouse`, `_toggle`, `_gamepad`, `_touchscreen`, `_touchpad`, `_pen`, `_digitizer`, `_raw` |
| Spec access | `adbhid_spec_retain`, `adbhid_spec_release`, `adbhid_spec_descriptor`, `adbhid_spec_manifest` |
| Node | `adbhid_node_open`, `adbhid_node_close`, `adbhid_node_id`, `adbhid_node_manifest`, `adbhid_node_submit`, `adbhid_node_submit_blocking` |
| Events and rules | `adbhid_node_poll_event`, `adbhid_node_set_rule_data`, `adbhid_device_control_reply` |
| Profile state | `adbhid_keyboard_key`, `adbhid_mouse_move`, `adbhid_mouse_scroll`, `adbhid_mouse_button`, `adbhid_toggle_usage`, `adbhid_gamepad_button`, `adbhid_gamepad_axis`, `adbhid_gamepad_dpad`, `adbhid_touchscreen_contact`, `adbhid_touchpad_contact`, `adbhid_touchpad_button`, `adbhid_pen_update`, `adbhid_digitizer_update`, `adbhid_battery_update`, `adbhid_raw_submit` |

Each function has an entry in the [Function reference](#function-reference).
`adbhid_version()` returns `(major << 24) | (minor << 16) | patch`; the header
also defines `ADBHID_VERSION_MAJOR`, `_MINOR`, and `_PATCH`.
`adbhid_result_name()` returns the constant's name, or
`"ADBHID_RESULT_UNKNOWN"` for an unknown value.

## Open sequence {#open-sequence}

The phone needs USB debugging (or wireless debugging) on and must have accepted
this computer's adb key, and the adb server must be running (`adb start-server`);
[QUICKSTART.md](QUICKSTART.md) says how to check each.

1. `adbhid_context_create` with the adb server's host and port.
2. `adbhid_discover(context, control_timeout_ms, &discovery)` (a zero timeout
   is `ADBHID_ERR_UNSET_FIELD`). It asks the adb server for its device list
   (`host:devices-l`). Every entry has the `serial` the next call needs and a
   `state`: only `"device"` can be opened; `"unauthorized"` is a phone that has
   not accepted this computer's key. An unreachable server is `ADBHID_ERR_NO_SERVER`.
   To skip discovery, fill `adbhid_device_info` from your own knowledge: only
   `serial` is read by `adbhid_device_open`.
3. `adbhid_device_open(context, info, &options, &device)`. In order, within
   `connect_timeout_ms` for each step: it connects to the server and selects the
   device, reads `ro.product.cpu.abilist`, pushes the embedded agent for the
   phone's ABI to `agent_directory` unless a file with the same name and size is
   there, starts it with `shell,v2:` and waits for its first frame. The agent's
   file name carries its hash, so two library versions never share a file. A
   phone older than Android 7 (no shell protocol) or an ABI the build has no
   agent for is `ADBHID_ERR_UNSUPPORTED`; a failed push or start is
   `ADBHID_ERR_AGENT_EXEC`; a phone without `/dev/uhid` access for the shell user
   is `ADBHID_ERR_NO_UHID`.
4. Create Specs with the profile factories (no I/O; may run on any thread).
5. `adbhid_node_open` for each Spec, with an `adbhid_node_placement` (the
   registration number, the identity and optional GET_REPORT answers) and the
   two waits. It sends one create frame to the agent, which makes the uhid
   device and answers. Android sees the new input device before the call
   returns, so there is nothing to wait for before the first input.
   Opening several Nodes of one registration at once costs a uhid device each
   time unless they are opened inside a batch
   ([Shared registrations](#shared-registrations)).
6. Change state with the profile calls and send it with `adbhid_node_submit`
   or `adbhid_node_submit_blocking`.
7. Read what the phone sent back (LEDs, rumble, the opening of the device) with
   `adbhid_node_poll_event`, or give the Device an event sink
   ([Events](#events)).

Closing the Device, destroying the Context or ending the program closes the
connection; the agent reads end of file on its standard input, removes every uhid
device it made and exits, so nothing stays on the phone.

## Device options {#device-options}

`adbhid_device_options` has these fields; `adbhid_device_options_init` fills in all
but `agent_directory`.

- `agent_directory`: where the agent is put on the phone, absolute and without a
  trailing slash. It must be writable by the shell user and not mounted `noexec`;
  `/data/local/tmp` is the usual choice and the one adb's own tools use.
- `connect_timeout_ms`: the wait of each step of `adbhid_device_open`.
- `maximum_report_bytes`: the largest report a Node may send, at most 4096 (the
  size of `uhid_input2_req.data`).
- `linux_hid` (`adbhid_linux_hid_policy`), all required and nonzero:
  `descriptor_bytes`, `fields_per_report`, `global_stack_depth`,
  `report_size_bits`, `usages` and `report_data_bits`. Every Spec records its
  own requirements for these while it is built; `adbhid_node_open` compares them
  with the Device's policies and returns `ADBHID_ERR_OVERFLOW` before it sends
  anything if one is exceeded. Pick values for the kernel you target;
  [LIMITS.md](LIMITS.md) lists the values in one Linux revision.
- `validate_reports`: 0 or 1. With 1, every generated report is decoded again
  before it is sent and checked for wire length, Report ID prefix, field
  ranges, signedness, Null encoding, and zero padding. With 0 the serializer's
  own bounds checks still run. Raw reports are always checked for an exact
  accepted Report ID and length.

`adbhid_device_open` copies the options; your structure is never modified.

## Identity {#identity}

`adbhid_node_placement.identity` is what the uhid device calls itself, the fields of
`struct uhid_create2_req` ([`linux/uhid.h`](https://github.com/torvalds/linux/blob/master/include/uapi/linux/uhid.h)):
`name` (required), `phys`, `uniq`, `bus`, `vendor`, `product`, `version`, `country`.
Nodes of one registration are one uhid device, so their identities must be equal
(`ADBHID_ERR_PARAM`, field `node.identity`).

`bus` decides how Android classes the device: `BUS_USB` (3) and `BUS_BLUETOOTH` (5)
make it an *external* device, any other bus, for example `BUS_I2C` (`0x18`), a
*built-in* one. [PROTOCOL.md](PROTOCOL.md#built-in-or-external) gives the source
and what changes (the key layout file and the "external keyboard" settings).
`bus` is required and nonzero, so nothing is chosen for you.

`adbhid_node_placement.rules` lists the Node's control rules, which decide what the
phone's `GET_REPORT` and `SET_REPORT` get (see [Control rules](#control-rules)). They
are sent before the create frame, so the agent can answer the kernel's request on the
phone without a round trip to this computer.

## Timeouts {#timeouts}

No wait is kept in the library: every call that can wait takes its timeout in
milliseconds as an argument, and zero is refused with `ADBHID_ERR_UNSET_FIELD`
before anything is done (nothing is consumed). A timeout is a failure
deadline, not a delay: a call that completes earlier returns immediately.

| Argument | Calls | Scope |
|---|---|---|
| `control_timeout_ms` | `adbhid_discover`, `adbhid_device_close`, `adbhid_context_destroy`, `adbhid_context_destroy_blocking`, and the `adbhid_commit_timeouts` of `adbhid_node_open`, `adbhid_node_close`, `adbhid_device_batch_end`, `adbhid_device_commit` | Each create, destroy or server request the other side answers. |
| `send_timeout_ms` | `adbhid_node_submit`, `adbhid_raw_submit` | Writing the report to the adb connection. A timed-out touch report leaves the contacts it lifted occupied; close and reopen that Node. |
| `drain_timeout_ms` | `adbhid_device_close`, `adbhid_context_destroy*`, and the `adbhid_commit_timeouts` of the Node and batch calls | How long a close, or a change of a registration, waits for the neutral reports it sends. |
| `timeout_ms` | `adbhid_node_submit_blocking`, `adbhid_context_poll`, `adbhid_context_destroy_blocking` | The whole call. |

`adbhid_node_open`, `adbhid_node_close`, `adbhid_device_batch_end` and
`adbhid_device_commit` take both waits as one `adbhid_commit_timeouts`; a zero in
either is `ADBHID_ERR_UNSET_FIELD`. `adbhid_device_close` and the Context calls
keep the two integers, as they replace no registration.

## Shared registrations {#shared-registrations}

One registration number, one uhid device: the phone has a single HID device for
the Nodes that share a number, built from their descriptors joined in the order
the Nodes were opened ([PROTOCOL.md](PROTOCOL.md#hid-flow)). uhid cannot add a
report descriptor to a created device, so every change of the set replaces it:
the Nodes involved send their neutral reports within `drain_timeout_ms`, the
agent destroys the old uhid device, and a new one is created from the joined
descriptor under a new number. Applications that attach and detach their
devices one by one should therefore keep each Node in a registration of its own.

Nodes may share a registration only when:

- every Spec declares Report IDs (the Report IDs a profile's battery report uses
  included), and no Report ID is used twice in the registration
  (`ADBHID_ERR_PARAM`, field `node.report_id`);
- their identities are equal (field `node.identity`);
- at most one of them has a battery report (field `node.battery`);
- every Spec but the last leaves Unit, Unit Exponent, Physical Minimum and
  Maximum at zero and no pushed global state, as the profile factories do
  (`ADBHID_ERR_UNSUPPORTED`, field `spec.descriptor.globals`: only a Raw Spec can break it);
- the joined descriptor fits the Device's limits (`ADBHID_ERR_OVERFLOW`).

`adbhid_device_batch_begin` makes `adbhid_node_open` and `adbhid_node_close`
only stage their change: the checks run at once, nothing is sent, and a staged
Node is returned with no uhid device yet (its submits return `ADBHID_ERR_BUSY`,
field `node.registration`). `adbhid_device_batch_end` applies every changed
registration once, in the order of its first change, and returns the first
error. `adbhid_device_commit` applies the same changes outside a batch; use it
after an error. It creates again every registration that differs from what
the phone has. A registration that fails to apply keeps its Nodes; the phone may
meanwhile have no uhid device for it, and the Nodes' submits return
`ADBHID_ERR_BUSY` until a commit succeeds.

## Submission {#submission}

`adbhid_node_submit(node, send_timeout_ms)` serializes the Node's pending state into
one report and writes it to the adb connection as one `INPUT` frame, then returns.
If nothing changed it returns `ADBHID_OK` without sending. The agent turns the frame
into one `UHID_INPUT2` write; `INPUT` frames get no answer.

`adbhid_node_submit_blocking(node, timeout_ms)` keeps submitting until the Node has
nothing left to send or the timeout expires (`timeout_ms = 0` is
`ADBHID_ERR_UNSET_FIELD`). Use it to flush every mouse-delta fragment, touch
continuation packet, and pen tool-change report in one call.

A failure on the phone's side (the agent could not write the report, the connection
dropped) is returned by a later call on that Node, by `adbhid_device_latched_error`
and by `adbhid_context_poll`. `ADBHID_ERR_NO_DEVICE` is sticky for the Device; other
latched errors are reported once.

The library never retries. A report that was written to the connection may have been
delivered, so a timeout or an I/O error consumes the submitted state: resending could
repeat a key press, contact, or relative motion. A report the library refused before
writing it (`ADBHID_ERR_STALL` from the agent for a bad node, `ADBHID_ERR_BUSY` for a
staged registration) stays pending, and the next submit sends it again.
`examples/c/verify/verify_common.h` shows a bounded resend.

## Events {#events}

What the phone sends back arrives as an `adbhid_event`: the `kind`, the
`registration` of the uhid device it happened on, and, where the kind has them, the
`report_type`, `report_id`, `data`, `value` and `control_token`.

| Kind | Meaning |
|---|---|
| `ADBHID_EVENT_OUTPUT_REPORT` | An Output report: keyboard LEDs, rumble (uhid `UHID_OUTPUT`). |
| `ADBHID_EVENT_SET_REPORT` | A `SET_REPORT` of an Output or Feature report that a rule took: `ACCEPT` (`control_token` 0, already answered) or `ASK` (`control_token` nonzero, waiting for `adbhid_device_control_reply`). |
| `ADBHID_EVENT_GET_REPORT` | A `GET_REPORT` that an `ASK` rule holds: no data, `control_token` nonzero. |
| `ADBHID_EVENT_OPEN` | An app or the system opened the input device. |
| `ADBHID_EVENT_CLOSE` | The last reader closed it. |
| `ADBHID_EVENT_START` | The kernel bound a driver to the device (`UHID_START`); `value` holds the device flags. |
| `ADBHID_EVENT_STOP` | It was unbound (`UHID_STOP`). |

A program takes them in one of two ways, chosen when the Device is opened.

- **Event sink.** `adbhid_device_options.event_sink` (with `event_user`) is called for
  each event as it is read: on the internal thread with `ADBHID_EVENT_INTERNAL_THREAD`,
  and inside the call that reads the connection (`adbhid_context_poll`, or a call that
  waits for the agent) otherwise. `data` points into the library's buffer and is valid
  only during the call, and `registration` tells the uhid devices apart. The sink may
  call `adbhid_device_control_reply` and no other function of the library, and while it
  runs no Device of the Context is read.
- **Queue.** Without a sink, `adbhid_node_poll_event(node, &event, buffer, capacity)`
  returns the oldest event of the Node's uhid device, copying the data to `buffer`, or
  `ADBHID_ERR_TIMEOUT` when there is none (it never waits). `event.struct_size` must be
  set. Each uhid device queues up to 64 events. When the queue is full the oldest is
  dropped and the next call returns `ADBHID_ERR_OVERFLOW` once.
  `ADBHID_ERR_OVERFLOW` also comes back when `capacity` is smaller than the data; the
  event stays queued. In caller-poll mode events arrive in `adbhid_context_poll`; with
  the internal thread they arrive by themselves.

## Control rules {#control-rules}

The phone reads a report with `GET_REPORT` and writes one with `SET_REPORT`, and the
kernel waits for the device's answer: uhid gives it 5 seconds
([`drivers/hid/uhid.c`](https://github.com/torvalds/linux/blob/master/drivers/hid/uhid.c),
`UHID_TIMEOUT`). What the answer is, is decided by the Node's rules
(`adbhid_control_rule`), which the agent holds, 16 for each uhid device. It tries them
in order (the Nodes of one registration in the order they were opened) and the first
one whose direction, report type and Report ID match decides. A request no rule matches
is answered with an error: nothing is guessed. A rule names its direction
(`ADBHID_CONTROL_GET_REPORT` or `_SET_REPORT`), may name a report type and a Report ID
(a field is matched only when its `match_*` flag is 1), and has one action:

| Action | Direction | What happens |
|---|---|---|
| `ADBHID_CONTROL_ANSWER` | GET_REPORT | The agent replies with the rule's `data`, without a round trip. `adbhid_node_set_rule_data` changes it at any time. |
| `ADBHID_CONTROL_ACCEPT` | SET_REPORT | The agent replies with success at once; the data comes to the program as an `ADBHID_EVENT_SET_REPORT` with `control_token` 0. |
| `ADBHID_CONTROL_ASK` | both | The agent holds the request and the program decides: an event carries a `control_token`, and `adbhid_device_control_reply(device, token, action, data, length, send_timeout_ms)` answers it. If no reply comes within `timeout_ms` (1 to 5000, no default), the agent does `when_late`: `ADBHID_CONTROL_ACTION_STALL` replies with an error, `ADBHID_CONTROL_ACTION_DROP` replies with nothing and the kernel gives up by itself. A reply to a request that is no longer held is dropped without an error. |
| `ADBHID_CONTROL_STALL` | both | The agent replies with an error (the phone sees `EIO`). |

`ADBHID_CONTROL_ACTION_ANSWER` with data answers a `GET_REPORT`, and with no data
accepts a `SET_REPORT`; `ADBHID_CONTROL_ACTION_STALL` refuses it;
`ADBHID_CONTROL_ACTION_DROP` says nothing. The agent holds 16 requests for each uhid
device; a 17th is refused at once. `adbhid_device_control_reply` may be called from the
event sink, or from any thread while the Device is open; replying from the sink is the
quickest way. The round trip to the phone is two frames over adb, so an `ASK` is for
answers the program has to compute, and an `ANSWER` rule for those it can say in
advance.

## Profile state calls

Each profile has one set of state calls. Every call validates its arguments
against the Spec, returns `ADBHID_ERR_BUSY` while a report is in flight, and
returns `ADBHID_ERR_NO_DEVICE` once the Device is lost. None of them performs
I/O or allocates.

| Profile | Calls |
|---|---|
| Keyboard | `adbhid_keyboard_key(node, usage, down)` |
| Mouse | `adbhid_mouse_move(node, dx, dy)`, `adbhid_mouse_scroll(node, wheel, pan)`, `adbhid_mouse_button(node, button, down)` |
| Toggle | `adbhid_toggle_usage(node, usage, down)` |
| Gamepad | `adbhid_gamepad_button(node, button, down)`, `adbhid_gamepad_axis(node, axis_index, value)`, `adbhid_gamepad_dpad(node, up, down, right, left)` |
| Touchscreen | `adbhid_touchscreen_contact(node, contact_id, down, x, y, extra)` |
| Touchpad | `adbhid_touchpad_contact(node, contact_id, down, x, y, extra)`, `adbhid_touchpad_button(node, button, down)` |
| Pen | `adbhid_pen_update(node, &sample)` |
| Digitizer | `adbhid_digitizer_update(node, &sample)` |
| Battery report (any profile with `enable_battery`) | `adbhid_battery_update(node, strength)` |
| Raw | `adbhid_raw_submit(node, report, length, send_timeout_ms)` (validates, copies, and writes the report directly) |

`down` and the D-pad directions must be exactly 0 or 1. Buttons are
one-based. What each call derives, and which values stay the caller's choice,
is in [PROFILES.md](PROFILES.md). In short:

- **Edge guard.** A press/release edge that has not yet been accepted in a
  report cannot be replaced by the opposite edge; that call returns
  `ADBHID_ERR_BUSY` until the pending edge is sent. This applies to keys,
  buttons, toggles, D-pad, touch contacts, and pen tool state.
- **Keyboard.** `usage` is a modifier (`0xE0`-`0xE7`) or a Usage in the Spec's
  range. There is no release-all call; closing the Node sends a report with
  every key up.
- **Mouse.** Deltas accumulate in signed 64-bit totals (overflow returns
  `ADBHID_ERR_OVERFLOW`); `adbhid_mouse_scroll` on an axis the Spec did not
  enable returns `ADBHID_ERR_UNSUPPORTED`.
- **Toggle.** `down = 1` presses an allow-listed `usage` and `down = 0` releases
  that same `usage`. Each Usage is its own bit, so several can be held at once.
- **Touch.** `down = 1` places a new `contact_id` or moves an active one;
  `down = 0` lifts an active one at the given final x/y. `extra` may be null;
  a nonzero value for a field the Spec did not enable is rejected. No free
  slot returns `ADBHID_ERR_OVERFLOW`.
- **Pen and Digitizer.** Each call sends the whole state as one sample. There is
  no separate depart call: `in_range = 0` takes the tool away, and X/Y, tilt,
  and twist in that sample go out as given, so repeat the last position to
  leave the pointer where it was.
- **Touch together with a mouse.** A Touchscreen Node and a Mouse Node on the
  same device are separate input devices; the library does not coordinate
  their reports.
- **Battery report.** `adbhid_battery_update` works on a Node whose Spec was
  created with `enable_battery = 1`. The level is sent by the next submit that
  has no input report to send, and only when it changed.

No profile generates key repeat, debounce, long-press, or any other timed
action.

### C++ header {#c-header}

`include/adbhid.hpp` forwards every function of `adbhid.h` unchanged under
namespace `adbhid`, without the `adbhid_` prefix (`adbhid_keyboard_key` is
`adbhid::keyboard_key`). Types, arguments, and results are those of the C API;
the header adds no type aliases. It adds two things:

- one function per initializer that returns the initialized structure by
  value: `adbhid::context_options`, `adbhid::device_options`,
  `adbhid::node_placement`, `adbhid::commit_timeouts`, one per profile
  (`adbhid::keyboard_options` to `adbhid::raw_options`), and `adbhid::capability_manifest`;
- `adbhid::SpecPtr` and `adbhid::DiscoveryPtr`, `std::unique_ptr` types that
  release a Spec reference or destroy a discovery snapshot. Context, Device and
  Node stay plain pointers: closing them takes timeouts and may return
  `ADBHID_CLOSE_PENDING`, which a destructor could neither report nor retry.

## Manifest

`adbhid_spec_manifest` and `adbhid_node_manifest` fill an
`adbhid_capability_manifest` (set `struct_size`, zero `reserved`):

- `input_supported = 1`, `output_supported = 1` (the phone can send Output reports and
  `SET_REPORT` back, see [Events](#events)),
  `feature_transport_supported = 1` (GET_REPORT and SET_REPORT follow the
  placement's `rules`);
- `android_status`: `ADBHID_ANDROID_PORTABLE_CANDIDATE` for a form that follows
  documented Android input behavior, `ADBHID_ANDROID_CONDITIONAL` when behavior
  depends on the Android release, kernel, or OEM, and `ADBHID_ANDROID_UNKNOWN`
  for Raw Specs. This is a static classification of the descriptor, not a test
  result; see [PROFILES.md](PROFILES.md#hardware-status) for what has been
  tested;
- `profile_kind`;
- `reports` / `report_count`: every Input Report ID and its exact wire length (empty when the descriptor has no Input report);
- `descriptor_length`.

## Close and destroy {#close-and-destroy}

Closing a Node waits for its pending report, sends a neutral/release report if the
device is still present, then sends a destroy frame, which the agent answers after it
has removed the uhid device.

Every close and destroy call follows one rule:

| Result | The handle |
|---|---|
| `ADBHID_ERR_PARAM`, `ADBHID_ERR_UNSET_FIELD` | Nothing was done; it is still yours. |
| `ADBHID_CLOSE_PENDING` | The object is still busy; it is still yours. Call again later (in caller-poll mode after `adbhid_context_poll`). |
| Anything else | The object is gone. An error says what failed on the way out, such as a report that failed earlier or a destroy the agent refused. |

Where `ADBHID_CLOSE_PENDING` can come from:

- `adbhid_node_close`: a report of the Node is still being written at the drain
  deadline. After an error that consumed the Node the phone may still have its
  uhid device; `adbhid_device_commit` (or closing the Device) removes it.
- `adbhid_context_destroy`: a Device teardown is still waiting.
- `adbhid_context_destroy_blocking`: as `adbhid_context_destroy`, when its own
  `timeout_ms` passed first.

`adbhid_device_close` never returns it: it closes the connection, which makes the agent
remove every uhid device of the Device. A consumed pointer must never be passed to the
API again.

## Errors {#errors}

`adbhid_last_error()` returns the calling thread's diagnostic record without
changing it. Every other function replaces the record: success resets it to
`ADBHID_OK`; a failure fills `code`, `field`, `reason`, and, where they apply,
`transport_status` (the system error number, or the agent's errno), `request` (the frame
type involved), `node_id` (the library's number of the Node involved), `hid_id` (the uhid
device number involved), `report_id`, `offset`, and `length`.
The strings stay valid until the thread's next call into the library.
Functions that return a value rather than a result (`adbhid_discovery_count`,
`adbhid_discovery_get`, `adbhid_node_id`, `adbhid_version`) use 0 or null as
the failure value, and `void` functions report failure only through
`adbhid_last_error()`.

Output handles (`out_context`, `out_discovery`, `out_device`, `out_spec`,
`out_node`) are null on every failure.

The internal thread never writes to an application thread's record. Failures it sees
are stored on the Node, Device, or Context and published on the next application call
that touches them. If the thread itself stops, its error is returned by every later
call on that Context.

| Code | Meaning |
|---|---|
| `ADBHID_ERR_PARAM` | Invalid pointer, handle, struct size, or argument. |
| `ADBHID_ERR_UNSET_FIELD` | A required field or timeout is zero, or a field has no valid value. |
| `ADBHID_ERR_UNSUPPORTED` | Not supported by this profile, mode or phone (older than Android 7, or an ABI with no embedded agent). |
| `ADBHID_ERR_PROTOCOL` | The adb server or the agent sent something invalid. |
| `ADBHID_ERR_UNAUTHORIZED` | The phone has not accepted this computer's adb key. |
| `ADBHID_ERR_BUSY` | In use: a report in flight, a staged registration, an open batch. |
| `ADBHID_ERR_NO_DEVICE` | The phone is gone or offline; sticky for the Device until it is closed. |
| `ADBHID_ERR_STALL` | The agent refused a request (an unknown node, a uhid error it reports with its errno in `transport_status`). |
| `ADBHID_ERR_TIMEOUT` | A wait ran out; with `adbhid_node_poll_event` it means there is no event. |
| `ADBHID_ERR_IO` | The adb connection failed. |
| `ADBHID_ERR_OVERFLOW` | A size, count or policy limit was exceeded, or an event queue dropped an event. |
| `ADBHID_CLOSE_PENDING` | A close could not finish within its budget; the handle is still the caller's. |
| `ADBHID_ERR_INTERNAL` | Allocation failure or unexpected internal error. |
| `ADBHID_ERR_NO_UHID` | The agent cannot open `/dev/uhid` (`transport_status` is its errno). |
| `ADBHID_ERR_AGENT_EXEC` | The agent could not be pushed or started on the phone. |
| `ADBHID_ERR_AGENT_VERSION` | The agent speaks another frame version than this library. |
| `ADBHID_ERR_NO_SERVER` | The adb server is not running or not reachable at the given address. |

No C++ exception crosses the C ABI. Allocation failures and unexpected
exceptions are caught at the exported function, returned as
`ADBHID_ERR_INTERNAL`, and partly built objects release their connections and
uhid devices first.

## Logging

`adbhid_context_options.log_level` is `ADBHID_LOG_DISABLED`, `_ERROR`, `_INFO`,
or `_TRACE`. Any level other than disabled requires a non-null `log_sink`
(`ADBHID_ERR_UNSET_FIELD` otherwise). Only cold paths (open, close,
registration, errors) log; submission never does. Records include the device
serial, uhid device and Report IDs, the frame type, length, result and system
error number. Report payload bytes are never logged.

The sink is called synchronously on the thread that produced the record,
including the internal thread. It must return promptly, must not call
back into or destroy the same Context, and must be thread-safe in
internal-thread mode. The library holds no internal lock while calling it.

## Function reference {#function-reference}

One entry per exported function, in the order of `include/adbhid.h`. The summary, Ownership,
Blocking, Threads (the header's "Synchronization") and Returns text of every entry is the header's,
written here by `tools/docs/generate_api_reference.py`; CI fails when this section differs from the
header. Each entry lists only what is particular to the function: the rules every function follows
(results recorded for `adbhid_last_error`, `out_*` pointers set to null first, the close rule, zero
timeouts refused, `ADBHID_ERR_INTERNAL` from any call) are in [Errors](#errors),
[Close and destroy](#close-and-destroy) and [Timeouts](#timeouts). "Context domain" means the call must
not run at the same time as any other call on the same Context, its Devices or Nodes
([Event modes and threading](#event-modes-and-threading)).

### Diagnostics

#### adbhid_last_error

```c
const adbhid_error_detail* adbhid_last_error(void);
```

The details of the calling thread's last result.

**Ownership:** Returns the calling thread's record, valid until that thread's next call.

**Blocking:** None.

**Threads:** The record belongs to the calling thread; do not pass it to another.

**Returns:** Never null. What the event thread reads (an error from the agent, a lost connection) is not recorded here; it comes back from a later call (see "Results" above).

#### adbhid_result_name

```c
const char* adbhid_result_name(adbhid_result result);
```

The name of a result constant.

- `result`: any value.

**Ownership:** Returns a string that lives as long as the process.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** The constant's name, such as "ADBHID_OK" or "ADBHID_ERR_STALL", or "ADBHID_RESULT_UNKNOWN" (with ADBHID_ERR_PARAM recorded) for a value that is not a result.

#### adbhid_version

```c
uint32_t adbhid_version(void);
```

The version of the library that is running.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** (major << 24) | (minor << 16) | patch of the loaded library; ADBHID_OK and the ADBHID_ERR_* codes do not apply.

### Context

#### adbhid_context_create

```c
adbhid_result adbhid_context_create(const adbhid_context_options* options, adbhid_context** out_context);
```

Creates a Context.

- `options`: the options; start from `adbhid_context_options_init`. `server_host` and `server_port` are the adb server's address.
- `out_context`: receives the new Context; set to null first and left null when the call fails.

**Ownership:** Keeps log_sink and log_user until the Context is destroyed; copies server_host.

**Blocking:** In ADBHID_EVENT_INTERNAL_THREAD mode starts the event thread. Connects to nothing.

**Threads:** Any thread; the new Context is a domain of its own.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a null pointer or a wrong struct_size; ADBHID_ERR_UNSET_FIELD for an unknown event mode or log level, a log level without a sink, a missing server_host or a zero server_port; ADBHID_ERR_OVERFLOW for a host name over 255 bytes; ADBHID_ERR_INTERNAL when the event thread or its wake-up socket cannot start.

#### adbhid_context_poll

```c
adbhid_result adbhid_context_poll(adbhid_context* context, uint32_t timeout_ms);
```

Reads from the Devices' connections in ADBHID_EVENT_CALLER_POLL mode.

- `context`: the Context.
- `timeout_ms`: how long to handle events, in milliseconds; zero handles only what is ready.

**Ownership:** Nothing is kept or handed over.

**Blocking:** Waits up to timeout_ms (zero only handles what is ready) for data from any Device, handles every frame that has arrived (events, errors, a closed connection) and returns.

**Threads:** Context domain; ADBHID_EVENT_CALLER_POLL only.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a null Context; ADBHID_ERR_UNSUPPORTED in ADBHID_EVENT_INTERNAL_THREAD mode; an earlier failure the Context kept, such as one of a Device teardown it finished.

#### adbhid_context_destroy

```c
adbhid_result adbhid_context_destroy(adbhid_context* context, uint32_t control_timeout_ms, uint32_t drain_timeout_ms);
```

Closes every Device and frees the Context.

- `context`: the Context.
- `control_timeout_ms`: the deadline of each request the other side answers, in milliseconds; zero is `ADBHID_ERR_UNSET_FIELD`.
- `drain_timeout_ms`: how long the neutral reports may take, in milliseconds (see Blocking); zero is `ADBHID_ERR_UNSET_FIELD`.

**Ownership:** Closes every open Device as adbhid_device_close does, then frees the Context.

**Blocking:** control_timeout_ms for each create or destroy and drain_timeout_ms for each Device's neutral reports, then joins the event thread.

**Threads:** Context domain; not from the log sink.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a null Context; ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_CLOSE_PENDING (the Context is still the caller's); otherwise the first error of the teardown, and the Context is gone.

#### adbhid_context_destroy_blocking

```c
adbhid_result adbhid_context_destroy_blocking(adbhid_context* context, uint32_t control_timeout_ms, uint32_t drain_timeout_ms, uint32_t timeout_ms);
```

Retries adbhid_context_destroy until the Context is gone or the time is up.

- `context`: the Context.
- `control_timeout_ms`: the deadline of each request the other side answers, in milliseconds; zero is `ADBHID_ERR_UNSET_FIELD`.
- `drain_timeout_ms`: how long the neutral reports may take, in milliseconds (see Blocking); zero is `ADBHID_ERR_UNSET_FIELD`.
- `timeout_ms`: the deadline of the whole call, in milliseconds; zero is `ADBHID_ERR_UNSET_FIELD`.

**Ownership:** Nothing is kept or handed over.

**Blocking:** Up to timeout_ms, reading from the connections itself when no thread does.

**Threads:** Context domain; not from the event thread or the log sink.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a null Context; ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_CLOSE_PENDING when timeout_ms passed first (the Context is still the caller's); otherwise as adbhid_context_destroy.

### Discovery

#### adbhid_discover

```c
adbhid_result adbhid_discover(adbhid_context* context, uint32_t timeout_ms, adbhid_discovery** out_discovery);
```

Lists the devices the adb server knows (`host:devices-l`).

- `context`: the Context.
- `control_timeout_ms`: the deadline of each request to the adb server, in milliseconds; zero is `ADBHID_ERR_UNSET_FIELD`.
- `out_discovery`: receives the new snapshot; set to null first and left null when the call fails.

**Ownership:** Returns a snapshot that owns every entry and string in it; free it with adbhid_discovery_destroy.

**Blocking:** One request to the adb server, up to timeout_ms.

**Threads:** Context domain. The snapshot is outside it.

**Returns:** ADBHID_OK, with every device in any state (check state before opening); ADBHID_ERR_PARAM for a null argument; ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_ERR_NO_SERVER when the server cannot be reached; ADBHID_ERR_TIMEOUT; ADBHID_ERR_PROTOCOL for an answer that is not adb's.

#### adbhid_discovery_count

```c
size_t adbhid_discovery_count(const adbhid_discovery* discovery);
```

The number of entries in a snapshot.

- `discovery`: the snapshot.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Any thread, but not during adbhid_discovery_destroy.

**Returns:** The number of entries. Zero is also returned for a null snapshot, with ADBHID_ERR_PARAM recorded; ADBHID_OK is recorded otherwise.

#### adbhid_discovery_get

```c
const adbhid_device_info* adbhid_discovery_get(const adbhid_discovery* discovery, size_t index);
```

One entry of a snapshot.

- `discovery`: the snapshot.
- `index`: the entry, from 0 to `adbhid_discovery_count` minus 1.

**Ownership:** The entry and its strings belong to the snapshot.

**Blocking:** None.

**Threads:** Any thread, but not during adbhid_discovery_destroy.

**Returns:** The entry with ADBHID_OK recorded, or null with ADBHID_ERR_PARAM recorded for a null snapshot or an index out of range.

#### adbhid_discovery_destroy

```c
void adbhid_discovery_destroy(adbhid_discovery* discovery);
```

Frees a snapshot.

- `discovery`: the snapshot.

**Ownership:** Frees the snapshot and every entry it returned.

**Blocking:** None.

**Threads:** Not during any other call on the snapshot.

**Returns:** Nothing. ADBHID_OK is recorded, or ADBHID_ERR_PARAM for null (nothing is done).

### Device

#### adbhid_device_open

```c
adbhid_result adbhid_device_open(adbhid_context* context, const adbhid_device_info* selected, const adbhid_device_options* options, adbhid_device** out_device);
```

Starts the agent on a device and connects to it.

- `context`: the Context.
- `selected`: the device: an entry of `adbhid_discovery_get`, or one the caller filled in (only `serial` is read).
- `options`: the options; start from `adbhid_device_options_init` and set `agent_directory`.
- `out_device`: receives the new Device; set to null first and left null when the call fails.

**Ownership:** Copies selected and options. The Device belongs to the caller and to the Context, which closes it if it is still open when the Context is destroyed.

**Blocking:** Asks the adb server for the device's CPU ABI list, puts the agent for that ABI in agent_directory when a file of that name and size is not there (sync service, mode 0755), runs it through the shell protocol and waits for its first frame; each step up to options->connect_timeout_ms. Nothing is created on the device yet.

**Threads:** Context domain.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a null argument, a wrong struct_size or an invalid value; ADBHID_ERR_UNSET_FIELD for a zero required field; ADBHID_ERR_NO_SERVER; ADBHID_ERR_UNAUTHORIZED; ADBHID_ERR_NO_DEVICE for a serial the server does not list or a device that is offline; ADBHID_ERR_UNSUPPORTED when the device is older than Android 7 (API 24, the shell protocol) or this build has no agent for its ABI; ADBHID_ERR_AGENT_EXEC; ADBHID_ERR_NO_UHID; ADBHID_ERR_AGENT_VERSION; ADBHID_ERR_PROTOCOL; ADBHID_ERR_TIMEOUT.

#### adbhid_device_close

```c
adbhid_result adbhid_device_close(adbhid_device* device, uint32_t control_timeout_ms, uint32_t drain_timeout_ms);
```

Closes a Device with its Nodes.

- `device`: the Device.
- `control_timeout_ms`: the deadline of each request the other side answers, in milliseconds; zero is `ADBHID_ERR_UNSET_FIELD`.
- `drain_timeout_ms`: how long the neutral reports may take, in milliseconds (see Blocking); zero is `ADBHID_ERR_UNSET_FIELD`.

**Ownership:** Closes every Node (as adbhid_node_close does), ends the agent (which removes the uhid devices) and closes the connection. It never returns ADBHID_CLOSE_PENDING.

**Blocking:** drain_timeout_ms for all neutral reports together, control_timeout_ms for each destroy.

**Threads:** Context domain; not from the log sink.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a null Device or one already closed; ADBHID_ERR_UNSET_FIELD for a zero timeout; otherwise the first error of the teardown.

#### adbhid_device_batch_begin

```c
adbhid_result adbhid_device_batch_begin(adbhid_device* device);
```

Starts gathering changes. Until adbhid_device_batch_end, adbhid_node_open and adbhid_node_close check everything they can without I/O and stage the change; a Node opened in the batch, or in a registration the batch changes, refuses reports with ADBHID_ERR_BUSY.

- `device`: the Device.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None; nothing is sent.

**Threads:** Context domain.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for an invalid Device; ADBHID_ERR_BUSY inside a batch.

#### adbhid_device_batch_end

```c
adbhid_result adbhid_device_batch_end(adbhid_device* device, const adbhid_commit_timeouts* timeouts);
```

Applies the staged changes: each changed registration once, in the order of its first change.

- `device`: the Device.
- `timeouts`: the waits of each registration change; both are required.

**Ownership:** Nothing is kept or handed over.

**Blocking:** As adbhid_device_commit.

**Threads:** Context domain.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for an invalid Device, a null timeouts or a wrong struct_size; ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_ERR_BUSY outside a batch; the results of adbhid_device_commit.

#### adbhid_device_commit

```c
adbhid_result adbhid_device_commit(adbhid_device* device, const adbhid_commit_timeouts* timeouts);
```

Creates again every uhid device whose registration differs from what the phone has, as after a failed open, close or batch. Inside a batch it applies the batch and ends it.

- `device`: the Device.
- `timeouts`: the waits of each registration change; both are required.

**Ownership:** Nothing is kept or handed over.

**Blocking:** For each such registration: its Nodes' neutral reports within drain_timeout_ms, a destroy of the old uhid device and a create of the new one, each waiting up to control_timeout_ms. A step that fails does not stop the next registration.

**Threads:** Context domain; not from the log sink.

**Returns:** ADBHID_OK, also when nothing differs; ADBHID_ERR_PARAM for an invalid Device, a null timeouts or a wrong struct_size; ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_ERR_TIMEOUT; otherwise the first transport error.

#### adbhid_device_latched_error

```c
adbhid_result adbhid_device_latched_error(adbhid_device* device);
```

Reads the error a report or an event left on the Device.

- `device`: the Device.

**Ownership:** Clears the error it returns, except ADBHID_ERR_NO_DEVICE, which stays. A Device lost to another error (e.g. ADBHID_ERR_PROTOCOL) returns that one first, then NO_DEVICE.

**Blocking:** None.

**Threads:** Context domain. The event thread may record an error at the same time.

**Returns:** ADBHID_OK when no error is waiting; ADBHID_ERR_PARAM for an invalid Device; otherwise the error a write, an agent report or the connection left on the Device or its Context.

### Spec

#### adbhid_spec_create_keyboard

```c
adbhid_result adbhid_spec_create_keyboard(const adbhid_keyboard_options* options, adbhid_spec** out_spec);
```

Makes a keyboard Spec.

- `options`: the options; start from `adbhid_keyboard_options_init`.
- `out_spec`: receives the new Spec; set to null first and left null when the call fails.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW; ADBHID_ERR_PARAM also for a range that includes 0x00 to 0x03 or the modifiers.

#### adbhid_spec_create_mouse

```c
adbhid_result adbhid_spec_create_mouse(const adbhid_mouse_options* options, adbhid_spec** out_spec);
```

Makes a mouse Spec.

- `options`: the options; start from `adbhid_mouse_options_init`.
- `out_spec`: receives the new Spec; set to null first and left null when the call fails.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW.

#### adbhid_spec_create_toggle

```c
adbhid_result adbhid_spec_create_toggle(const adbhid_toggle_options* options, adbhid_spec** out_spec);
```

Makes a Spec of one-bit controls on a HUT page.

- `options`: the options; start from `adbhid_toggle_options_init`.
- `out_spec`: receives the new Spec; set to null first and left null when the call fails.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW; ADBHID_ERR_UNSUPPORTED for a semantic that press and release cannot express, or a Camera Control Usage that is not ADBHID_USAGE_ONE_SHOT.

#### adbhid_spec_create_gamepad

```c
adbhid_result adbhid_spec_create_gamepad(const adbhid_gamepad_options* options, adbhid_spec** out_spec);
```

Makes a gamepad Spec.

- `options`: the options; start from `adbhid_gamepad_options_init`.
- `out_spec`: receives the new Spec; set to null first and left null when the call fails.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW.

#### adbhid_spec_create_touchscreen

```c
adbhid_result adbhid_spec_create_touchscreen(const adbhid_touchscreen_options* options, adbhid_spec** out_spec);
```

Makes a touchscreen Spec.

- `options`: the options; start from `adbhid_touchscreen_options_init`.
- `out_spec`: receives the new Spec; set to null first and left null when the call fails.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW.

#### adbhid_spec_create_touchpad

```c
adbhid_result adbhid_spec_create_touchpad(const adbhid_touchpad_options* options, adbhid_spec** out_spec);
```

Makes a touchpad Spec.

- `options`: the options; start from `adbhid_touchpad_options_init`.
- `out_spec`: receives the new Spec; set to null first and left null when the call fails.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW.

#### adbhid_spec_create_pen

```c
adbhid_result adbhid_spec_create_pen(const adbhid_pen_options* options, adbhid_spec** out_spec);
```

Makes a pen Spec.

- `options`: the options; start from `adbhid_pen_options_init`.
- `out_spec`: receives the new Spec; set to null first and left null when the call fails.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW.

#### adbhid_spec_create_digitizer

```c
adbhid_result adbhid_spec_create_digitizer(const adbhid_digitizer_options* options, adbhid_spec** out_spec);
```

Makes a digitizer Spec.

- `options`: the options; start from `adbhid_digitizer_options_init`.
- `out_spec`: receives the new Spec; set to null first and left null when the call fails.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW.

#### adbhid_spec_create_raw

```c
adbhid_result adbhid_spec_create_raw(const adbhid_raw_options* options, adbhid_spec** out_spec);
```

Makes a Spec from the caller's own HID report descriptor.

- `options`: the options; start from `adbhid_raw_options_init`.
- `out_spec`: receives the new Spec; set to null first and left null when the call fails.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every factory, ADBHID_OK through ADBHID_ERR_OVERFLOW; ADBHID_ERR_PARAM also for a descriptor with an item that runs past its end, a Report ID the table cannot name, or one that does not match the report table; ADBHID_ERR_UNSUPPORTED without the acknowledgement, or when the descriptor has Output or Feature items and requires_output or requires_feature_response is not set. Nothing else about the descriptor is judged.

#### adbhid_spec_retain

```c
void adbhid_spec_retain(adbhid_spec* spec);
```

Adds a reference to a Spec.

- `spec`: the Spec.

**Ownership:** Adds a reference for the caller, who must already hold one.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** Nothing. ADBHID_OK is recorded; ADBHID_ERR_PARAM for null, or ADBHID_ERR_OVERFLOW when the count is full (no reference is added).

#### adbhid_spec_release

```c
void adbhid_spec_release(adbhid_spec* spec);
```

Gives up a reference to a Spec.

- `spec`: the Spec.

**Ownership:** Gives up one of the caller's references; the last one frees the Spec. A Node keeps its own reference until it closes.

**Blocking:** None.

**Threads:** Any thread, as long as the last release does not race any other use.

**Returns:** Nothing. ADBHID_OK is recorded, or ADBHID_ERR_PARAM for null (nothing is done).

#### adbhid_spec_descriptor

```c
adbhid_result adbhid_spec_descriptor(const adbhid_spec* spec, const uint8_t** bytes, size_t* length);
```

The report descriptor of a Spec.

- `spec`: the Spec.
- `bytes`: receives a pointer to the descriptor, which belongs to the Spec.
- `length`: receives its length in bytes.

**Ownership:** The bytes belong to the Spec.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a null pointer.

#### adbhid_spec_manifest

```c
adbhid_result adbhid_spec_manifest(const adbhid_spec* spec, adbhid_capability_manifest* manifest);
```

What a Spec sends.

- `spec`: the Spec.
- `manifest`: the caller's manifest, with `struct_size` set (`adbhid_capability_manifest_init`) and `reserved` zero.

**Ownership:** Fills the caller's manifest; manifest->reports belongs to the Spec.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a null pointer, a wrong struct_size or a nonzero reserved.

### Node

#### adbhid_node_open

```c
adbhid_result adbhid_node_open(adbhid_device* device, adbhid_spec* spec, const adbhid_node_placement* placement, const adbhid_commit_timeouts* timeouts, adbhid_node** out_node);
```

Opens a Node of spec at placement.

- `device`: the Device.
- `spec`: the Spec.
- `placement`: where the Node goes: a nonzero `registration` number, the `identity` of its uhid device and optional control rules; start from `adbhid_node_placement_init`.
- `timeouts`: the waits of the registration change; both are required; start from `adbhid_commit_timeouts_init`.
- `out_node`: receives the new Node; set to null first and left null when the call fails.

**Ownership:** Copies placement; retains spec until the Node closes.

**Blocking:** A registration with no other Node: the control rules, then a create of the uhid device, each waiting up to control_timeout_ms. One that has Nodes already: their neutral reports within drain_timeout_ms, a destroy of its uhid device, then a create of the joined descriptor under a new device number. Inside a batch nothing is sent and the Node is only staged. Android's input system sees the device when the kernel creates it, which is before this call returns (docs/API.md).

**Threads:** Context domain; not from the log sink.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a null argument, a wrong struct_size, a closing Device, an identity that differs from the registration's, or Nodes sharing a registration against the rules of adbhid_node_placement; ADBHID_ERR_UNSET_FIELD for a zero registration, bus or timeout, a missing name, or a nonzero reserved; ADBHID_ERR_UNSUPPORTED for a Spec that cannot be followed by another in a registration (docs/API.md "Shared registrations"); ADBHID_ERR_OVERFLOW when the Spec, the joined descriptor, a name, or the control rules exceed a limit, or no device or Node number is left; ADBHID_ERR_TIMEOUT when the agent did not answer or a report of another Node of the registration was still being written at the drain deadline; ADBHID_ERR_STALL when the agent refused (transport_status is its errno; EINVAL is a descriptor the kernel rejected); ADBHID_ERR_NO_DEVICE once the device is gone. On any error there is no Node, and the registration is put back as it was.

#### adbhid_node_close

```c
adbhid_result adbhid_node_close(adbhid_node* node, const adbhid_commit_timeouts* timeouts);
```

Closes a Node.

- `node`: the Node.
- `timeouts`: the waits of the registration change; both are required.

**Ownership:** Follows the "Closing" rule.

**Blocking:** Finishes a touch frame that has started and sends the neutral report (keys and buttons up, contacts lifted, axes at rest) within drain_timeout_ms. Then the last Node of a registration destroys its uhid device; with other Nodes left, their neutral reports, the destroy, and a create of the remaining descriptors joined under a new device number. Inside a batch the removal is only staged. A failed step does not stop the next one.

**Threads:** Context domain; not from the log sink.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a null or closed Node, a closing Device or a wrong struct_size; ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_CLOSE_PENDING; otherwise the first error on the way out, such as a report that failed earlier or a refused destroy. Every result but the first three consumed the Node; after an error the phone may still see it until adbhid_device_commit succeeds.

#### adbhid_node_id

```c
uint16_t adbhid_node_id(const adbhid_node* node);
```

The library's number for a Node: from 1, unique on its Device, never reused while the Device is open. It is not the number of its uhid device, which adbhid_error_detail.hid_id reports.

- `node`: the Node.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** The number (nonzero) with ADBHID_OK recorded, or 0 with ADBHID_ERR_PARAM recorded for a null or closed Node.

#### adbhid_node_poll_event

```c
adbhid_result adbhid_node_poll_event(adbhid_node* node, adbhid_event* event, uint8_t* buffer, size_t capacity);
```

Takes the oldest waiting event of the Node's uhid device, on a Device opened without an event sink. Nodes of one registration share the uhid device and so its queue.

- `node`: the Node.
- `event`: receives the event; `struct_size` must be set to `sizeof(adbhid_event)`.
- `buffer`: receives the data of the event.
- `capacity`: the size of `buffer` in bytes.

**Ownership:** Copies the event's data to buffer; event->data then points at buffer (null when event->length is 0). event->struct_size must be set.

**Blocking:** None. In ADBHID_EVENT_CALLER_POLL mode events arrive during adbhid_context_poll.

**Threads:** Context domain.

**Returns:** ADBHID_OK with the event in *event; ADBHID_ERR_TIMEOUT when no event is waiting; ADBHID_ERR_PARAM for a null argument or an invalid Node; ADBHID_ERR_UNSUPPORTED on a Device with an event sink; ADBHID_ERR_OVERFLOW when capacity is too small, with the event left queued and event->length set to the size needed. The queue holds 64 events; older ones are dropped, and the call after a drop returns ADBHID_ERR_OVERFLOW once with event->length 0.

#### adbhid_node_set_rule_data

```c
adbhid_result adbhid_node_set_rule_data(adbhid_node* node, size_t rule_index, const uint8_t* data, size_t length, uint32_t control_timeout_ms);
```

Changes the data of ANSWER rule number rule_index of the Node's rules (the order of its placement), to at most 4096 bytes. The agent answers from what it holds, without a round trip, and the registration the Node belongs to is rebuilt with the new data. It may be called at any time while the Node is open.

- `node`: the Node.
- `rule_index`: the number of one of the Node's ANSWER rules, in the order of its placement.
- `data`: the answer; it starts with the Report ID when the descriptor has them. May be null when `length` is 0.
- `length`: the size of `data`, at most 4096.
- `control_timeout_ms`: how long to wait for the agent's reply (required, nonzero).

**Ownership:** Copies data. It starts with the Report ID when the descriptor has them; length may be zero.

**Blocking:** Up to control_timeout_ms for the agent's reply.

**Threads:** Context domain.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a null or closed Node, a rule_index that is not a rule of the Node, a rule that is not an ANSWER rule, or null data with a nonzero length; ADBHID_ERR_UNSET_FIELD for a zero control_timeout_ms; ADBHID_ERR_OVERFLOW for a length above 4096; ADBHID_ERR_BUSY when the Node's registration is not on the phone; ADBHID_ERR_STALL when the agent refuses it; ADBHID_ERR_TIMEOUT, ADBHID_ERR_NO_DEVICE or ADBHID_ERR_IO as for any call that waits for the agent.

#### adbhid_device_control_reply

```c
adbhid_result adbhid_device_control_reply(adbhid_device* device, uint32_t token, adbhid_control_action action, const uint8_t* data, size_t length, uint32_t send_timeout_ms);
```

Answers the request an ASK rule holds, the one whose event carried token (control_token), with action: ADBHID_CONTROL_ACTION_ANSWER (data is the report of a GET_REPORT, starting with the Report ID when the descriptor has them; empty for a SET_REPORT, which it accepts), _STALL or _DROP (data empty). A reply to a request that is no longer held (the timeout passed, it was answered, or its uhid device is gone) is dropped without an error.

- `device`: the Device whose event carried the held request.
- `token`: the `control_token` of that event.
- `action`: an `adbhid_control_action`.
- `data`: the report, for `ADBHID_CONTROL_ACTION_ANSWER` to a GET_REPORT; otherwise null.
- `length`: the size of `data`, at most 4096.
- `send_timeout_ms`: how long writing the frame may wait (required, nonzero).

**Ownership:** Copies data.

**Blocking:** Writes one frame, for up to send_timeout_ms; it does not wait for the agent.

**Threads:** Context domain, and also from the event sink, which is the way to answer in time.

**Returns:** ADBHID_OK once the frame is written, or dropped as above; ADBHID_ERR_PARAM for a null Device, a token no event can carry, an unknown action, or data with an action other than ANSWER; ADBHID_ERR_UNSET_FIELD for a zero send_timeout_ms; ADBHID_ERR_OVERFLOW for a length above 4096; a transport error.

#### adbhid_node_manifest

```c
adbhid_result adbhid_node_manifest(const adbhid_node* node, adbhid_capability_manifest* manifest);
```

What a Node sends.

- `node`: the Node.
- `manifest`: the caller's manifest, with `struct_size` set (`adbhid_capability_manifest_init`) and `reserved` zero.

**Ownership:** As adbhid_spec_manifest; manifest->reports is valid while the Node is open.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a null pointer, a wrong struct_size or a nonzero reserved.

#### adbhid_node_submit

```c
adbhid_result adbhid_node_submit(adbhid_node* node, uint32_t send_timeout_ms);
```

Queues the Node's current state as a report.

- `node`: the Node.
- `send_timeout_ms`: how long writing the report may wait for room in the connection, in milliseconds; zero is `ADBHID_ERR_UNSET_FIELD`.

**Ownership:** The report is built in the library's own send buffer.

**Blocking:** Writes one report of the Node's current state, if it changed, to the adb connection and returns. It does not wait for the device. send_timeout_ms is how long the write may wait for room in the connection; a failure on the device comes back from a later call.

**Threads:** Context domain.

**Returns:** ADBHID_OK, also when there was nothing to send; ADBHID_ERR_PARAM for an invalid Node; ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_ERR_UNSUPPORTED for a Raw Node (use adbhid_raw_submit); ADBHID_ERR_BUSY when the Node's registration is staged; ADBHID_ERR_TIMEOUT when the connection stayed full; a transport error of this or an earlier report.

#### adbhid_node_submit_blocking

```c
adbhid_result adbhid_node_submit_blocking(adbhid_node* node, uint32_t timeout_ms);
```

Sends reports until the Node's state has been delivered.

- `node`: the Node.
- `timeout_ms`: the deadline of the whole call, in milliseconds; zero is `ADBHID_ERR_UNSET_FIELD`.

**Ownership:** As adbhid_node_submit.

**Blocking:** Sends reports until the Node's state has been delivered, a mouse's pending movement included, or timeout_ms has passed. Each report's deadline is what is left of timeout_ms. In ADBHID_EVENT_CALLER_POLL mode this call also reads from the connections.

**Threads:** Context domain.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for an invalid Node; ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_ERR_BUSY when the Node's registration is staged; ADBHID_ERR_TIMEOUT when timeout_ms passed first; a transport error of a report.

### Input

#### adbhid_keyboard_key

```c
adbhid_result adbhid_keyboard_key(adbhid_node* node, uint16_t usage, uint32_t down);
```

Presses (down 1) or releases (down 0) one Keyboard page Usage, a modifier or a key of the Spec's range. Closing the Node releases every key still down.

- `node`: the Node.
- `usage`: a Keyboard page Usage: a modifier (0xE0 to 0xE7) or one of the Spec's range.
- `down`: 1 presses, 0 releases.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE.

#### adbhid_mouse_move

```c
adbhid_result adbhid_mouse_move(adbhid_node* node, int32_t dx, int32_t dy);
```

Adds to the pending X and Y movement. A report carries as much as the fields hold and keeps the rest for the next one.

- `node`: the Node.
- `dx`: X movement added to the pending total.
- `dy`: Y movement added to the pending total.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE; ADBHID_ERR_OVERFLOW when the 64-bit pending total overflows.

#### adbhid_mouse_scroll

```c
adbhid_result adbhid_mouse_scroll(adbhid_node* node, int32_t wheel, int32_t pan);
```

Adds to the pending wheel and pan movement, as adbhid_mouse_move does.

- `node`: the Node.
- `wheel`: wheel movement added to the pending total.
- `pan`: pan movement added to the pending total.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE; ADBHID_ERR_UNSUPPORTED for a nonzero value on a field the Spec lacks; ADBHID_ERR_OVERFLOW when the 64-bit pending total overflows.

#### adbhid_mouse_button

```c
adbhid_result adbhid_mouse_button(adbhid_node* node, uint32_t button, uint32_t down);
```

Presses (down 1) or releases (down 0) button 1 to button_count.

- `node`: the Node.
- `button`: the button, from 1 to the Spec's `button_count`.
- `down`: 1 presses, 0 releases.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE.

#### adbhid_toggle_usage

```c
adbhid_result adbhid_toggle_usage(adbhid_node* node, uint16_t usage, uint32_t down);
```

Presses (down 1) or releases (down 0) one Usage of the Spec's allow-list; any number may be pressed at once. Closing the Node releases every Usage still down.

- `node`: the Node.
- `usage`: a Usage of the Spec's allow-list.
- `down`: 1 presses, 0 releases.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE.

#### adbhid_gamepad_button

```c
adbhid_result adbhid_gamepad_button(adbhid_node* node, uint32_t button, uint32_t down);
```

Presses (down 1) or releases (down 0) button 1 to button_count.

- `node`: the Node.
- `button`: the button, from 1 to the Spec's `button_count`.
- `down`: 1 presses, 0 releases.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE.

#### adbhid_gamepad_axis

```c
adbhid_result adbhid_gamepad_axis(adbhid_node* node, size_t axis_index, int32_t value);
```

Sets axes[axis_index] of the Spec to value, which must be in its logical range.

- `node`: the Node.
- `axis_index`: the index of the axis in the Spec's `axes`.
- `value`: the value, in that axis's logical range.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE.

#### adbhid_gamepad_dpad

```c
adbhid_result adbhid_gamepad_dpad(adbhid_node* node, uint32_t up, uint32_t down, uint32_t right, uint32_t left);
```

Sets the D-pad from four 0/1 directions. With a Hat, up and down (or left and right) together are refused and no direction sends the Null state; with four buttons the bits go out as given.

- `node`: the Node.
- `up`: 0 or 1.
- `down`: 0 or 1.
- `right`: 0 or 1.
- `left`: 0 or 1.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE; ADBHID_ERR_PARAM also when the Spec has no D-pad.

#### adbhid_touchscreen_contact

```c
adbhid_result adbhid_touchscreen_contact(adbhid_node* node, uint32_t contact_id, uint32_t down, int32_t x, int32_t y, const adbhid_touchscreen_extra* extra);
```

down 1 places contact_id in a free slot, or moves it if it is already down; down 0 lifts it at x, y. A lifted contact_id can be placed again once its lift has been sent. While a frame split over several reports is being sent, every call is refused with ADBHID_ERR_BUSY.

- `node`: the Node.
- `contact_id`: the contact's ID.
- `down`: 1 places or moves the contact, 0 lifts it.
- `x`: X of the contact.
- `y`: Y of the contact.
- `extra`: the optional values of the contact, or null.

**Ownership:** Copies extra, which may be null (every optional field 0).

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE; ADBHID_ERR_PARAM also for lifting a contact_id that is not down; ADBHID_ERR_BUSY also for placing one whose lift is unsent; ADBHID_ERR_OVERFLOW when every slot is taken.

#### adbhid_touchpad_contact

```c
adbhid_result adbhid_touchpad_contact(adbhid_node* node, uint32_t contact_id, uint32_t down, int32_t x, int32_t y, const adbhid_touchpad_extra* extra);
```

As adbhid_touchscreen_contact, for a Touchpad Node.

- `node`: the Node.
- `contact_id`: the contact's ID.
- `down`: 1 places or moves the contact, 0 lifts it.
- `x`: X of the contact.
- `y`: Y of the contact.
- `extra`: the optional values of the contact, or null.

**Ownership:** Copies extra, which may be null.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As adbhid_touchscreen_contact, ADBHID_OK through ADBHID_ERR_OVERFLOW.

#### adbhid_touchpad_button

```c
adbhid_result adbhid_touchpad_button(adbhid_node* node, uint32_t button, uint32_t down);
```

Presses (down 1) or releases (down 0) click button 1 to button_count.

- `node`: the Node.
- `button`: the button, from 1 to the Spec's `button_count`.
- `down`: 1 presses, 0 releases.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE.

#### adbhid_pen_update

```c
adbhid_result adbhid_pen_update(adbhid_node* node, const adbhid_pen_sample* sample);
```

Sets the whole pen state. in_range 0 takes the pen away: In Range, Tip, pressure, Invert and the barrel bits go out as 0 with the sample's own X, Y, tilt and twist, so repeat the last position to leave the pointer where it was. Switching between tip and eraser while in range first sends an out-of-range report.

- `node`: the Node.
- `sample`: the whole tool state.

**Ownership:** Copies sample.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE.

#### adbhid_digitizer_update

```c
adbhid_result adbhid_digitizer_update(adbhid_node* node, const adbhid_digitizer_sample* sample);
```

As adbhid_pen_update, for a Digitizer Node.

- `node`: the Node.
- `sample`: the whole tool state.

**Ownership:** Copies sample.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE.

#### adbhid_battery_update

```c
adbhid_result adbhid_battery_update(adbhid_node* node, int32_t strength);
```

Sets the battery level of a Node whose Spec has enable_battery. It goes out with the next adbhid_node_submit that has no input report to send, and only when it changed. A level not yet sent is dropped on close.

- `node`: the Node.
- `strength`: the level, in the logical range of the Spec's `battery.strength`.

**Ownership:** Nothing is kept or handed over.

**Blocking:** None.

**Threads:** Context domain.

**Returns:** As every input call, ADBHID_OK through ADBHID_ERR_NO_DEVICE; ADBHID_ERR_PARAM also for a Node without a battery report.

#### adbhid_raw_submit

```c
adbhid_result adbhid_raw_submit(adbhid_node* node, const uint8_t* report, size_t length, uint32_t send_timeout_ms);
```

Sends one report of a Raw Spec's Node.

- `node`: the Node.
- `report`: the report as it goes on the wire, with its Report ID byte when it has one.
- `length`: its length in bytes.
- `send_timeout_ms`: how long writing the report may wait for room in the connection, in milliseconds; zero is `ADBHID_ERR_UNSET_FIELD`.

**Ownership:** Copies report.

**Blocking:** Writes the report to the adb connection and returns. It does not wait for the device. send_timeout_ms is how long the write may wait for room in the connection.

**Threads:** Context domain.

**Returns:** ADBHID_OK; ADBHID_ERR_PARAM for a Node that is not Raw, a null report, a Report ID or length the Spec does not accept, or nonzero padding bits; ADBHID_ERR_UNSET_FIELD for a zero timeout; ADBHID_ERR_BUSY when the Node's registration is staged; ADBHID_ERR_TIMEOUT when the connection stayed full; a transport error of this or an earlier report.
