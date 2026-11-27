# Internals

How the implementation behind `include/adbhid.h` works: which object owns
what, which lock guards what, and what runs on each path. It is for people
changing the library. The public model is in [ARCHITECTURE.md](ARCHITECTURE.md),
the wire protocol in [PROTOCOL.md](PROTOCOL.md), and every limit in
[LIMITS.md](LIMITS.md); this page does not repeat them.

## Handles

| Handle | Definition | Holds |
| --- | --- | --- |
| `adbhid_context` | `src/api/internal.hpp` | The `Runtime` (adb server address, wake-up socket, list of Devices), the event thread, `devices`, `graveyard`, and the deferred error latch. |
| `adbhid_device` | `src/api/internal.hpp` | A `transport::Device` (the shell stream to the agent, output queues), its policy values, `nodes`, the `registrations` (each its members, the uhid device number applied and one owed after a failed `DESTROY`), the batch flag, and the next Node number. |
| `adbhid_node` | `src/api/internal.hpp` | A retained Spec, the `NodeState` variant, its Node number, its registration and a copy of the registration's applied uhid number (0 while none), and the completion fields of the last write. |
| `adbhid_spec` | `src/api/internal.hpp` | An atomic reference count, the descriptor bytes, the `ReportLayout`, the `DescriptorRequirements`, and the copied options. |

A `net::Socket` (`src/transport/net.cpp`) is the only owner of a socket
descriptor; it wraps POSIX sockets and Winsock behind one interface and does every
wait with `poll(2)` or `WSAPoll` against a deadline. `wire::` (`src/transport/adb_wire.cpp`)
is pure code: smart-socket requests, `devices-l` parsing, shell packet headers and
a `ShellDecoder`, and the sync packets. No socket type appears above
`src/transport/transport.hpp`.

## Locks

| Lock | Guards | Notes |
| --- | --- | --- |
| `adbhid_context::mutex` | `devices`, `graveyard`, `deferred_error`, `event_thread_error` | Taken through `active_state_mutex`, which is null in caller-poll mode, so `ModeMutexGuard` (`src/api/internal.hpp`) locks nothing there. |
| `Runtime::devices_mutex_` | The list of open transport Devices | `Runtime::poll` holds it while it dispatches, so a Device cannot be removed in the middle of a dispatch. Open and close paths only otherwise. |
| `Device::write_mutex_` | Each write to the connection | A control reply from the event sink may come from the reader thread while the caller sends. |
| `Device::mutex_` | What the reader and the caller share: `present_`, the latched error, `status_`, the event queues, the uhid device table, the HELLO fields, the exit state | `condition_` is notified when any of them changes. The report being built (`scratch_`) is the caller's alone. The event sink runs with this mutex released. |

Order: the Context mutex is taken before `devices_mutex_`, that before a Device's
`write_mutex_`, and that before its `mutex_`. Nothing takes them the other way round.

Profile calls need no lock: a mutator returns `ADBHID_ERR_BUSY` while
`transfer_inflight` is set (`usable` in `src/profiles/state_support.hpp`), and the
write completes before the submit call returns, so the reader thread never
touches Node state.

## Event thread

Internal-thread mode starts one thread in `adbhid_context_create`
(`src/api/c_api_context.cpp`). Its loop is `Runtime::poll` with
`kInternalEventPollTimeoutMs` (60 000 ms) followed by `reap_graveyard`. A
failed poll latches a Context error and waits 10 ms on `graveyard_cv` before
the next poll.

`Runtime::poll` (`src/transport/transport.cpp`) waits with `net::wait_readable`
on the wake-up socket and every Device's socket, then calls `Device::pump(0)` for each
that is readable. `pump` reads what is ready into `ShellDecoder`, which yields packets:
standard output bytes are appended to the frame buffer and split into frames
(`handle_frame_locked`), standard error is kept as text for diagnostics, and the exit
packet marks the agent as exited. End of file or a read error calls `lose_locked`, which
sets the sticky `ADBHID_ERR_NO_DEVICE`. A frame is handled as follows: `HELLO` stores its
fields; `STATUS` fills `status_` for the call in `wait_status`; `OUTPUT` is pushed on the
Node's queue of 64, and when it is full the oldest event goes and `dropped` is set (the next
`take_output` returns `ADBHID_ERR_OVERFLOW` once); `ERROR` is latched.

