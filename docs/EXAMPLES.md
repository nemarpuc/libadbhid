# Worked examples

The C examples start every options structure from its `*_init` function and
change only what they need, so each change is visible. The Python, C# and Rust
examples set every field themselves, since the initializers are inline C and
not part of the binary ABI. The library itself never puts a value in place of a
zero.

## Multi-profile lifecycle example

The comprehensive example is `examples/c/multi_profile.c`. It has two modes: `shared`
(`ADBHID_EVENT_CALLER_POLL`: the caller reads from the connection through `adbhid_context_poll`) and
`threaded` (`ADBHID_EVENT_INTERNAL_THREAD`: the library reads in a thread of its own). It reads
`ADB_SERVER_HOST` and `ADB_SERVER_PORT`, and when no adb server answers it says so and exits `0`, so it can run in
CI, which has no phone.

For every ready device the adb server lists, it opens the device, builds an immutable keyboard, mouse and
touchscreen Spec, and opens all three Nodes in one batch: the keyboard and the mouse share registration 1 (one uhid
device, a "combo", so both Specs carry Report IDs), and the touchscreen is registration 2 (a uhid device of its own).
`adbhid_device_batch_end` then creates each uhid device once. It types a key, moves the mouse, polls for output
events from the phone (LED changes), and closes the Device, which sends the neutral reports, destroys the uhid devices
and ends the agent.

The close helpers follow the ABI's ownership rules (see `include/adbhid.h`):

- `ADBHID_CLOSE_PENDING` leaves the handle with the caller, so the examples poll and close the same Node or Context again.
- Every other result of a valid close consumes the handle; the examples clear it, and report the result if it is an error.
- `adbhid_device_close()` never returns `ADBHID_CLOSE_PENDING`; it consumes the Device and all its Nodes.

## One example per profile kind

`examples/c/profiles/` holds one small, self-contained program for each of the
nine `adbhid_profile_kind` values, plus `keyboard_battery.c` for the battery
report any generated profile can carry. Each file starts from its profile's
`*_init` function and sets only what it changes, so it can be copied into a
product and edited directly. None of them creates a Context or opens a device, so they run
anywhere the library links. With both `ADBHID_BUILD_EXAMPLES` and
`ADBHID_BUILD_TESTS` on, CTest runs each one as
`adbhid.example-profile-<name>`.

| # | Profile kind | Example file | Factory |
|---:|---|---|---|
| 1 | `ADBHID_PROFILE_KEYBOARD` | `keyboard.c` | `adbhid_spec_create_keyboard` (also reaches the former Barcode/MSR wedge form) |
| 2 | `ADBHID_PROFILE_MOUSE` | `mouse.c` | `adbhid_spec_create_mouse` |
| 3 | `ADBHID_PROFILE_TOUCHSCREEN` | `touchscreen.c` | `adbhid_spec_create_touchscreen` |
| 4 | `ADBHID_PROFILE_TOUCHPAD` | `touchpad.c` | `adbhid_spec_create_touchpad` |
| 5 | `ADBHID_PROFILE_PEN` | `pen.c` | `adbhid_spec_create_pen` |
| 6 | `ADBHID_PROFILE_DIGITIZER` | `digitizer.c` | `adbhid_spec_create_digitizer` |
| 7 | `ADBHID_PROFILE_GAMEPAD` | `gamepad.c` | `adbhid_spec_create_gamepad` |
| 8 | `ADBHID_PROFILE_TOGGLE` | `toggle.c` | `adbhid_spec_create_toggle` (Consumer/System/Camera/Telephony, selected by `application_page`/`application_usage`/`field_page`) |
| 9 | `ADBHID_PROFILE_RAW` | `raw.c` | `adbhid_spec_create_raw` |
| - | `ADBHID_PROFILE_KEYBOARD` with `enable_battery` | `keyboard_battery.c` | `adbhid_spec_create_keyboard` (the same two option fields exist on every generated profile) |

`profile_example.h` is shared by all ten. It holds only the reporting
helper; it contains no product values, so each example remains the single
source of its own options. That helper prints two things: the descriptor size
and report layout the library derived from the caller's options, and then the
complete call sequence that would send the profile to a real device -
`adbhid_context_create`, `adbhid_discover`, `adbhid_device_open`,
`adbhid_node_open` (each Node a registration of its own), the profile's own mutation calls, `adbhid_node_close`, and
`adbhid_device_close`. Each example supplies its own mutation steps, so
`keyboard.c` shows the `adbhid_keyboard_key` press/submit/release/submit cycle while
`touchscreen.c` shows the `adbhid_touchscreen_contact` tip-down/tip-up frame, and
`touchpad.c` shows the same frame with `adbhid_touchpad_contact` plus an
`adbhid_touchpad_button` press/submit/release/submit cycle. The sequence is
printed rather than executed because these programs open no device; run
`examples/c/verify/` against a phone to watch the same calls take effect.

