# Verification

This page documents what is verified in `libadbhid`, which verification layer
covers each feature, the exact hardware-verification status, the coverage
floors, and known platform-specific open items.

For how to run and extend the test suites, see
[tests/README.md](../tests/README.md#tests). For running the checks on a
physical phone, see [QUICKSTART.md](QUICKSTART.md#4-run-the-programs-made-to-be-watched)
and [TARGET_MATRIX.md](TARGET_MATRIX.md).

## Verification layers

`libadbhid` separates verification into four layers plus static ABI and packaging gates:

1. **`unit` (`tests/unit/`, CTest `adbhid.unit`).** Pure in-memory components that do not touch a
   socket: HID 1.11 short-item encoding (`ItemWriter`), profile descriptor generation and layout
   (`DescriptorBuilder`), every option field of every profile (`spec_options`), raw descriptor parsing and
   report-table matching (`raw_descriptor`), the joining rules of shared registrations (`hid_layer`), and
   report state serialization.
2. **`sim` (`tests/sim/`, CTest `adbhid.sim`).** Drives the whole public C ABI and `src/transport/` against
   the fake adb server in `tests/fake_adbd/`, which answers the smart-socket services, `shell,v2:` and
   `sync:` and plays the agent. It checks discovery, opening (agent push, `HELLO`, version and uhid errors),
   registrations (`RULE` and `CREATE` frames, replacement order, rollback), report frames, output events and
   their queue limit, the sticky loss of a device, and close.
3. **`agent` (`tests/agent/`, CTest `adbhid.agent`).** The real `agent/main.c`, compiled for the host
   (`adbhid_agent_host`), against a Python stand-in for `/dev/uhid`: frame decoding, `UHID_CREATE2` and
   `UHID_INPUT2` contents, `GET_REPORT` answers, output events, and cleanup at end of input.
4. **`hw` (`examples/c/verify/`).** Manual runs against a physical Android phone. Only a real phone tests
   adbd, the kernel's `uhid` and HID core, Android's `EventHub` / `InputReader` classification and `.kl` /
   `.idc` rules, and physical timing.

## Feature verification matrix

The `hw` layer has no per-feature column: what ran on a phone is recorded only in
[TARGET_MATRIX.md](TARGET_MATRIX.md), summarized under [Hardware verification status](#hardware-verification-status).

| Feature / area | `unit` (`tests/unit/`) | `sim` / `agent` |
| --- | --- | --- |
| HID 1.11 short-item encoding (`ItemWriter`) | `test_item_writer.cpp` (`item_writer`), `fuzz_descriptor.cpp` | Through all profile tests |
| Generated descriptor structure & golden bytes | `test_profiles.cpp`, `tests/golden/*.hex` (`adbhid.golden-descriptors`), `hid-tools` CI gate | `test_adb.cpp` |
| Profile option validation | `test_spec_options.cpp` (`spec_options`), `symbol_lint.py` zeroed-struct gate | `test_adb.cpp`, `test_api_arguments.cpp`, `test_report_state.cpp` |
| Keyboard, Mouse, Touchscreen, Touchpad, Pen, Digitizer, Gamepad, Toggle profiles | `test_profiles_*.cpp` (`profiles`) and their `.hex` goldens | `test_adb.cpp` (report frames), `test_neutral_close.cpp`, `test_report_state.cpp` |
| Battery report | `test_profiles_battery.cpp`, `keyboard-battery.hex` | `test_lifecycle.cpp` |
| Validated raw descriptor | `test_raw_validator.cpp` (`raw_descriptor`), `test_profiles_raw.cpp`, `raw-validated.hex`, `fuzz_descriptor.cpp` | `test_adb.cpp`, `test_lifecycle.cpp` |
| Discovery (`host:devices-l`) and states (`unauthorized`, `offline`) | — | `test_adb.cpp` |
| Device open: transport selection, abilist, agent push (`sync:`), `HELLO` checks | — | `test_adb.cpp`; the agent's side in `adbhid.agent` |
| Registration: `RULE`, `CREATE`, `DESTROY`, replacement and rollback | `test_hid_layer.cpp` (`hid_layer`) | `test_adb.cpp`, `test_lifecycle.cpp` |
| Report submission, refusal and half-written packets | — | `test_adb.cpp`, `test_lifecycle.cpp` |
| Output events and `GET_REPORT` | — | `test_adb.cpp`, `adbhid.agent` |
| Event modes, teardown and the graveyard | — | `test_adb.cpp`, `test_lifecycle.cpp`, `test_allocation_failure.cpp` |
| Frames and replies from the adb server and the agent | `fuzz_wire.cpp` | `test_adb.cpp` |
| Public C ABI, C++ header & bindings (Python, C#, Rust) | `test_c_abi.c` (`adbhid.c-abi`), `test_cpp_wrapper.cpp` (`adbhid.cpp-wrapper`), `check_abi_golden.py` (`adbhid.abi-layout-oracle`), `symbol_lint.py`, `bindings/*/tests` (against `tests/fake_adbd/fake_adbd.py`) | `bindings/rust/adbhid-sys/examples/enumerate.rs` |
| CMake package, `pkg-config` & release archives | `tests/cmake/*`, `tests/release/test_release_tools.py` | `tools/release/consumer` |

Not covered yet: a fuzz target for the agent's own frame parser, and a test lane that runs the library against
a real phone in CI.

## Hardware verification status {#hardware-verification-status}

See [TARGET_MATRIX.md](TARGET_MATRIX.md#recorded-results). In short: on one Samsung Galaxy Tab S11
(Android 16) the agent built with the NDK ran from `/data/local/tmp` through `shell,v2:`, created a uhid
keyboard, and Android reported it as external for `bus` 3 and as built-in for `bus` 0x18. No profile has been
run through the complete library on a phone yet, and no result exists for Windows, macOS or AArch64 hosts.

## Coverage {#coverage}

The `Coverage` CI job builds the library and test suites with `-DADBHID_COVERAGE=ON`
(`--coverage -O0 -fprofile-update=atomic`), runs CTest, and checks `src/` with `gcovr`. The CI gate
enforces a floor of **84% of lines** and **72% of branches** across `src/`
(`--exclude-throw-branches --exclude-unreachable-branches`), set just below what the suites reach.

To reproduce the coverage report locally (requires GCC or Clang and `gcovr`):

```sh
cmake --preset coverage
cmake --build --preset coverage
ctest --preset coverage --output-on-failure
mkdir -p build/coverage/coverage
gcovr --root . --object-directory build/coverage --filter 'src/' \
  --exclude-throw-branches --exclude-unreachable-branches \
  --txt build/coverage/coverage/coverage.txt \
  --html-details build/coverage/coverage/index.html \
  --print-summary --fail-under-line 84 --fail-under-branch 72
```

Uncovered lines are listed in [tests/README.md](../tests/README.md#coverage).

## Known platform differences {#known-platform-differences}

The library's tests run on the Linux, macOS and Windows CI runners (the agent test on Linux only). What is switched
off on a platform is listed in [tests/README.md](../tests/README.md#known-platform-differences) with the test name.
