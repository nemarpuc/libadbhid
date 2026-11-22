# Target Matrix

This file records which combinations of host, Android device, and profile have
been confirmed on real hardware, and which have not. It states only what was
observed and written down; a result that is not here has not been confirmed.

## Recorded results {#recorded-results}

Device: Samsung Galaxy Tab S11 (SM-X730), Android 16 (API 36), `arm64-v8a`, build
`samsung/gts11wifixx/gts11wifi:16/BP4A.251205.006/X730XXS9BZI1_OXM9BZI1:user/release-keys`.
Host: Arch Linux, adb 1.0.41 (platform-tools 37.0.0), adb server at `127.0.0.1:5037`, phone over USB.
`/dev/uhid` there is `crw-rw---- uhid uhid u:object_r:uhid_device:s0`, and the shell user could open it.

| Check | Result |
|---|---|
| The agent built with the NDK (r27c, `arm64-v8a`) runs when pushed to `/data/local/tmp` and started through `shell,v2:` | Works |
| The agent creates a uhid keyboard with `UHID_CREATE2` | Works |
| The same keyboard with `bus` 3 (`BUS_USB`) in `dumpsys input` | `IsExternal: true` |
| The same keyboard with `bus` 0x18 (`BUS_I2C`) in `dumpsys input` | `IsExternal: false`, with the built-in key layout `Generic_internal.kl` |

Second run, on 2026-11-22, with the 0.1.0 release archive for Linux x86-64 (the agent embedded in the library,
checked against `SHA256SUMS`), same tablet and host:

| Check | Result |
|---|---|
| `adbhid_example_c` (the multi-profile example) | Exit status 0; an Output event came back to the host |
| `adbhid_verify_keyboard`, default `bus` 3 | `dumpsys input`: `Classes: KEYBOARD \| ALPHAKEY \| EXTERNAL`, `IsExternal: true`; exit status 0 |
| `adbhid_verify_keyboard` with `VERIFY_BUS=24` | `IsExternal: false` |
| `adbhid_verify_mouse` | Exit status 0 (no on-screen cursor was observed) |
| After every run | No `adbhid_agent` process and no `libadbhid verify` device left on the tablet |

Third run, on 2026-11-23, with a library built from this tree and an agent built with the NDK (r27c, `arm64-v8a`),
same tablet and host:

| Check | Result |
|---|---|
| The v2 agent answers `HELLO` (version 2), takes `RULE` frames and creates a uhid device | Works |
| A mouse Node sends REL_X reports through `adbhid_node_submit`; `getevent` sees every one | No loss in 300 single reports, and 2000 of 2000 burst reports arrived, in each of two runs |
| `/dev/uinput` and `/dev/uhid`, opened by the shell user | Both open |

The timing of that run is in [LATENCY.md](LATENCY.md#measured). Control rules (`GET_REPORT` and `SET_REPORT` answered
through hidraw on the phone) were not exercised against the real kernel.

Whether the typed text appeared in a text field was not observed in this run.

Everything else in the library is tested only against the fake adb server and the host build of the agent.
The earlier libaoahid results (the same tablet, AOA transport) say nothing about this library; see its own
TARGET_MATRIX.md.

## Not recorded on hardware {#not-recorded-on-hardware}

- Every profile through the complete library (the programs in `examples/c/verify/`): Keyboard, Mouse, Toggle,
  Gamepad, Touchscreen, Touchpad, Pen, Digitizer, Raw, and the battery report.
- Output reports, `GET_REPORT` and `SET_REPORT` through control rules (`ANSWER`, `ACCEPT`, `ASK`, `STALL`) on a phone.
- Any device other than the Samsung Galaxy Tab S11, any Android version other than 16, and any ABI other than `arm64-v8a`.
- Any host other than Arch Linux: Windows, macOS, Linux on AArch64.
- Wireless debugging.
- The latency of any of it ([LATENCY.md](LATENCY.md#not-measured)).

Other Android versions, OEMs, and kernels have not been tested. If `adbhid_device_open` returns
`ADBHID_ERR_NO_UHID`, see [PORTING.md](PORTING.md#devices-without-uhid-access).

## Build targets {#build-targets}

Release archives are built by `.github/workflows/release.yml`, one per target,
each holding the shared and the static library with the four agents embedded:

| Host | Runner | Artifacts |
|---|---|---|
| Linux x86_64, glibc | `ubuntu-22.04` | `libadbhid.so`, `libadbhid_static.a` |
| Linux aarch64, glibc | `ubuntu-22.04-arm` | `libadbhid.so`, `libadbhid_static.a` |
| Windows x86_64 | `windows-2025-vs2026` | `adbhid.dll` + import library, `adbhid_static.lib` |
| Windows ARM64 | `windows-11-vs2026-arm` | `adbhid.dll` + import library, `adbhid_static.lib` |
| macOS arm64 | `macos-15` | `libadbhid.dylib`, `libadbhid_static.a` |
| macOS x86_64 | `macos-15-intel` | `libadbhid.dylib`, `libadbhid_static.a` |

The Windows and macOS archives are built and tested against the fake adb server in CI; none has been run
against a phone. `.github/workflows/ci.yml` also builds and tests Linux musl (x86_64 and aarch64) as a
portability check only; no release archive is published for it.

## Checking a new device {#checking-a-new-device}

To add a device or profile, record at least:

- device model, Android version, and build fingerprint (`adb shell getprop ro.build.fingerprint`);
- host OS, architecture, and `adb version`;
- the libadbhid version or commit;
- `adb shell getevent -lp` for the new input node and `adb shell getevent -lt`
  while sending input;
- the relevant `adb shell dumpsys input` block; and
- whether the input took effect in a foreground app.

Keep one row per exact device/build/host combination; do not
merge results from different devices or Android versions.

Suggested cases per profile:

| Profile | Cases |
|---|---|
| Keyboard | Modifier chords; release all; more than six non-modifier keys held at once; key repeat; layout and IME differences; `IsExternal` for `bus` 3 and 0x18 |
| Mouse | Positive and negative X/Y; every button; wheel; AC Pan; high-rate motion; pointer capture |
| Toggle | Every allowed Usage; press and release; screen off; foreground and background media/camera/call handling |
| Gamepad | Every button and axis; neutral; minimum and maximum; all eight Hat directions and the null (centered) value, or each raw D-pad bit |
| Touchscreen | One to the configured maximum contacts; stable Contact IDs; explicit lift; edges and corners; optional pressure/azimuth fields; Scan Time when enabled |
| Touchpad | Touchscreen cases plus each button; observe the Android motion source |
| Pen, Digitizer | Hover; tip; eraser in and out; barrel buttons; pressure, tilt, and twist when enabled; four corners; pen with touch |
| Battery report | Kernel `CONFIG_HID_BATTERY_STRENGTH`; minimum, midpoint, maximum; the device's `power_supply` directory, class `BATTERY` in `dumpsys input`, and `InputDevice.getBatteryState()` from an app |
| Teardown | Neutral report; close; unplug with a report in flight; kill the program (the agent must destroy its devices); reopen; Android reboot |
| Output | `adbhid_node_poll_output` for a keyboard's LED report; a `GET_REPORT` answered from a Feature |