The expected target-event strings
in the toggle allow-list are placeholders: a product should use the event names
it actually observes on its own target.

The other languages have a short enumerate program and a keyboard program that opens the first ready
phone: `examples/python/enumerate.py`, `examples/python/keyboard.py` (and `keyboard_raw.py`, the same with the
raw calls), `examples/csharp/Program.cs`, `examples/csharp/Keyboard/Program.cs` (and `KeyboardRaw`),
`bindings/rust/adbhid-sys/examples/enumerate.rs`, `bindings/rust/adbhid-sys/examples/keyboard.rs` and
`bindings/rust/adbhid/examples/keyboard_owned.rs`. Enumerate prints serial, state, product, model, device and
transport id exactly as `host:devices-l` reports them.

## C++ example

`examples/cpp/multitouch_gesture.cpp` uses `adbhid.hpp`: it opens the first phone found, presents a
two-contact touchscreen and spreads two fingers apart. It needs a phone, so CTest only builds it
(`adbhid_example_cpp`). The C++ wrapper returns the same results as the C ABI; `adbhid::SpecPtr`
and `adbhid::DiscoveryPtr` release a Spec and a discovery snapshot, and the Context, Device and
Node are closed explicitly because their close calls take timeouts and can answer
`ADBHID_CLOSE_PENDING`.

## Human-observable real-device verification programs

`examples/c/verify/` is a third category: unlike `multi_profile.c` (an
automated CTest exercise that finishes in milliseconds) and
`examples/c/profiles/` (Spec-only, never opens a device), each program under `verify/` opens a real device and
produces a sustained effect a person can actually confirm -- typing a message
repeatedly (`verify_keyboard.c`), dragging across the screen five times
(`verify_touch.c`), moving the cursor in a circle for several seconds
(`verify_mouse.c`), and firing four Consumer Control Usages in turn --
Play/Pause, Volume Increment, Mute, "AC New" -- for a media app to react to
(`verify_toggle.c`). `verify_raw_leds.c` presses Caps Lock on a raw keyboard that declares an Output and a Feature report and prints the LED reports the phone sends back. `verify_all.c` runs touch, keyboard, and mouse together,
They print what to do before they start (for example, focus a text field)
and print a plain-language error instead of failing silently.
`docs/QUICKSTART.md` is the full walkthrough these programs are built for;
`examples/CMakeLists.txt` builds all five whenever `ADBHID_BUILD_EXAMPLES` is on, but
never registers them as CTest cases, since they need a physical phone and
are meant to be watched rather than run unattended.

## Example values

Every number below is set in `examples/c/multi_profile.c`, which starts from the `*_init` functions and overrides
the values for its three-profile session. A required value left at zero is refused (`ADBHID_ERR_UNSET_FIELD`).

