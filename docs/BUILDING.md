# Building and Installing

This page covers compiler and dependency requirements, CMake options and
presets, running the unit and `sim` test suites, sanitizers, coverage, fuzzing,
and consuming an installed `libadbhid` package from CMake, `pkg-config`, or
standalone compiler commands.

For a first run on a physical Android phone (adb, USB debugging, and the
human-observable verification programs), see [QUICKSTART.md](QUICKSTART.md). For
prebuilt binary archives, see [RELEASES.md](RELEASES.md).

## Requirements

- **C++20 compiler and C99 compiler** (GCC, Clang, or MSVC). The library
  implementation is C++20; the public header `include/adbhid.h` and C examples
  compile as C99/C17 and C++20.
- **CMake 3.20 or later.**
- **No third-party library.** The library talks to the adb server over a plain TCP
  socket (POSIX sockets, or Winsock on Windows) and needs only the C++ standard
  library and threads.
- **The Android NDK** (r27 or later is what CI uses) to build the agent that is
  pushed to the phone ([The agent](#the-agent)). Without it the library still builds
  and its tests run, but it has no agent to push.
- **`adb`** at run time, not at build time ([QUICKSTART.md](QUICKSTART.md#1-install-adb)).

## The agent {#the-agent}

`agent/main.c` is the program that runs on the phone: it reads frames from its standard
input, creates uhid devices and writes reports to `/dev/uhid` ([PROTOCOL.md](PROTOCOL.md)).
It is one C file with no dependency beyond bionic, built once per Android ABI with the
NDK's toolchain file (the `ANDROID_PLATFORM` is a floor of API 26 for the build; the
library itself needs Android 7 on the phone):

```sh
export ANDROID_NDK=/path/to/android-ndk-r27c
for abi in arm64-v8a armeabi-v7a x86_64 x86; do
  cmake -S agent -B build/agent-$abi \
        -DCMAKE_TOOLCHAIN_FILE=$ANDROID_NDK/build/cmake/android.toolchain.cmake \
        -DANDROID_ABI=$abi -DANDROID_PLATFORM=android-26 -DCMAKE_BUILD_TYPE=MinSizeRel
  cmake --build build/agent-$abi
  mkdir -p build/agents/$abi && cp build/agent-$abi/adbhid_agent build/agents/$abi/
done
cmake -S . -B build -DADBHID_AGENT_DIR=$PWD/build/agents
```

`ADBHID_AGENT_DIR` holds one `<abi>/adbhid_agent` file per ABI to embed. At build time
`tools/proto/embed_agents.py` turns them into a table in the library; the first 16 hex
digits of each file's SHA-256 become part of its name on the phone, so a changed agent is
always pushed and two library versions never share a file. Embed only the ABIs you need.
A build with `ADBHID_BUILD_TESTS=ON` and no agent directory embeds a placeholder that only
the fake adb server accepts.

The agent also builds for the computer you are on (`cmake -S agent -B build/agent-host`),
which is how `tests/agent/test_agent.py` runs it against a fake uhid socket (the
`adbhid.agent` test, Linux only).

## CMake options

Every project-specific CMake option is declared in `CMakeLists.txt`:

| Option | Default | Effect |
| --- | --- | --- |
| `ADBHID_WERROR` | `ON` | Treat compiler warnings as errors (`/WX` on MSVC, `-Werror` on GCC and Clang). Turn `OFF` when testing with a newer compiler that adds warnings not yet in CI. |
| `ADBHID_BUILD_SHARED` | `ON` | Build the shared library (`adbhid` target: `libadbhid.so`, `libadbhid.dylib`, or `adbhid.dll`). |
| `ADBHID_BUILD_STATIC` | `ON` | Build the static archive (`adbhid_static` target: `libadbhid_static.a` or `adbhid_static.lib`). At least one of `ADBHID_BUILD_SHARED` or `ADBHID_BUILD_STATIC` must be `ON`. |
| `ADBHID_BUILD_TESTS` | `OFF` | Build the unit, `sim`, agent and ABI verification executables and register CTest targets. Uses the placeholder agent unless `ADBHID_AGENT_DIR` is set. |
| `ADBHID_BUILD_EXAMPLES` | `OFF` | Build the C and C++ example programs under `examples/` (into `<build>/examples/`; on Windows next to `adbhid.dll`). |
| `ADBHID_BUILD_FUZZ` | `OFF` | Build the Clang libFuzzer targets `adbhid_fuzz_descriptor` and `adbhid_fuzz_wire`. Requires Clang and cannot be combined with `ADBHID_COVERAGE`. |
| `ADBHID_SANITIZE` | `OFF` | Enable AddressSanitizer and UndefinedBehaviorSanitizer (`-fsanitize=address,undefined -fno-omit-frame-pointer`). GCC and Clang only: with MSVC the option adds no flag. Mutually exclusive with `ADBHID_TSAN` and `ADBHID_COVERAGE`. |
| `ADBHID_TSAN` | `OFF` | Enable ThreadSanitizer (`-fsanitize=thread -fno-omit-frame-pointer`). Linux only, with GCC 12 or later or Clang. Mutually exclusive with `ADBHID_SANITIZE`, `ADBHID_COVERAGE`, and `ADBHID_BUILD_FUZZ`. |
| `ADBHID_CHECK_SERIALIZATION` | `OFF` | Abort the process with the offending and active call names if two threads enter the same `adbhid_context` serialization domain concurrently (see [ARCHITECTURE.md](ARCHITECTURE.md#checking-the-serialization-rule)). |
| `ADBHID_AGENT_DIR` | empty | A directory with one `<abi>/adbhid_agent` per Android ABI to embed ([The agent](#the-agent)). Empty embeds none. |
| `ADBHID_TEST_AGENT` | `OFF` | Embed a placeholder agent for tests; forced on by `ADBHID_BUILD_TESTS` when no agent directory is given. |
| `ADBHID_COVERAGE` | `OFF` | Instrument targets for `gcov` (`--coverage -O0 -fprofile-update=atomic` on GCC/Clang). Mutually exclusive with `ADBHID_SANITIZE`, `ADBHID_TSAN`, and `ADBHID_BUILD_FUZZ`. |

## CMake presets

`CMakePresets.json` defines four configure, build, and test presets:

| Preset | Build directory | Key flags | Purpose |
| --- | --- | --- | --- |
| `dev` | `build/dev` | `Debug`, `-DADBHID_BUILD_TESTS=ON`, `-DADBHID_BUILD_EXAMPLES=ON`, `-DADBHID_CHECK_SERIALIZATION=ON` | Fast local development and the full unit, `sim` and agent test suite with no phone. |
| `release` | `build/release` | `Release`, `-DADBHID_BUILD_TESTS=OFF` (the other options keep their defaults: no examples) | Shared and static libraries; set `ADBHID_AGENT_DIR` for a usable build. |
| `tsan` | `build/tsan` | `RelWithDebInfo`, `-DADBHID_BUILD_TESTS=ON`, `-DADBHID_BUILD_EXAMPLES=ON`, `-DADBHID_TSAN=ON` | ThreadSanitizer verification of internal-thread mode and teardown. |
| `coverage` | `build/coverage` | `Debug`, `-DADBHID_CHECK_SERIALIZATION=ON`, `-DADBHID_COVERAGE=ON`, `-DADBHID_BUILD_EXAMPLES=OFF` | Line and branch coverage measurement over `src/` with `gcovr`. |

### Release build

```sh
cmake --preset release
cmake --build --preset release
sudo cmake --install build/release --prefix /usr/local
```

Or without presets:

```sh
cmake -S . -B build/release \
  -DCMAKE_BUILD_TYPE=Release \
  -DADBHID_AGENT_DIR=$PWD/build/agents
cmake --build build/release
```

### Development build and tests (fake adb server)

```sh
cmake --preset dev
cmake --build --preset dev
ctest --preset dev --output-on-failure
```

The `sim` suite runs the library against `tests/fake_adbd`, a fake adb server with a fake
agent in it, so nothing touches a phone. To run individual suites in `adbhid_tests`
(`item_writer`, `profiles`, `spec_options`, `raw_descriptor`, `hid_layer`, `sim_adb`):

```sh
./build/dev/adbhid_tests
./build/dev/adbhid_tests profiles spec_options
```

## Sanitizers, ThreadSanitizer, coverage, and fuzzing

### AddressSanitizer and UndefinedBehaviorSanitizer

```sh
cmake -S . -B build/asan -G Ninja \
  -DCMAKE_BUILD_TYPE=Debug \
  -DADBHID_BUILD_TESTS=ON \
  -DADBHID_CHECK_SERIALIZATION=ON \
  -DADBHID_SANITIZE=ON
cmake --build build/asan
ctest --test-dir build/asan --output-on-failure
```

### ThreadSanitizer

```sh
cmake --preset tsan
cmake --build --preset tsan
TSAN_OPTIONS="halt_on_error=1" ctest --preset tsan --output-on-failure
```

See [PORTING.md](PORTING.md#threadsanitizer) for the Linux `vm.mmap_rnd_bits`
workaround when TSan fails at startup under 32-bit ASLR entropy.

### Coverage (`ADBHID_COVERAGE`)

```sh
cmake --preset coverage
cmake --build --preset coverage
ctest --preset coverage --output-on-failure
gcovr --root . --object-directory build/coverage --filter 'src/' \
  --exclude-throw-branches --exclude-unreachable-branches \
  --print-summary --fail-under-line 75 --fail-under-branch 55
```

See [VERIFICATION.md](VERIFICATION.md#coverage) and
[tests/README.md](../tests/README.md#tests) for what the coverage gate checks and
what is deliberately left out.

### Fuzzing (`ADBHID_BUILD_FUZZ`)

With Clang:

```sh
cmake -S . -B build/fuzz -G Ninja \
  -DCMAKE_BUILD_TYPE=RelWithDebInfo \
  -DCMAKE_C_COMPILER=clang \
  -DCMAKE_CXX_COMPILER=clang++ \
  -DADBHID_BUILD_SHARED=OFF \
  -DADBHID_BUILD_STATIC=ON \
  -DADBHID_BUILD_TESTS=OFF \
  -DADBHID_BUILD_EXAMPLES=OFF \
  -DADBHID_BUILD_FUZZ=ON \
  -DADBHID_SANITIZE=ON
cmake --build build/fuzz --target adbhid_fuzz_descriptor adbhid_fuzz_wire
./build/fuzz/adbhid_fuzz_descriptor -runs=10000 -max_len=4096 -timeout=5
./build/fuzz/adbhid_fuzz_wire -runs=10000 -max_len=4096 -timeout=5
```

## Using the installed package

### CMake (`find_package`)

An installed tree or unpacked release archive provides the `adbhid` CMake
package under `lib/cmake/adbhid/` with two optional components, `shared` and
`static`:

```cmake
find_package(adbhid 0.1 CONFIG REQUIRED COMPONENTS shared)
target_link_libraries(your_c_target PRIVATE adbhid::adbhid)
target_link_libraries(your_cpp_target PRIVATE adbhid::cpp)
```

For static linking of `libadbhid`:

```cmake
find_package(adbhid 0.1 CONFIG REQUIRED COMPONENTS static)
target_link_libraries(your_c_target PRIVATE adbhid::adbhid_static)
target_link_libraries(your_cpp_target PRIVATE adbhid::cpp_static)
```

- If no `COMPONENTS` are listed, `adbhid-config.cmake` loads `shared` when
  present and falls back to `static`.
- While the major version is `0`, `adbhid-config-version.cmake` requires the
  same `0.minor` line (`0.1.x` satisfies `0.1`, not `0.2`).
- Point CMake at an unpacked release archive with
  `-DCMAKE_PREFIX_PATH=/path/to/unpacked/archive`.

### `pkg-config`

Both `adbhid.pc` (shared) and `adbhid-static.pc` (static) are installed under
`lib/pkgconfig/` and use prefix-relative paths so an unpacked archive works from
any directory:

```sh
# Shared library
cc -std=c17 your_app.c \
  $(PKG_CONFIG_PATH=/path/to/archive/lib/pkgconfig pkg-config --cflags --libs adbhid) \
  -o your_app

# Static library (links libadbhid_static.a)
cc -std=c17 your_app.c \
  $(PKG_CONFIG_PATH=/path/to/archive/lib/pkgconfig pkg-config --static --cflags --libs adbhid-static) \
  -o your_app
```

### Building the bundled examples standalone

`examples/CMakeLists.txt` can be configured as a top-level project against an
installed package or unpacked release archive:

```sh
cmake -S examples -B build/examples \
  -DCMAKE_PREFIX_PATH=/path/to/unpacked/archive
cmake --build build/examples
```

### `vcpkg` {#vcpkg}

There is no `libadbhid` port in the public `vcpkg` registry. The repository's root
`vcpkg.json` manifest declares no dependency, since the library needs none.

## Language bindings

- **Python** ([bindings/python/](../bindings/python)): pure `ctypes` package
  (`adbhid`). Pass the path of `libadbhid.so`, `libadbhid.dylib`, or
  `adbhid.dll` to `adbhid.load(path)`; the package looks for no library by
  itself. Build a wheel with
  `python3 -m build --wheel bindings/python`.
- **C#** ([bindings/csharp/AdbHid/](../bindings/csharp/AdbHid)): .NET 8 P/Invoke
  binding (`AdbHid`). Pack with
  `dotnet pack bindings/csharp/AdbHid/AdbHid.csproj -c Release`.
- **Rust** ([bindings/rust/](../bindings/rust)): workspace with the raw FFI
  crate (`adbhid-sys`) and safe wrapper crate (`adbhid`). Set `ADBHID_LIB_DIR`
  to the directory that holds the library before running `cargo build` or
  `cargo test` (`bindings/rust/adbhid-sys/build.rs`).

The binding tests that open a device run against `tests/fake_adbd/fake_adbd.py`, a stand-alone
fake adb server: set `ADBHID_FAKE_ADBD` to its path (Python and Rust also need `ADBHID_LIBRARY`
and `ADBHID_LIB_DIR`; CI shows the exact commands).

The FFI declarations and ABI layout tests are generated from
[include/adbhid.h](../include/adbhid.h) by `tools/bindings/generate.py`. Verify
that the checked-in bindings match the header with:

```sh
python3 tools/bindings/generate.py --check
```
