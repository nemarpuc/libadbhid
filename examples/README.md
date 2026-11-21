# Compiling these examples

These commands build the examples against an extracted release archive. If a
command fails as written, please open an issue.

## C examples

All C examples link against `libadbhid`, which is written in C++ internally.
Each release archive carries both the static library (`lib/libadbhid_static.a`)
and the shared one. The commands below link the static library, which still
needs the C++ standard library at link time, so every command includes
`-lstdc++`. Forgetting
it produces `undefined reference to std::...` linker errors.

Run the commands from the package root (the directory that holds `include/`
and `lib/`). In a release archive the examples are installed under
`share/doc/libadbhid/examples/`:

```sh
EX=share/doc/libadbhid/examples

# One example per HID profile kind. None of these opens a device; each builds a
# complete Spec, prints the descriptor it produced, and then prints the exact
# call sequence that would send that profile to a real phone.
cc -std=c17 -O2 -Iinclude $EX/c/profiles/keyboard.c    lib/libadbhid_static.a -lstdc++ -lpthread -o keyboard
cc -std=c17 -O2 -Iinclude $EX/c/profiles/mouse.c       lib/libadbhid_static.a -lstdc++ -lpthread -o mouse
cc -std=c17 -O2 -Iinclude $EX/c/profiles/toggle.c      lib/libadbhid_static.a -lstdc++ -lpthread -o toggle
cc -std=c17 -O2 -Iinclude $EX/c/profiles/gamepad.c     lib/libadbhid_static.a -lstdc++ -lpthread -o gamepad
cc -std=c17 -O2 -Iinclude $EX/c/profiles/touchscreen.c lib/libadbhid_static.a -lstdc++ -lpthread -o touchscreen
cc -std=c17 -O2 -Iinclude $EX/c/profiles/touchpad.c    lib/libadbhid_static.a -lstdc++ -lpthread -o touchpad
cc -std=c17 -O2 -Iinclude $EX/c/profiles/pen.c         lib/libadbhid_static.a -lstdc++ -lpthread -o pen
cc -std=c17 -O2 -Iinclude $EX/c/profiles/digitizer.c   lib/libadbhid_static.a -lstdc++ -lpthread -o digitizer
cc -std=c17 -O2 -Iinclude $EX/c/profiles/keyboard_battery.c lib/libadbhid_static.a -lstdc++ -lpthread -o keyboard_battery
cc -std=c17 -O2 -Iinclude $EX/c/profiles/raw.c         lib/libadbhid_static.a -lstdc++ -lpthread -o raw

# The full discovery-to-teardown lifecycle example. Opens a real device if one
# is connected.
cc -std=c17 -O2 -Iinclude $EX/c/multi_profile.c lib/libadbhid_static.a -lstdc++ -lpthread -o multi_profile

# Programs to watch on a real phone (docs/QUICKSTART.md has the walkthrough).
# The ones that use math.h also need -lm.
cc -std=c17 -O2 -Iinclude $EX/c/verify/verify_keyboard.c lib/libadbhid_static.a -lstdc++ -lpthread -o verify_keyboard
cc -std=c17 -O2 -Iinclude $EX/c/verify/verify_touch.c    lib/libadbhid_static.a -lstdc++ -lpthread -lm -o verify_touch
cc -std=c17 -O2 -Iinclude $EX/c/verify/verify_mouse.c    lib/libadbhid_static.a -lstdc++ -lpthread -lm -o verify_mouse
cc -std=c17 -O2 -Iinclude $EX/c/verify/verify_toggle.c   lib/libadbhid_static.a -lstdc++ -lpthread -o verify_toggle
cc -std=c17 -O2 -Iinclude $EX/c/verify/verify_all.c      lib/libadbhid_static.a -lstdc++ -lpthread -lm -o verify_all
cc -std=c17 -O2 -Iinclude $EX/c/verify/```

## C++ example

`examples/cpp/multitouch_gesture.cpp` includes `adbhid.hpp` (C++20) and opens the first device
the adb server lists:

```sh
EX=share/doc/libadbhid/examples
c++ -std=c++20 -O2 -Iinclude $EX/cpp/multitouch_gesture.cpp lib/libadbhid_static.a -lpthread -o multitouch_gesture
```

With CMake, `examples/CMakeLists.txt` builds every example against an installed package
(`find_package(adbhid REQUIRED)`), or from a source checkout with `-DADBHID_BUILD_EXAMPLES=ON`.

To link the **shared** library from the same archive instead (`lib/libadbhid.so`,
`lib/libadbhid.dylib`, or `adbhid.dll`), replace `lib/libadbhid_static.a` with
`-Llib -ladbhid` in every command above and add `-Wl,-rpath,'$ORIGIN/lib'` so the programs find it at run time
(on Windows keep the `.dll` files next to the `.exe`).

`PKG_CONFIG_LIBDIR=lib/pkgconfig pkg-config --static --libs adbhid-static`
prints the flags from the archive's own metadata. See `docs/PORTING.md` for
platform-specific notes.

## Python, Rust, and C# examples

Each has an enumerate-only program: `examples/python/enumerate.py`,
`examples/csharp/Enumerate.csproj`, and the Rust one at
`bindings/rust/adbhid-sys/examples/enumerate.rs`. The `.csproj` and
`Cargo.toml` name the exact dependency versions they were written against. `docs/EXAMPLES.md` in this
package explains what each example demonstrates.

`examples/python/keyboard.py LIBADBHID_PATH`, `examples/csharp/Keyboard/Keyboard.csproj` and, in a
source checkout, `bindings/rust/adbhid/examples/keyboard_owned.rs` open the one device adb lists
(`keyboard_raw.py`, `examples/csharp/KeyboardRaw` and `bindings/rust/adbhid-sys/examples/keyboard.rs`
are the same programs with every call and value spelled out),
register a keyboard and press the letter `a` once. Open a text field on the phone first. The Python
and C# ones turn a failed call into an exception with the library's reason (`adbhid.check`,
`AdbHidException.Check`); the Rust one does the same in a small function of its own. CI builds
them; no phone is attached there, so they have not been run against one.
