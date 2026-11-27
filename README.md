# libadbhid

[Canonical repository](https://github.com/nemarpuc/libadbhid)

Send keyboard, mouse, gamepad, touchscreen, touchpad, pen, and media-key input
from a PC to an Android device through `adb`. The device needs no root and no
app: the library puts a small agent on it that creates ordinary kernel input
devices (`/dev/uhid`), so Android sees a real keyboard or touchscreen. It can
present a device as a built-in one or an external one. Builds for Linux,
Windows, and macOS hosts. Usable from C, C++, Python, C#, and Rust. MIT licensed.

`libadbhid` is a C++20 library with a stable C ABI and the sibling of
[libaoahid](https://github.com/nemarpuc/libaoahid), which sends the same profiles
over a USB cable with no USB debugging. libadbhid talks to the adb server, so it
needs USB debugging (or wireless debugging) on the phone, and in return it works
with the connection `adb` already has, can set the name, bus and ids of each
device, and, with a raw descriptor of your own, gets Output reports (keyboard LEDs, rumble) back from the phone and answers its Feature requests. You
describe each input device (ranges, bit widths, Report IDs, Usages), starting
from initializers that fill in values that work with a current Android phone; the
library builds a valid HID descriptor, creates the device on the phone, and keeps
the report state machines (multi-touch contacts, key rollover, pointer deltas)
correct. A required value left zero is refused, never guessed.

Related: [`libmimusb`](https://github.com/nemarpuc/libmimusb) presents USB
devices to any computer, not only Android, through a microcontroller board.

## What it is not

- **Not without adb.** It needs the adb server running on the PC and USB debugging on, with this computer's key accepted. For input over a bare USB cable with no debugging, use libaoahid.
- **Not for every phone.** The shell protocol needs Android 7 (API 24) or later, and the shell user must be able to open `/dev/uhid`. Devices beyond [TARGET_MATRIX.md](docs/TARGET_MATRIX.md) have not been tested.
- **Not a scheduler.** Never retries, or generates key repeat, debounce, or timed actions. Every wait is an explicit call argument.
- **Not a guesser.** Infers no product or target value and refuses a required value left zero. The header's `*_init` functions and `ADBHID_*_TIMEOUT_MS` constants do fill in one working set of values, which you start from and change.

## Install

Requirements: a C++20 compiler and CMake 3.20+. To use it you also need `adb`: it is part of
Google's SDK Platform-Tools, which you download from
[developer.android.com/tools/releases/platform-tools](https://developer.android.com/tools/releases/platform-tools)
(most Linux distributions and Homebrew also package it). On the phone, turn on USB debugging
([Android's guide](https://developer.android.com/tools/adb)); `adb devices` should list it as `device`.
[QUICKSTART.md](docs/QUICKSTART.md) walks through it.

- **Release archive.** Each GitHub [Release](https://github.com/nemarpuc/libadbhid/releases) has exactly 10 uploaded assets: six binary archives (Linux, Windows and macOS, two architectures each), an SPDX SBOM, the source archive, `release-manifest.json`, and `SHA256SUMS`. Each binary archive carries both shared and static libraries, headers, and CMake and pkg-config files ([RELEASES.md](docs/RELEASES.md)).
- **CMake.** `find_package(adbhid CONFIG REQUIRED COMPONENTS shared)` or `COMPONENTS static` (or both), then link `adbhid::adbhid` or `adbhid::adbhid_static`. A `0.1` request is met by a 0.1.x install only.
- **pkg-config.** `pkg-config --cflags --libs adbhid` (shared) or `pkg-config --static --cflags --libs adbhid-static` (static).
- **From source.** The agent that runs on the phone is built with the Android NDK, once per ABI, and embedded in the library (`-DADBHID_AGENT_DIR=...`); [BUILDING.md](docs/BUILDING.md) has the commands. Without an agent directory the library builds and tests, and `adbhid_device_open` reports `ADBHID_ERR_UNSUPPORTED`.

## First program

It types one `a` on the first device the adb server lists as ready. Every call is
checked ([API.md](docs/API.md#open-sequence)).

```c
#include <adbhid.h>
#include <stdio.h>
#include <string.h>

static int failed(const char* step, adbhid_result result) {
    /* Read the record first: every other call, adbhid_result_name too, replaces it. */
    const adbhid_error_detail* detail = adbhid_last_error();
    fprintf(stderr, "%s failed (%s: %s): ", step, detail->field ? detail->field : "-",
            detail->reason ? detail->reason : "-");
    fprintf(stderr, "%s\n", adbhid_result_name(result));
    return 1;
}

int main(void) {
    adbhid_context_options ctx_opts;
    adbhid_device_options dev_opts;
    adbhid_keyboard_options kb_opts;
    adbhid_node_placement placement;
    adbhid_commit_timeouts waits;
    adbhid_context_options_init(&ctx_opts);
    ctx_opts.server_host = "127.0.0.1"; /* the adb server: adb start-server */
    ctx_opts.server_port = 5037;
    adbhid_device_options_init(&dev_opts);
    dev_opts.agent_directory = "/data/local/tmp"; /* where the agent is put on the phone */
    adbhid_keyboard_options_init(&kb_opts);
    adbhid_node_placement_init(&placement);
    placement.registration = 1; /* this Node is a uhid device of its own */
    placement.identity.name = "libadbhid keyboard";
    placement.identity.bus = 3; /* BUS_USB: Android treats it as an external keyboard */
    adbhid_commit_timeouts_init(&waits);
    waits.control_timeout_ms = ADBHID_CONTROL_TIMEOUT_MS;
    waits.drain_timeout_ms = ADBHID_DRAIN_TIMEOUT_MS;

    adbhid_context* ctx = NULL;
    adbhid_discovery* disc = NULL;
    adbhid_device* dev = NULL;
    adbhid_spec* spec = NULL;
    adbhid_node* kb = NULL;
    const adbhid_device_info* phone = NULL;
    adbhid_result r;
    int status = 1;

    if ((r = adbhid_context_create(&ctx_opts, &ctx)) != ADBHID_OK) return failed("context", r);
    if ((r = adbhid_discover(ctx, ADBHID_CONTROL_TIMEOUT_MS, &disc)) != ADBHID_OK) {
        failed("discover", r);
        goto done;
    }
    /* Only a device in state "device" can be opened ("unauthorized" has not accepted our key). */
    for (size_t i = 0; i < adbhid_discovery_count(disc) && phone == NULL; ++i) {
        const adbhid_device_info* info = adbhid_discovery_get(disc, i);
        if (info != NULL && strcmp(info->state, "device") == 0) phone = info;
    }
    if (phone == NULL) {
        fprintf(stderr, "no ready device (adb devices)\n");
        goto done;
    }
    if ((r = adbhid_device_open(ctx, phone, &dev_opts, &dev)) != ADBHID_OK) {
        failed("device", r);
        goto done;
    }
    if ((r = adbhid_spec_create_keyboard(&kb_opts, &spec)) != ADBHID_OK) {
        failed("spec", r);
        goto done;
    }
    if ((r = adbhid_node_open(dev, spec, &placement, &waits, &kb)) != ADBHID_OK) {
        failed("node", r);
        goto done;
    }

    if ((r = adbhid_keyboard_key(kb, 0x04, 1)) != ADBHID_OK || /* Keyboard a and A */
        (r = adbhid_node_submit_blocking(kb, ADBHID_SEND_TIMEOUT_MS)) != ADBHID_OK ||
        (r = adbhid_keyboard_key(kb, 0x04, 0)) != ADBHID_OK ||
        (r = adbhid_node_submit_blocking(kb, ADBHID_SEND_TIMEOUT_MS)) != ADBHID_OK) {
        failed("key", r);
        goto done;
    }
    status = 0;

done:
    if (kb != NULL) {
        r = adbhid_node_close(kb, &waits);
        /* ADBHID_CLOSE_PENDING leaves the Node open; adbhid_device_close below closes it. */
        if (r != ADBHID_OK && r != ADBHID_CLOSE_PENDING) status = failed("node close", r);
    }
    if (spec != NULL) adbhid_spec_release(spec);
    if (dev != NULL && (r = adbhid_device_close(dev, ADBHID_CONTROL_TIMEOUT_MS,
                                                ADBHID_DRAIN_TIMEOUT_MS)) != ADBHID_OK) {
        status = failed("device close", r);
    }
    if (disc != NULL) adbhid_discovery_destroy(disc);
    if ((r = adbhid_context_destroy_blocking(ctx, ADBHID_CONTROL_TIMEOUT_MS,
                                             ADBHID_DRAIN_TIMEOUT_MS,
                                             ADBHID_DRAIN_TIMEOUT_MS)) != ADBHID_OK) {
        status = failed("context destroy", r);
    }
    return status;
}
```

Build it against an installed package or an unpacked release archive:

```sh
cc first.c $(pkg-config --cflags --libs adbhid) -o first
```

or, in CMake, `find_package(adbhid CONFIG REQUIRED COMPONENTS shared)` and
`target_link_libraries(first PRIVATE adbhid::adbhid)`. With an archive, point
`PKG_CONFIG_PATH` at its `lib/pkgconfig`, and the loader at its `lib/` when
you run it.

[QUICKSTART.md](docs/QUICKSTART.md) takes you from a fresh checkout to a phone
reacting to the verification programs under `examples/c/verify/`.
[EXAMPLES.md](docs/EXAMPLES.md) walks through every C, C++, Python, C#, and
Rust example (`examples/c/multi_profile.c`, `include/adbhid.hpp`).

## Built-in or external

Android decides whether an input device is built in or external from the bus the uhid device
declares. `identity.bus = 3` (USB) or `5` (Bluetooth) is external; any other bus, such as `0x18`
(I2C), is built in. That changes how the system treats it, for example which key layout it
uses and whether the "physical keyboard" settings appear ([PROTOCOL.md](docs/PROTOCOL.md#built-in-or-external)).
The value is yours to choose, and so are the name, vendor, product and version.

## Profiles

<!-- profile-table:start -->
| Profile | Manifest status | Input reports | Output reports | Feature reports | Qualification |
|---|---|---:|---:|---:|---|
| Keyboard, full NKRO bitmap | conditional | yes | no | no | One-bit Variable field per key; target matrix still required |
| Mouse / relative pointer | portable candidate | yes | no | no | Target matrix still required |
| Toggle: Consumer Control fields | conditional | yes | no | no | Sparse allow-list, explicit HUT semantics, and target event evidence |
| Toggle: System Control fields | conditional | yes | no | no | Explicit HUT semantics; system handling and target mapping vary |
| Gamepad | portable candidate | yes | no | no | Caller-declared axes and target mappings |
| Touchscreen, fixed MT | portable candidate | yes | no | no | Audited Linux commit and dated Android documentation; target matrix still required |
| Touchpad | conditional | yes | no | no | Distinct Linux input property (INPUT_PROP_POINTER); Android converts contacts to mouse-source motion, gesture value-add is OEM/release dependent |
| Pen, direct screen | portable candidate | yes | no | no | Invert tool transition; target matrix still required |
| Digitizer | conditional | yes | no | no | Target classification and mapping evidence required |
| Toggle: Camera keys | conditional | yes | no | no | HUT Camera Auto-focus/Shutter subset only |
| Toggle: Telephony keys | conditional | yes | no | no | Caller allow-list and target mapping required |
| Battery report (shown on a Keyboard) | conditional | yes | no | no | Second Input report inside any generated profile; Linux registers a battery only with an input device |
| Validated raw descriptor | unknown | yes | yes | yes | Explicit no-Android-support acknowledgement |
<!-- profile-table:end -->

What each profile derives for you and what you specify is in [PROFILES.md](docs/PROFILES.md).

## Verification status

- Hardware: the transport (agent push and start, uhid create and destroy, clean shutdown) and the
  built-in/external classification were checked on one Samsung tablet (SM-X730) from Linux through
  USB debugging ([TARGET_MATRIX.md](docs/TARGET_MATRIX.md)). The profiles themselves were verified on
  a phone through libaoahid's transport; they use the same descriptors here.
- Release 0.1.2 changes the ABI and the source API (control rules, replies and events take libmimusb's shape) and has
  not run on a phone. Release 0.1.1 moved the agent frame to version 2 (control rules); see [CHANGELOG.md](CHANGELOG.md).
- Every unit and `sim` test runs in CI against a deterministic fake adb server, and the agent runs
  against a fake uhid device, with ASan, UBSan, and ThreadSanitizer builds and a coverage floor
  ([VERIFICATION.md](docs/VERIFICATION.md)).

## Documentation

| Document | Contents |
|---|---|
| [QUICKSTART.md](docs/QUICKSTART.md) | First run on a real device: adb, USB debugging, verification programs |
| [BUILDING.md](docs/BUILDING.md) | Requirements, building the agent with the NDK, CMake options and presets, tests, sanitizers, coverage, using the installed package |
| [API.md](docs/API.md) | C API guide and a reference entry for each function |
| [PROFILES.md](docs/PROFILES.md) | Descriptor and state-machine contract of each profile |
| [EXAMPLES.md](docs/EXAMPLES.md) | Walkthrough of the example programs in C, C++, Python, C#, and Rust |
| [ARCHITECTURE.md](docs/ARCHITECTURE.md) | Object model, threading, send path, design decisions |
| [INTERNALS.md](docs/INTERNALS.md) | For contributors: ownership, locks, teardown, descriptor generation, release tooling |
| [PROTOCOL.md](docs/PROTOCOL.md) | The adb services used, the agent's frames, uhid, and how Android classes the device |
| [LIMITS.md](docs/LIMITS.md) | Numeric limits, validation rules, and known platform differences |
| [LATENCY.md](docs/LATENCY.md) | Latency behavior and how to measure |
| [PORTING.md](docs/PORTING.md) | Platform notes: adb on Linux, Windows, macOS, wireless debugging |
| [TARGET_MATRIX.md](docs/TARGET_MATRIX.md) | Hardware test results per device, host and profile |
| [VERIFICATION.md](docs/VERIFICATION.md) | What is verified, in which layer, and how to reproduce it |
| [RELEASES.md](docs/RELEASES.md) | Release assets, archive contents, platform baselines, licenses |
| [CHANGELOG.md](CHANGELOG.md) | Changes per release |

## License

`libadbhid`, its headers, agent, bindings and examples are MIT licensed ([LICENSE](LICENSE)). It has no
third-party runtime dependency.

## AI disclosure

Most of the code, tests, and documentation in this repository were written by
an AI coding assistant. Architecture and design decisions, hardware
verification steps, debugging, and review of the AI's output were done by a
human. Hardware results are listed in [TARGET_MATRIX.md](docs/TARGET_MATRIX.md);
review the code before relying on it for anything security- or safety-relevant.
