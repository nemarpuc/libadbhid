# Tests

libadbhid is tested in four layers:

| Layer | Runs against | Where | What it can show |
|---|---|---|---|
| **unit** | nothing but memory | `unit/` | Descriptor bytes, field layouts, option validation and profile state, with no transport at all. |
| **sim** | the fake adb server in `fake_adbd/` | `sim/` | The exact adb conversation (`host:transport`, `shell,v2:`, `sync:`) and the frames the library sends and reads, error paths, threading and teardown, deterministically. |
| **agent** | a Python stand-in for `/dev/uhid` | `agent/` | That the real agent turns frames into the right uhid events. Linux only. |
| **hw** | a real Android phone | `examples/c/verify/` | That Android accepts the reports and delivers them as input. Manual; not run by ctest or CI. |

Every unit, sim and agent test is a ctest test, built when `ADBHID_BUILD_TESTS=ON`. No test needs a phone or an
`adb` program: the library connects to the fake server on a loopback port.

## Directories

| Directory | Why it exists |
|---|---|
| `unit/` | The `adbhid_tests` runner (`test_main.cpp`) and the unit suites: HID item encoding (`test_item_writer.cpp`), the raw-descriptor validator (`test_raw_validator.cpp`), the joining rules (`test_hid_layer.cpp`), one file per profile (`test_profiles_<profile>.cpp`, sharing `profile_support.hpp`) and every Spec option field (`test_spec_options.cpp`). |
| `sim/` | The sim suites linked into the same `adbhid_tests` runner: the adb conversation and frames (`test_adb.cpp`), every entry point's refusals and the log sink (`test_api_arguments.cpp`), what the input calls refuse (`test_report_state.cpp`), the neutral report of every profile (`test_neutral_close.cpp`) and teardown, batches, a lost phone, battery, touch frames and raw reports (`test_lifecycle.cpp`). `test_allocation_failure.cpp` is an executable of its own: it fails the library's allocations one at a time. `sim_support.hpp` opens one fake phone through the public ABI. |
| `fake_adbd/` | The fake adb server. `fake_adbd.cpp` runs in the test process on a thread and also plays the agent (it decodes frames and can send `OUTPUT` and `ERROR` frames or hang up); `fake_adbd.py` is the same as a standalone process for the bindings' tests (prints `PORT <n>`, then one event line for each frame it receives); `placeholder_agent.bin` stands in for the agent image the build embeds. It contains no HID policy. |
| `agent/` | `test_agent.py`: runs `adbhid_agent_host`, the real `agent/main.c` built for the host, against a Python stand-in for `/dev/uhid`. |
| `golden/` | The public byte contract: the exact descriptor bytes each representative Spec must generate. A change here is a change to what phones receive. |
| `abi/` | The C ABI as compiled: `layout_oracle.c` prints the size, alignment and offsets the C compiler sees and `check_abi_golden.py` compares them with the recorded schema; `test_c_abi.c` and `test_cpp_wrapper.cpp` call the ABI from C11 and through the C++ facade. |
| `hidtools/` | `export_descriptors.cpp` writes the golden descriptors to files, so `adbhid.golden-descriptors` can compare them and the CI job "hid-tools descriptor parse" can feed them to the pinned upstream hid-tools parser. |
| `fuzz/` | Two libFuzzer targets (`ADBHID_BUILD_FUZZ=ON`, Clang): `fuzz_descriptor.cpp` over descriptor construction, report serialization and raw-descriptor validation; `fuzz_wire.cpp` over what is read from the adb server and the agent (device list, shell packets, agent frames, STAT). They assert memory safety and parser bounds; CI runs a bounded smoke run of each under ASan and UBSan. |
| `cmake/` | Tests of the installed package: the multiarch layout and the components, and the serialization-check abort. |
| `release/` | `test_release_tools.py`: the release metadata inspectors in `tools/release/` fail closed on bad input. |

## ctest names

| ctest | What runs |
|---|---|
| `adbhid.unit` | `adbhid_tests item_writer profiles spec_options raw_descriptor hid_layer` |
| `adbhid.sim` | `adbhid_tests sim_adb report_state neutral_close api_arguments lifecycle` |
| `adbhid.sim-allocation-failure` | `adbhid_sim_allocation_failure` |
| `adbhid.agent` | `agent/test_agent.py` (Linux) |
| `adbhid.c-abi`, `adbhid.cpp-wrapper`, `adbhid.abi-layout-oracle` | `abi/` |
| `adbhid.golden-descriptors`, `adbhid.support-table` | `golden/`; the README support table is generated from the same manifests. |
| `adbhid.package-*` | `cmake/` |
| `adbhid.example-*` | The examples, when `ADBHID_BUILD_EXAMPLES=ON`. |

`adbhid_tests` with no argument runs every suite; with names it runs those suites only, and it always ends with
`<n> checks, <m> failed`.

## Running

From the repository root:

