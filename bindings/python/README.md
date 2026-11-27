# adbhid Python binding

This wheel contains only Python code: the literal `ctypes` declarations of the libadbhid C ABI
(`adbhid.native`), the values of the C `adbhid_*_init` functions (`adbhid.initial`) and owning objects
(`adbhid.Session`). It deliberately
contains no `.so`, `.dll`, `.dylib`, or other native binary. Install the
matching libadbhid shared distribution separately, then pass its exact path to `adbhid.load(path)` or
`adbhid.Session(path)`. The binding never guesses a native-library path.

```python
import adbhid

# The adb server (`adb start-server`) listens on 127.0.0.1:5037; the phone has USB debugging on.
with adbhid.Session("/path/to/libadbhid.so") as session:
    keyboard = session.open_only().keyboard()   # the one device adb lists; any other count is an error
    keyboard.tap(0x04)                          # key down, send, key up, send
```

- **Raw layer.** A `ctypes` structure created without positional arguments has only `struct_size` set;
  every other field is zero. `adbhid.native` chooses nothing.
- **Initial values.** `adbhid.initial.device_options()` and its siblings return the structure with the
  values of the C `adbhid_*_init` function of the same name (`docs/API.md` lists them); a keyword
  argument replaces one field. A test compares them byte for byte with the compiled C initializers.
- **Owning objects.** `Session`, its `Device` and their `Node`s release what they opened in reverse
  order. `open_only()` refuses unless the adb server lists exactly one device; with several, use
  `discover()` and `open(index)`. Every object has `.raw`, the `ctypes` handle, to drop to the raw calls.
  A Node is a uhid device on the phone: `device.keyboard(name=..., bus=...)` sets what Android sees.
  Bus 3 (`BUS_USB`, the default) makes it an external keyboard; `bus=0x18` makes it built-in
  (`docs/PROTOCOL.md`). `node.poll_event()` returns LED and rumble events from the phone; `on_event=` in `open` takes them as they arrive instead.
  Calls are not thread-safe: the application serializes calls on a Context.

The Python package version and the native libadbhid version must match; `Session` checks it at load.
Complete native archives, dependency notices, and SPDX documents are published with the corresponding
GitHub Release.

`adbhid.check(library, result)` returns `result` when it is `ADBHID_OK` and
otherwise raises `adbhid.Error` carrying the result's name and the `field` and
`reason` of the library's last error. Call it right after the call; a result you
expect (for example `ADBHID_CLOSE_PENDING`) is compared by hand instead.