Stopping sets `stop_event_thread`, then writes the wake-up socket
(`Runtime::interrupt_event_handler`), then joins the thread (`request_event_thread_stop`
and `adbhid_context_destroy` in `src/api/c_api_context.cpp`). The 60-second timeout only
bounds a missed wake-up.

The log sink can run on the event thread. Exceptions from it are swallowed.

In caller-poll mode the same `pump` runs inside `adbhid_context_poll`, and
`wait_status` and `Device::close` call it themselves while they wait, 10 ms at a time.

## Send path

Per report:

1. A profile call changes `NodeState` and marks the Node dirty. Press and
   release of one control cannot share a report: the second edge returns
   `ADBHID_ERR_BUSY` until a report carrying the first has been written.
2. Every entry point in `src/api/c_api_*.cpp` runs
   `preflight_context`, which reads the `event_thread_failed` atomic and then
   checks the deferred error latch under the Context mutex
   (`src/api/context_ops.cpp`).
3. `Device::acquire` (`src/transport/transport.cpp`) checks that the uhid device
   exists (`node_index`), notes the Node's completion callback, and returns a pointer into
   `scratch_` where the report goes: `scratch_` has room in front for the 5-byte shell
   header and the 4-byte frame header, so the report is serialized in place and never copied.
4. `serialize_node` (`src/profiles/state.cpp`) writes the report into that buffer.
   With `validate_reports` it is decoded again by `validate_serialized_report`.
5. `Device::submit` writes the frame header and the shell header and calls
   `Socket::send_all` once with `send_timeout_ms`, then calls the completion
   (`transfer_complete` in `src/profiles/state.cpp`), which publishes the result and clears
   `transfer_inflight`. Nothing written (a full socket past the deadline) is a refusal,
   reported with a negative native status, and the state stays pending. Part of a packet written
   loses the connection: the stream cannot be used again, and the report counts as accepted
   with an unknown outcome, so a mouse report consumes the motion it carried and motion is
   never sent twice.

`adbhid_node_submit_blocking` repeats submit until no dirty report remains, within its
timeout (`poll_until_idle`, `src/api/node_ops.cpp`); in caller-poll mode it also runs
`Runtime::poll` without waiting after each report so the phone's frames keep being read.

## Registration and the agent

`Device::open` (`src/transport/transport.cpp`) connects to the server, sends `host:transport:<serial>`,
reads `ro.product.cpu.abilist` over a `shell,v2:` stream, picks the first ABI of
`agent_images()` it has, checks the file with sync `STAT` and pushes it with `SEND` when missing, then
opens `shell,v2:` for the agent and pumps until the `HELLO` frame arrives or the agent exits
(`ADBHID_ERR_AGENT_EXEC`, with the exit code as the native status). The `HELLO` version
and `uhid_errno` are checked before the Device is returned.

`allocate_hid_id` (`src/api/context_ops.cpp`) takes the next number of the Device. They start at 1
and are never reused while the Device lives. The transport maps a number to one of the
agent's 64 node slots (`node_hid_`); a free slot is the lowest unused index, and none free is
`ADBHID_ERR_OVERFLOW`.

`Device::register_hid` sends the `RULE` frames and then the `CREATE` frame, then waits
in `wait_status` for the `STATUS` with the same node, for at most `control_timeout_ms`. A
nonzero errno in it is `ADBHID_ERR_STALL` with the errno as native status. If the wait times
out, a best-effort `DESTROY` follows, since the device may have been created. The Node is published
only after success.

## Agent