| Example value | Role |
|---|---|
| 2000 ms | The wait for the agent's answer to a create or destroy (`control_timeout_ms`) and for a blocking submit. A timeout is a failure deadline, not added success latency. |
| 1000 ms | The close-drain budget. |
| 5000 ms | `connect_timeout_ms`: each step of `adbhid_device_open` (connect, push, start). |
| `/data/local/tmp` | `agent_directory`: where the agent is pushed. A directory the shell user can write and execute from. |
| 256 bytes | `maximum_report_bytes`, enough for the largest report of these three profiles. |
| 4096 descriptor limit; 256 fields, stack depth 4, 12288 usages, 65528 report-data bits, 256 report-size bits | Linux HID core parser limits (`include/linux/hid.h`, `drivers/hid/hid-core.c`) for the kernel these examples target; check them against your target kernel. The Linux HID core rejects descriptors larger than `HID_MAX_DESCRIPTOR_SIZE` (4096). |
| `bus` 3, vendor `0x18D1`, product `0x4EE1` | The identity every Node presents: `BUS_USB`, so Android treats the device as external ([PROTOCOL.md](PROTOCOL.md#built-in-or-external)). The ids are placeholders; use your own. |
| Report IDs 1 and 2 | Nodes that share a uhid device need distinct Report IDs; the touchscreen has a device of its own and none. |
| Keyboard `0x04` | Keyboard a/A, from HUT 1.7 §10. |
| Mouse delta `(30, 10)` | Input performed solely to make every state/submit pass observable. |
| A refused report | The library never retries. `examples/c/verify/verify_common.h` resends a refused report (`ADBHID_ERR_STALL`) up to 20 times, 1 ms apart; a timeout is not resent, because it may have been delivered. |

Every disabled optional field is zero, and every required field is assigned. The immutable specs may be released
as soon as the Nodes are open, because a Node retains its Spec.

Build it by enabling `ADBHID_BUILD_EXAMPLES`, by configuring `examples/` on its own (`cmake -S examples -B build`,
which runs `find_package(adbhid)`), or compile it against an installed CMake package target `adbhid::adbhid`. With no
requested component, an installed package selects `shared` when present and otherwise selects `static`.
`find_package(adbhid CONFIG REQUIRED COMPONENTS shared)` loads only the shared export. `COMPONENTS static` loads
only the static export; the explicit static target is always `adbhid::adbhid_static`. A static-only installation
also provides `adbhid::adbhid` as an alias. Both components can be requested together.

A release archive holds both components, so either can be requested from the same unpacked directory. It also installs
`lib/pkgconfig/adbhid.pc` (shared) and `lib/pkgconfig/adbhid-static.pc` (static, with `pkg-config --static`). Neither
has a dependency on another library; the static metadata names the C++ runtime a C compiler needs when it links
`libadbhid_static.a`.

## Creating an option structure

Start from the initializer and change what differs:

```c
/* Fragment: customize an adbhid_mouse_options structure before adbhid_spec_create_mouse. */
adbhid_mouse_options mouse;
adbhid_mouse_options_init(&mouse);
mouse.button_count = 3;
mouse.x = adbhid_integer_field_make(-127, 127, 8);
mouse.y = mouse.x;
mouse.enable_pan = 0;
mouse.pan = adbhid_integer_field_make(0, 0, 0); /* a disabled field is all zero */
```

Without the initializer, zero the structure, set `struct_size`, and set every
required field: the factory refuses a required field left zero. It does not
choose a range; it proves that relative axes can represent negative, zero, and
positive values.

## The agent and the adb server

Every example talks to the adb server (`127.0.0.1:5037` unless `ADB_SERVER_HOST` / `ADB_SERVER_PORT` say otherwise)
and never to the phone's USB interface. `adbhid_device_open` pushes the embedded agent to `agent_directory` when the
phone does not already have that exact file, and starts it. Discovery reports the state of each device
(`device`, `unauthorized`, `offline`); the examples skip anything not in state `device`. See
[PROTOCOL.md](PROTOCOL.md) for the conversation.

## Bindings

- Python: `adbhid.Session(library, host, port, options, timeout_ms)` owns the Context, Device and Nodes; its options are
  `adbhid.initial.*` (the values of the C initializers). `adbhid.load(explicit_path)` and
  `ctypes.Structure` fields, `struct_size` included, remain for the raw calls
  (`examples/python/keyboard_raw.py`).
- C#: `AdbSession` owns them, and the `Init()` methods return the C initializers' values.
  The raw form populates the sequential structs, using unmanaged UTF-8 storage whose
  lifetime covers the native call (`examples/csharp/KeyboardRaw`). P/Invoke uses C calling convention.
- Rust: `Context`, `Device` and `Node` own what they open, and the `adbhid_sys` option structures
  implement `Default` with the C initializers' values. The safe `adbhid` wrapper crate also owns
  specs (`KeyboardSpec`, `MouseSpec`, `ToggleSpec`, `GamepadSpec`, `TouchscreenSpec`, `TouchpadSpec`,
  `PenSpec`, `DigitizerSpec`, `RawSpec`) and provides typed node references for all nine profiles
  (`KeyboardNodeRef`, `MouseNodeRef`, ...).

All bindings expose native result codes. On error, inspect the C thread-local
detail on the same calling thread.

The published Python wheel and NuGet package contain declarations only. The
Python caller passes the exact shared-library path to `adbhid.load`; the .NET
native loader must resolve the name `adbhid`. In both cases, unpack the
version-matched platform release archive (which bundles the shared and
static libraries, the agents embedded) and point the loader at its
`lib/` directory (or `bin/` on Windows).
