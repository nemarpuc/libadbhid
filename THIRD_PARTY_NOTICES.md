# Third-party notices

`libadbhid` has no third-party code in its library, its agent, or its release
archives. This file lists what it relies on at build and test time and what it
cites, so nothing is left implicit.

## Used, not distributed

| Component | Used for | License | Where it is used |
|---|---|---|---|
| Android Debug Bridge (`adb`, Google) | The server the library connects to; run by the user, never bundled | Apache-2.0 | Run time, on the user's computer |
| Android NDK (Google) | Builds the agent for `arm64-v8a`, `armeabi-v7a`, `x86_64` and `x86` | Apache-2.0 and the licenses in the NDK's `NOTICE` | Build time, in CI and for a source build |
| Linux `uhid` | The kernel interface the agent writes to | GPL-2.0 (kernel); the user-space API header is `GPL-2.0 WITH Linux-syscall-note` | Run time, on the phone; no kernel source is copied |
| gcovr, hid-tools, clang-format, clang-tidy, CMake, Ninja | Tests and checks | Each under its own license | CI only |

No kernel, adb, or NDK source text is copied into this repository. The structure layouts the agent uses for
`UHID_CREATE2`, `UHID_INPUT2` and the other uhid events are written from the documented interface
(`Documentation/hid/uhid.rst`, `include/uapi/linux/uhid.h`), which is the way user space is meant to use it.

## Test doubles

`tests/fake_adbd/` is an independently written fake of the adb server's smart-socket, `shell,v2:` and `sync:`
services, used only by the tests. It implements the documented protocols
([adb `OVERVIEW.TXT`, `SERVICES.TXT`, `SYNC.TXT`](https://android.googlesource.com/platform/packages/modules/adb/+/refs/heads/main/));
no adb implementation source is copied.

## License of this project

Every tracked C, C++, Python, C#, Rust, and shell source file carries an `SPDX-License-Identifier: MIT` tag and copyright
line, enforced by `tools/check_license_headers.py`. The SPDX 2.3 document shipped with each release states
`licenseConcluded`, `licenseInfoInFiles`, and `copyrightText` for every packaged file individually.

No cited USB-IF, Android, Linux, Microsoft, or GitHub protocol/platform source text is incorporated into the compiled
libadbhid binary or the agent. The official documents and source repositories are cited as evidence in `docs/`.