`agent/main.c` is a single-threaded `poll(2)` loop over standard input, one `/dev/uhid`
descriptor for each node, and nothing else. It reads frames from standard input
into a buffer, handles each (`CREATE` opens `/dev/uhid` and writes `UHID_CREATE2`; `INPUT` writes
`UHID_INPUT2`; `DESTROY` writes `UHID_DESTROY` and closes), and turns every event it reads from a uhid
descriptor into an `OUTPUT` frame, except `UHID_GET_REPORT` and `UHID_SET_REPORT`, which the first
matching rule of that node's `RULE` table decides: it answers from the rule's bytes, accepts, refuses, or
holds the request under a token until a `REPLY` frame comes or the rule's timeout passes (the next `poll(2)`
timeout is the nearest deadline). A request no rule matches is refused, so the system's request does not
time out. Standard input at end of file, or `SIGPIPE` on standard output,
ends the loop; the exit path destroys every device. `tests/agent/test_agent.py` runs the
real agent compiled for the host (`adbhid_agent_host`) against a Python stand-in for `/dev/uhid`.

## Descriptor generation

`build_generated_spec` (`src/profiles/spec_support.hpp`) runs the same emit function
twice: once counting into null storage, once writing into a buffer of exactly
that size. The count is capped at 65535 bytes, the 16-bit descriptor length of the CREATE frame
(`kAoaDescriptorWireMaximum`).

- `ItemWriter` (`src/hid/item_writer.cpp`) writes short items of 0, 1, 2, or
  4 data bytes. Minimum items are signed. A Maximum is unsigned when both
  extents are non-negative.
- `DescriptorBuilder::variable` (`src/hid/descriptor_builder.cpp`) adds one
  field and its `FieldLayout` entry (semantic, bit offset, width, range). It
  first pads to the next byte boundary when the field would otherwise touch a
  fifth byte.
- `pad_report` (`src/profiles/spec_support.hpp`) pads to a byte boundary at the fixed
  points listed in [LIMITS.md](LIMITS.md).
- `validate_generated` (`src/hid/validator.cpp`) parses the result again and
  checks it against the layout.
- `DescriptorRequirements` records what the descriptor needs of the target
  parser (usages, fields per report, report bits). `adbhid_node_open` compares
  it with the Device's `linux_hid` (`adbhid_linux_hid_policy`) values; for a
  registration of several Nodes it compares the joined descriptor, whose
  requirements are the largest of the members and whose size is their sum
  (`join_descriptors`, `src/profiles/hid_layer.cpp`).

`store_bits` (`src/profiles/state_support.hpp`) writes a value little-endian at its
layout offset; values outside the logical range are rejected, except the null
value of a Null State field.

## State machines

- Every profile keeps transition marks for edges not yet reported. A report
  completion consumes them.
- Mouse deltas are 64-bit pending totals. A report carries what fits the
  field range; the rest stays pending.
- Touch state is a fixed array of 16 contacts with phases none, down, and up.
  A contact that was lifted still occupies its slot until the report carrying
  the lift completes, so placing one more than `maximum_contacts` returns
  `ADBHID_ERR_OVERFLOW`.
- With multi-packet frames the Node stays busy until the last packet of the
  frame has completed.
- A pen that changes tool while in range first sends one out-of-range report.
- The toggle profile keeps one pressed bit and one edge flag per allowed Usage.

## Errors

- Two thread-local records exist: the transport's (`record_error`) and the
  API's (`set_error`). `finish_transport_result` merges them into what
  `adbhid_last_error` returns.
- An asynchronous failure on the phone reaches the caller three ways: the Node's
  `completion_*` atomics (reported by the next submit or close), the Device
  latch (`adbhid_device_latched_error`), and the Context `deferred_error`.
- The Context latch keeps the first error only.
- An event-thread termination is stored separately in `event_thread_error`
  and is returned by every later call.
- `DeferredError` holds only string literals, so it never allocates and can
  outlive the Device it came from.

## Close and the graveyard

`device_close_impl` (`src/api/node_ops.cpp`) marks the Device closing, closes every Node (neutral
report, `DESTROY`) inside one `drain_timeout_ms` budget (an argument of `adbhid_device_close`),
then `Device::close` sends the shell protocol's "close standard input" packet and waits for the
agent to exit, which ends the connection.

