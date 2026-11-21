# Porting

The public ABI is platform-neutral. Only `src/transport/net.cpp` includes
socket headers (POSIX sockets, or Winsock on Windows); everything above it is
standard C++. The agent (`agent/main.c`) is Linux-only because it runs on the phone.

libadbhid needs two things on the computer: the adb server (from Google's
[SDK Platform-Tools](https://developer.android.com/tools/releases/platform-tools))
and a way to reach the phone from it. It does not need USB access, a driver or
a udev rule of its own.

## Linux {#linux}

Install `adb` from your distribution or from Platform-Tools. The server runs as
your user. If the phone is missing from `adb devices` on Linux, the usual cause
is a missing udev rule for the phone's vendor; Android's guide
([Set up devices for development](https://developer.android.com/studio/run/device))
lists it, and many distributions ship it in an `android-udev` or
`android-tools` package. That rule belongs to `adb`, not to libadbhid.

### Release baseline

Linux release archives are built on Ubuntu 22.04 and require at most glibc
2.35. The release workflow runs `readelf --version-info --wide` over every
shared library it ships and fails if any `GLIBC_*` requirement is newer than
`GLIBC_2.35` or not numeric. These archives are not musl or generic-Linux
builds; musl is built and tested in CI only.

### ThreadSanitizer {#threadsanitizer}

Linux builds with GCC 12 or newer, or Clang, can enable ThreadSanitizer:

```sh
cmake --preset tsan
cmake --build --preset tsan
ctest --preset tsan
```

The preset sets `ADBHID_TSAN=ON`, uses a `RelWithDebInfo` build, and runs tests
with `TSAN_OPTIONS=halt_on_error=1`. CMake rejects `ADBHID_TSAN` on non-Linux
hosts, with other compilers, with GCC 11 or older, and together with
`ADBHID_SANITIZE` or `ADBHID_BUILD_FUZZ`. GCC 11 is rejected because of a false
condition-variable report
([GCC bug 101978](https://gcc.gnu.org/bugzilla/show_bug.cgi?id=101978)); CI
uses GCC 12 with every report enabled. This is a host concurrency check, not
a release configuration.

## Windows {#windows}

The adb server listens on the loopback address on Windows too, and the library
connects to it with Winsock (`WSAPoll` for the waits). What Windows adds is the
driver: the server lists a phone only when Windows has a working adb driver for
it. Google's [USB driver](https://developer.android.com/studio/run/win-usb) covers
Google devices; other makers ship their own. Check with `adb devices` before
blaming the library.

Release archives for Windows are built with MSVC and carry `adbhid.dll`, its import
library and the headers. The agent files are embedded in the DLL, so nothing else
has to be copied. Results from the Windows runner come from CI only
([VERIFICATION.md](VERIFICATION.md)); the library has not been run against a phone from Windows.

## macOS

`adb` comes from Platform-Tools (or Homebrew's `android-platform-tools`), and
needs no driver. The library uses POSIX sockets and `poll(2)`. macOS archives are
built for ARM64 and x86-64 on GitHub's macOS runners; results from them are CI-only too.

## Other platforms

Anything with a C++20 compiler and BSD-style sockets should build: `net.cpp` is
the only file that touches them, and it needs `socket`, `connect`, `poll`,
`send`, `recv` and a socket pair for the wake-up. Without an adb server on that
platform the library has nothing to talk to, so the first question is whether
Platform-Tools exist there.

## Wireless debugging

Android 11 and later can attach over Wi-Fi (`adb pair`, `adb connect`;
[Android's guide](https://developer.android.com/tools/adb#connect-to-a-device-over-wi-fi)).
The server then lists the phone in `adb devices` like a cabled one, and libadbhid
does not care which it is. Whether the extra latency matters is [not measured](LATENCY.md#not-measured).

## Devices without uhid access {#devices-without-uhid-access}

`adbhid_device_open` returns `ADBHID_ERR_NO_UHID` when the agent could not open
`/dev/uhid`; the library's `transport_status` is the `errno` (`EACCES` for a
permission, `ENOENT` when the node does not exist). Check on the phone:

```sh
adb shell ls -lZ /dev/uhid     # owner, group, SELinux label
adb shell id                   # groups of the shell user
```

On the tablet tested, the shell user could open it. Whether a given build allows it
depends on the maker's SELinux policy and the kernel config (`CONFIG_UHID`); a
phone without either cannot be used by this library, and no workaround from the
library's side exists: `adb root` (on builds that allow it) or a different
transport are outside what it does.

## New Android targets

A target is added to [TARGET_MATRIX.md](TARGET_MATRIX.md) only after a run on the
device: `adbhid_verify_*` from [QUICKSTART.md](QUICKSTART.md) plus
`adb shell dumpsys input` for the device's `IsExternal` value. Do not copy another
device's result. If the agent fails to start on an ABI, build it with the NDK for
that ABI ([BUILDING.md](BUILDING.md#the-agent)) and report the exit code, which
`adbhid_device_open` returns as the native status of `ADBHID_ERR_AGENT_EXEC`.