```sh
# Debug, tests, serialization check
cmake --preset dev && cmake --build --preset dev && ctest --preset dev

# One suite, or one ctest
./build/dev/adbhid_tests profiles
ctest --test-dir build/dev -R adbhid.sim --output-on-failure

# AddressSanitizer + UndefinedBehaviorSanitizer
cmake -S . -B build/asan -G Ninja -DCMAKE_BUILD_TYPE=Debug -DADBHID_BUILD_TESTS=ON \
  -DADBHID_CHECK_SERIALIZATION=ON -DADBHID_SANITIZE=ON
cmake --build build/asan && ctest --test-dir build/asan --output-on-failure

# ThreadSanitizer
cmake --preset tsan && cmake --build --preset tsan && ctest --preset tsan

# Release-tool tests and the source checks CI runs
python3 tests/release/test_release_tools.py
python3 tools/check_input_provenance.py
python3 tools/check_public_contracts.py
python3 tools/check_license_headers.py
python3 tools/check_doc_references.py
python3 tools/symbol-lint/symbol_lint.py --header include/adbhid.h
python3 tools/docs/generate_api_reference.py --check
python3 tools/check_shared_sources.py --upstream ../libaoahid   # a git checkout of libaoahid
```

## Coverage

`ADBHID_COVERAGE=ON` (GCC or Clang; not combinable with the sanitizers or
fuzzing) builds everything with `--coverage`. The `coverage` preset is the
dev preset with it on:

```sh
cmake --preset coverage && cmake --build --preset coverage && ctest --preset coverage
gcovr --root . --object-directory build/coverage --filter 'src/' \
  --exclude-throw-branches --exclude-unreachable-branches \
  --html-details build/coverage/coverage/index.html --print-summary
```

The CI job "Coverage" runs the same and fails below 84% of lines or 72% of
branches of `src/`; the table is in the job summary and the HTML report is
the `coverage` artifact. Coverage counts the unit and sim layers only; the agent is C code outside `src/` and is not counted.

### What is deliberately not covered

These lines stay uncovered on purpose; a test for them would test the test harness, not the library:

- **`catch (...)` at the ABI boundary** (`ADBHID_C_RESULT_CATCH` and the catch blocks in `src/api/error_detail.cpp`
  and `c_api_context.cpp`). They turn an exception into `ADBHID_ERR_INTERNAL` so none crosses the C ABI; most guard
  calls that cannot throw today. The allocation-failure test reaches the ones a failed allocation can.
- **Null results of `new (std::nothrow)`** in the transport.
- **Defensive `ADBHID_ERR_INTERNAL` checks on generated data**: the generated-descriptor checks in
  `src/hid/validator.cpp` (`validate_generated`) and the builder's `good_ = false` paths in `descriptor_builder.cpp`.
  They catch a bug in the generator; a correct generator never reaches them, and forging their input would only test the forgery.
- **Arithmetic overflow guards** past `size_t`, `uint32_t` or `int64_t` (bit counts, usage counts, pending deltas).
- **Log line truncation** in `error_detail.cpp`.
- **Real-network behaviour**: a slow or half-open connection to a real adb server, and adbd's own behaviour. That is the hw layer.

## Adding a test

1. Pick the layer. Pure descriptor, layout or state logic goes in `unit/`;
   anything that sends a frame or talks to the adb server goes in `sim/`; what
   only a phone can show goes in `hw/` as a manual step.
2. Put it in the file for its area (`unit/test_profiles_mouse.cpp`,
   `sim/test_adb.cpp`, ...). A new area gets a new file: start it with
   the `SPDX-License-Identifier: MIT` and copyright lines and a comment that
   says what it checks, add it to the `adbhid_tests` sources in
   `CMakeLists.txt`, and either call it from the suite it belongs to or add
   a suite to `kSuites` in `unit/test_main.cpp` and to the `adbhid.unit` or
   `adbhid.sim` command.
3. Use `ADBHID_CHECK(condition)` from `test.hpp`; it counts every check and
   records each failure with its file and line. A sim test starts its own fake server
   (`sim_support.hpp`) and stops it after teardown.
4. Nothing is inferred by the library, so a test passes every option and
   timeout explicitly; `sim_support.hpp` has the ones the sim tests share.
5. A test that needs its own process (it replaces the allocator, aborts, or
   needs a thread mode for the whole process) gets its own executable and
   ctest in `CMakeLists.txt`.
6. Run the dev, ASan and TSan builds, and `clang-format-14` on the files you
   touched.

## Known platform differences

The sim suites run on the Linux, macOS and Windows CI runners; `adbhid.agent` needs Linux. A check that has to be
switched off on one platform is listed here with the test name, the observed behaviour, and where it is switched off.

| Where | What | Switched off |
|---|---|---|
| MSVC, and macOS with `ADBHID_SANITIZE=ON` | `adbhid.sim-allocation-failure` has not been run there; libaoahid's counterpart fails on both for untraced causes. | The test is built but not registered (`CMakeLists.txt`). |