- A Device whose agent has exited, or whose connection is gone, is destroyed at once.
- Otherwise (the agent did not exit within the budget) the whole graph moves to `graveyard`
  (`park_in_graveyard` in `src/api/context_ops.cpp`) and `adbhid_device_close` still consumes
  the handle; errors of the rest of the teardown come back from `adbhid_context_poll` or
  `adbhid_context_destroy`. The event thread reaps it after a poll returns; in caller-poll mode
  `adbhid_context_poll` and context destroy do. Dropping the socket always ends the agent, since
  it sees end of file, so the graveyard is only waiting for a clean exit.
- `adbhid_device_open` reserves room in both `devices` and `graveyard`, so the hand-over cannot allocate.

## Design decisions

The API-level decisions are in
[ARCHITECTURE.md](ARCHITECTURE.md#design-decisions); these are the
implementation's, in the same format. The first four were made in libaoahid's
implementation and keep their wording where it still applies.

### Byte-wise serialization and a plain spinlock

**Decision:** `store_bits` (`src/profiles/state_support.hpp`) packs and checks report
fields a byte at a time. 

**Reason:** Commit `15a6491` measured byte-wise packing as "about 2.9 times
faster for a 16-contact touchscreen report; the bytes on the wire are
unchanged". Commit `0f7739e` reverted a pause/yield backoff in `StateGuard` and
a byte-aligned fast path in `store_bits` because they were "implemented from a
plan document's claims about bottlenecks, not from profiling this codebase".

**Rejected:** The `StateGuard` backoff and the `store_bits` fast path
(`0f7739e`).

### Two-pass descriptor emission and span padding

**Decision:** `build_generated_spec` runs the profile's emit function twice,
first counting and then into a buffer of exactly that size, and
`DescriptorBuilder::variable` pads to the next byte when a field would touch a
fifth byte (HID 1.11 section 8.4, as the code comment says).

**Reason:** Commits `3a7c30d` and `61d7d2c` ("accept every field width
combination"): a valid field of 1 to 32 bits must not be refused because of
where earlier fields ended. Why the length is counted in a first pass instead
of grown is not recorded.

**Rejected:** Refusing width combinations whose offsets made a field cross a
fifth byte (`3a7c30d`, `61d7d2c`).

### One neutralizer function per profile

**Decision:** `make_neutral` (`src/profiles/neutral.cpp`) calls a separate
`ADBHID_NOINLINE` function for each `NodeState` alternative
(`neutralize_keyboard`, `neutralize_mouse`, `neutralize_gamepad`,
`neutralize_touch`, `neutralize_pen`).

**Reason:** Commits `297729f`, `26c7153` and `963548f`: with every
alternative inlined into one function, GCC 14 at `-O3` reported a false
`-Wstringop-overflow`, which `-Werror` turns into a build failure. Spelling
the hint `[[gnu::noinline]]` then broke MSVC under `/WX` (C5030 becomes C2220),
so `ADBHID_NOINLINE` expands to `__declspec(noinline)` there and
`__attribute__((noinline))` elsewhere.

**Rejected:** One function with every alternative inlined.

### Reports serialized in place

**Decision:** `scratch_` in `transport::Device` is allocated at open with room for the shell
header and the frame header in front of `maximum_report_bytes`, and `Device::acquire` hands the
profile code a pointer past the headers.

**Reason:** The send path allocates and copies nothing ([LATENCY.md](LATENCY.md)); the headers are
written after the report is in place. Not measured against a copy.

**Rejected:** None recorded.

### One synchronous write for each report

**Decision:** The shell header, the frame header and the report go out in one `send_all`.

**Reason:** adbd frames the stream by shell packets, so one packet per report gives the agent
one `read()` of whole frames in the common case; a second small write would be a second packet and a
second system call. Not measured.

**Rejected:** Separate writes for header and payload.

### A wake-up socket instead of a timeout

**Decision:** The Runtime owns a connected socket pair, and `interrupt_event_handler` writes a byte to it
so the event thread leaves `poll(2)` at once.

**Reason:** The thread waits up to 60 seconds, so stopping must not wait for the timeout. The
socket pair works on Windows, where a pipe cannot be given to `WSAPoll`.

**Rejected:** A short polling interval.

## Tests and checks

- `tests/fake_adbd/` is a fake adb server with a fake agent: it answers `host:devices-l`,
  `host:transport:`, `shell,v2:` and `sync:`, records the frames it receives, and can send `OUTPUT`
  and `ERROR` frames or close the connection on request. `tests/fake_adbd/fake_adbd.py` is the same
  for the bindings' tests, as a separate process.
- `adbhid_tests` runs the suites named on its command line (`item_writer`, `profiles`,
  `spec_options`, `raw_descriptor`, `hid_layer`, `sim_adb`).
- `tests/agent/test_agent.py` runs the real agent against a stand-in for `/dev/uhid`.
- `tests/golden/*.hex` are the expected descriptors. A generator change that
  alters one of them changes what existing callers put on the wire.
- `tests/abi/` and the binding tests compare the C struct layout with the
  layout oracle and with the Python, C#, and Rust bindings.
- CI formats with clang-format 14 and lints with clang-tidy 14; a newer
  clang-format lays out some lines differently.
- The `tsan` preset (`CMakePresets.json`) builds the tests with
  ThreadSanitizer, the `coverage` preset builds with `--coverage`, and
  `-DADBHID_SANITIZE=ON` enables AddressSanitizer and UndefinedBehaviorSanitizer.

## Language bindings

`tools/bindings/generate.py` reads `include/adbhid.h` through
`clang -Xclang -ast-dump=json` (structures, function pointer types, exported
functions, enumerations) and `clang -E -dM` (integer macros). It writes the C
layout oracle `tests/abi/layout_oracle.c` and, for each of Python, C#, and Rust,
the declarations (`native.py`, `Native.cs`, `adbhid-sys/src/lib.rs`) and a layout
test. Nothing in them is written by hand, so a change to the header is a
regeneration, not a transcription. libmimusb uses the same file (the two copies
differ only in the copyright line).

- An enumeration is the anonymous `enum` after an `int32_t` typedef. It becomes
  `int32_t` plus constants; in C# an `enum : int` whose members drop the prefix
  they share. `CS_MEMBER_RENAMES` and `TYPE_RENAMES` hold the few names that are
  not the C name with its prefix cut (`Result.Parameter`, `ReportId`,
  `ClaimPolicy`); they exist because those names were already public.
- Only exported functions are bound: `static inline` functions are skipped.
- In C#, a function with a structure pointer has two forms with the same entry
  point: `in`/`ref` for the common case, `nint` where `null` is allowed. An
  array in a structure is a `fixed` buffer, which keeps the structure blittable.
- The layout test of each language runs the oracle and compares every structure
  size, field offset, and constant, and checks that a new options structure has
  `struct_size` 0. `generate.py --check` fails when a committed file differs from
  the header; CI runs it with `CLANG=clang-14`.
- `bindings/python/tests/test_contract.py` is hand-written: what the package
  exports, and that the binding fills no option field.
- The generator refuses what it cannot bind (an unknown type, a field named like
  a Python keyword, two types with one short name) instead of guessing.

## Version and release {#version-and-release}

- `tools/release/version_files.py` lists every file that carries the version.
  `tools/release/sync_version.py X.Y.Z` writes them all;
  `tools/release/validate_release.py` rejects a tag whose files disagree or
  whose `CHANGELOG.md` has no dated section.
- Each CHANGELOG section states whether the release was verified on hardware.
- The release has one archive for each platform (the library with the agents embedded),
  the SBOM, the source archive and checksums; see [RELEASES.md](RELEASES.md).
- Downstream projects pin a libadbhid release by tag in their own CI, so a tag must exist
  before they can move to it.

## Sources

- adb and uhid: the primary sources are listed in [PROTOCOL.md](PROTOCOL.md#primary-sources).
