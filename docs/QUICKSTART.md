# Quickstart Guide

This walkthrough takes you from a fresh checkout to a phone reacting to real
HID reports sent through `adb`.

You need:

- an Android 7 (API 24) or later device with USB debugging turned on (see
  [TARGET_MATRIX.md](TARGET_MATRIX.md) for what has been tested);
- a USB data cable from the computer to the device, or wireless debugging;
- `adb` on the computer;
- CMake 3.20 or later and a C++20 compiler.

---

## 1. Install adb {#1-install-adb}

`adb` is part of Google's SDK Platform-Tools. Download the package for your
computer from
[developer.android.com/tools/releases/platform-tools](https://developer.android.com/tools/releases/platform-tools)
and unpack it anywhere (add the folder to your `PATH`), or install it from your
system's package manager. Check that it runs:

```sh
adb version
```

libadbhid does not run `adb` for you: it connects to the **adb server**, which
`adb` starts the first time you use it (`adb start-server`) and which listens on
`127.0.0.1` port `5037` ([adb documentation](https://developer.android.com/tools/adb)).
If you use another port, pass it in `adbhid_context_options.server_port`.

## 2. Turn on USB debugging and check the connection

On the phone: Settings, About phone, tap Build number seven times to enable
developer options, then Settings, Developer options, turn on **USB debugging**
([Android's guide](https://developer.android.com/studio/debug/dev-options)).
Plug the phone into the computer with a data cable and accept the "Allow USB
debugging?" prompt (tick "Always allow from this computer" to avoid it later).
Then:

```sh
adb devices
```

The phone must appear with the state `device`. `unauthorized` means the prompt
was not accepted yet (libadbhid reports `ADBHID_ERR_UNAUTHORIZED` for it);
`offline` or no line at all means the cable, the USB mode (choose file transfer)
or the driver is the problem. A cable or hub port marked with a battery icon is
often **charge-only**: it has no data lines. If in doubt, plug the phone straight
into the computer. On Windows you may need the phone maker's USB driver, or
Google's [USB driver](https://developer.android.com/studio/run/win-usb) for Google devices.

For wireless debugging (Android 11 and later), pair and connect with `adb pair`
and `adb connect`; the phone then appears in `adb devices` the same way, and
libadbhid does not care which way it is connected.

Two things the library needs from the phone, and checks when it opens a device:
Android 7 or later (the shell protocol; older phones give `ADBHID_ERR_UNSUPPORTED`),
and a shell user that may open `/dev/uhid` (`adb shell ls -l /dev/uhid`; if not,
`ADBHID_ERR_NO_UHID`, [PORTING.md](PORTING.md#devices-without-uhid-access)).

## 3. Build the library and check the link

The agent that runs on the phone is built with the Android NDK and embedded in
the library ([BUILDING.md](BUILDING.md#the-agent)). If you have a release
archive, the agent is already inside it; from a checkout:

```sh
export ANDROID_NDK=$HOME/Android/Sdk/ndk/<version>   # your NDK
for abi in arm64-v8a armeabi-v7a x86_64 x86; do
  cmake -S agent -B build/agent-$abi -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake \
        -DANDROID_ABI=$abi -DANDROID_PLATFORM=android-26 -DCMAKE_BUILD_TYPE=MinSizeRel
  cmake --build build/agent-$abi
  mkdir -p build/agents/$abi && cp build/agent-$abi/adbhid_agent build/agents/$abi/
done
cmake -S . -B build -DADBHID_AGENT_DIR=$PWD/build/agents -DADBHID_BUILD_EXAMPLES=ON -DCMAKE_BUILD_TYPE=Release
cmake --build build --config Release
cd build/examples
```

The programs are in `build/examples/`; with a multi-config generator such as
Visual Studio they are next to `adbhid.dll`, in `build/Release/`. Without
`ADBHID_AGENT_DIR` the library still builds and its tests run against a fake adb
server, but `adbhid_device_open` returns `ADBHID_ERR_UNSUPPORTED`.

Run the multi-profile example:

```sh
./adbhid_example_c
```

It lists the devices the adb server shows, opens the first one that is ready,
registers its profiles, sends a few reports, and exits with status `0`. Every
state change it makes is brief, because the same program also runs unattended in
CI; it is not meant to be watched. Set `ADB_SERVER_HOST` and `ADB_SERVER_PORT`
when the server is not at `127.0.0.1:5037`.

## 4. Run the programs made to be watched

`examples/c/verify/` holds small programs meant to be watched. Each prints
what to do before it starts and pauses so you have time to react:

| Program | What to do first | What you should see |
|---|---|---|
| `adbhid_verify_keyboard` | Open a text field (Notes, a search box, anything with a text cursor) | The text `hello from libadbhid` typed three times |
| `adbhid_verify_mouse` | Nothing | The cursor moves in circles for a few seconds. Many phones show no cursor without a pointer or desktop mode enabled; a clean exit means the reports were accepted |
| `adbhid_verify_touch` | Have any screen open | One finger drags left and right across the screen five times |
| `adbhid_verify_toggle` | Unlock the phone and put a media app in the foreground (ideally a paused track) | Play/Pause, Volume Increment, Mute, and AC New fire in turn; watch the media app or `adb shell getevent -lt`. Only Consumer Control Usages are sent; the comment at the top of the file says why System Control is left out |
| `adbhid_verify_raw_leds` | Nothing | Two `event kind=1` lines (the Caps Lock LED on, then off) printed by the program; exit code 0 |
| `adbhid_verify_all` | Open a text field | Touch circles, `hello world` typed, and mouse circles, one profile at a time for two rounds, then all three interleaved |

```sh
./adbhid_verify_keyboard
./adbhid_verify_touch
./adbhid_verify_mouse
./adbhid_verify_toggle
./adbhid_verify_all
```

By default each program's device is an **external** one (`bus` 3, USB). Set
`VERIFY_BUS=24` (`0x18`, I2C) to present it as a **built-in** one instead, and look
at the difference: `adb shell dumpsys input` lists the device with `IsExternal: true`
or `false` ([PROTOCOL.md](PROTOCOL.md#built-in-or-external)).

Each program prints the field and reason from `adbhid_last_error()` when a
call fails, and exits with a nonzero status.

## Troubleshooting

| Symptom | Likely cause | What to check |
|---|---|---|
| `ADBHID_ERR_NO_SERVER` | No adb server at that address | `adb start-server`; the host and port in the options |
| `ADBHID_ERR_UNAUTHORIZED` | The phone has not accepted this computer's key | Step 2 |
| Phone missing from `adb devices` | Charge-only cable, wrong USB mode, driver | Step 2 |
| `ADBHID_ERR_UNSUPPORTED` at `adbhid_device_open` | Android older than 7, an ABI the build has no agent for, or no agent embedded | The phone's `adb shell getprop ro.build.version.release`; step 3 |
| `ADBHID_ERR_AGENT_EXEC` | The agent could not be pushed or run: `agent_directory` is not writable or is mounted `noexec` | Try `/data/local/tmp`; `adb shell ls -ld /data/local/tmp` |
| `ADBHID_ERR_NO_UHID` | The shell user cannot open `/dev/uhid` (SELinux or the build's policy) | `adb shell ls -lZ /dev/uhid`; [PORTING.md](PORTING.md#devices-without-uhid-access) |
| `ADBHID_ERR_AGENT_VERSION` | An old agent file is in `agent_directory` under the same name | The file name carries the agent's hash, so this means a mismatched build; rebuild |
| Program exits `0`, nothing visible happens | No focused text field (keyboard), or you ran `adbhid_example_c`, whose changes are too brief to see | Step 4, and focus a text field first for the keyboard |
| A physical-keyboard indicator appears but no character | No text field was focused at that moment | Focus a text field and run again |

These programs are a quick check. What has been confirmed on real hardware is
in [TARGET_MATRIX.md](TARGET_MATRIX.md).
