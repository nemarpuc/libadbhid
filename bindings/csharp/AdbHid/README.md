# AdbHid .NET binding

This NuGet package contains only managed code: the literal P/Invoke declarations of the
libadbhid C ABI (`Native`), the values of the C `adbhid_*_init` functions (the `Init()` methods) and
owning objects (`AdbSession`). It does not contain `adbhid.dll`, `libadbhid.so` or
other native runtime assets. Install the matching libadbhid shared distribution
separately and make it available to the .NET native-library loader under the
name `adbhid`.

```csharp
using var session = new AdbSession();
var keyboard = session.OpenOnly().Keyboard();   // the one device adb lists (127.0.0.1:5037); any other count throws
keyboard.Tap(0x04);                             // key down, send, key up, send
```

- **Raw layer.** `Native` chooses nothing. The generated `Init()` of a structure the C initializer
  fills only with `struct_size` (for example `NodePlacement`) returns a zeroed structure with
  `StructSize` set.
- **Initial values.** `Init()` of `ContextOptions`, `DeviceOptions`
  and the profile options returns the values of the C `adbhid_*_init` function of
  the same name (`docs/API.md` lists them); a test compares them byte for byte with the compiled C
  initializers. Set a field to change it.
- **Owning objects.** `AdbSession`, `AdbDevice` and the node classes release what they opened in
  reverse order on `Dispose`. `OpenOnly()` throws unless the adb server lists exactly one device; with
  several, use `Discover()` and `Open(index)`. A Node is a uhid device on the phone:
  `Keyboard(identity: new NodeIdentity("name", Bus: 0x18))` sets what Android sees (bus 3 is
  external, 0x18 built-in; `docs/PROTOCOL.md`), and `PollEvent()` returns LED and rumble events (`onEvent:` in `Open` takes them as they arrive instead). Calls are not thread-safe: the
  application serializes calls on a Context. `Handle` gives the raw handle for `Native` calls.

The NuGet package version and native libadbhid version must match; `AdbSession` checks it. Complete
native archives, dependency notices, and SPDX documents are published with the corresponding
GitHub Release. A required field left zero is refused with `Result.UnsetField`.

## Callback lifetime

`ContextOptions.LogSink` holds a native function pointer, typically obtained
with `Marshal.GetFunctionPointerForDelegate(sink)`. The garbage collector does
not know that native code still uses it: keep the `LogSink` delegate instance
referenced, for example in a field, until `ContextDestroy` has returned, or a
later log call may run freed code and crash the process.

## Failed calls

`AdbHidException.Check(result)` does nothing for `Result.Ok` and otherwise throws
with the result and the `Field` and `Reason` of the library's last error. Call
it right after the call that returned `result`.
