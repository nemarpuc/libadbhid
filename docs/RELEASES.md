# Releases and Licensing

This page describes how `libadbhid` releases are built, what each release
asset contains, the platform runtime baselines, the language-binding packages,
and the license files shipped in every binary archive.

For building from source or consuming the CMake and `pkg-config` files, see
[BUILDING.md](BUILDING.md). For internal release-script gates, see
[INTERNALS.md](INTERNALS.md#version-and-release).

## Release triggers and dry runs {#release-triggers-and-dry-runs}

`.github/workflows/release.yml` has these jobs: `validate`, `agents`, `build` (one per
target), `binding-packages`, `assemble` (after `validate` and `build`),
`publish` (after `validate`, `assemble` and `binding-packages`), and
`publish-pypi` and `publish-nuget` (after `publish`). It runs in two modes:

- **Tag push (`v*`).** `validate` checks that every version-bearing file in
  the repository matches the tag (`tools/release/version_files.py`) and that
  `CHANGELOG.md` has a dated section for that version containing the word
  `hardware-verified` (`tools/release/validate_release.py`). `agents` builds the
  four Android agents once, so every archive embeds the same bytes. The other jobs
  build and test every target, assemble the release, and `publish` creates the
  GitHub Release. `publish-pypi` and `publish-nuget` run only when the
  repository variable `ADBHID_PUBLISH_BINDINGS` is `true`.
- **Manual dry run (`workflow_dispatch`, `dry_run: true`; `false` is
  refused).** Takes the version from the newest dated section in
  `CHANGELOG.md`, runs `validate`, `agents`, `build`, `binding-packages` and `assemble`
  with every binary and SPDX check, and uploads the assembled set as the
  `release-dist` workflow artifact. `publish`, `publish-pypi` and
  `publish-nuget` do not run. Before the first dated section exists there is no version to take, and the
  dry run stops.

The version is the project's choice and is never picked by the tooling:
`tools/release/sync_version.py X.Y.Z` writes it into every file that carries it.

## The 10 release assets

Every GitHub Release has **exactly 10 uploaded assets**:

| Asset | Description |
| --- | --- |
| `libadbhid-X.Y.Z-linux-x86_64-ubuntu22.04.tar.gz` | Linux x86-64 shared + static binary archive (`GLIBC_2.35` baseline) |
| `libadbhid-X.Y.Z-linux-aarch64-ubuntu22.04.tar.gz` | Linux AArch64 shared + static binary archive (`GLIBC_2.35` baseline) |
| `libadbhid-X.Y.Z-macos-arm64.tar.gz` | macOS Apple Silicon (`arm64`) shared + static binary archive (macOS 11.0 baseline) |
| `libadbhid-X.Y.Z-macos-x86_64.tar.gz` | macOS Intel (`x86_64`) shared + static binary archive (macOS 11.0 baseline) |
| `libadbhid-X.Y.Z-windows-x86_64.zip` | Windows x64 shared + static binary archive (MSVC) |
| `libadbhid-X.Y.Z-windows-arm64.zip` | Windows ARM64 shared + static binary archive (MSVC) |
| `libadbhid-X.Y.Z.spdx.json` | Release-wide SPDX 2.3 SBOM covering the source archive and all six binary archives |
| `libadbhid-X.Y.Z-source.tar.gz` | Deterministic source archive matching the tagged commit |
| `release-manifest.json` | Machine-readable manifest of archives, SHA-256 digests, target architectures, and glibc baselines |
| `SHA256SUMS` | SHA-256 checksums for the archives, SBOM, and manifest |

No bare `.so`, `.dylib`, or `.dll` files and no separate `-shared`, `-static`,
or `-runtime` bundles are uploaded. Shipping one self-contained archive per
platform keeps the headers, CMake targets, `pkg-config` metadata, and license
files together. The four Android agents are inside each library, not separate assets.

## Binary archive layout {#binary-archive-layout}

Each platform archive unpacks to a single top-level directory named after the
archive stem (`libadbhid-X.Y.Z-<platform>-<arch>[-ubuntu22.04]/`):

| Path inside archive | Contents |
| --- | --- |
| `include/adbhid.h`, `include/adbhid.hpp` | Public C99/C++20 headers |
| `lib/` (and `bin/` on Windows) | Shared library (`libadbhid.so.X.Y.Z` + symlinks, `libadbhid.X.Y.Z.dylib` + symlinks, or `bin/adbhid.dll` + `lib/adbhid.lib`) and static archive (`libadbhid_static.a` or `adbhid_static.lib`), each with the agents embedded |
| `lib/cmake/adbhid/` | `adbhid-config.cmake`, `adbhid-config-version.cmake`, `adbhid-shared-targets.cmake`, `adbhid-static-targets.cmake` |
| `lib/pkgconfig/` | Relocatable `adbhid.pc` and `adbhid-static.pc` |
| `share/doc/libadbhid/examples/` | C and C++ example source files and standalone `CMakeLists.txt` |
| `share/doc/libadbhid/` | `LICENSE`, `NOTICE`, `THIRD_PARTY_NOTICES.md`, `CHANGELOG.md`, `build-metadata.json`, `libadbhid.spdx.json` (plus `glibc-requirements.json` on Linux) |

## Platform baselines

- **Linux (`x86_64`, `aarch64`).** Built on Ubuntu 22.04 against `glibc 2.35`.
  `tools/release/glibc_versions.py` verifies that no exported or imported
  symbol in `libadbhid.so` requires a symbol
  version newer than `GLIBC_2.35`, and records the result in
  `share/doc/libadbhid/glibc-requirements.json`. `RUNPATH` is set to `$ORIGIN`.
  The C++ standard library
  (`-static-libstdc++ -static-libgcc`) is linked statically into
  `libadbhid.so` (`CMakeLists.txt`).
- **macOS (`arm64`, `x86_64`).** Built with `MACOSX_DEPLOYMENT_TARGET=11.0`,
  `LC_RPATH` set to `@loader_path`, and install name `@rpath/libadbhid.0.dylib`.
  Every `.dylib` is ad-hoc signed
  (`codesign --force --sign -`); the binaries are
  not notarized with an Apple Developer ID.
- **Windows (`x86_64`, `arm64`).** Built with MSVC. `adbhid.dll` is placed in `bin/`; the import
  library (`adbhid.lib`) and the static library
  (`adbhid_static.lib`) are in `lib/`. CI verifies that `adbhid_static.lib`
  contains no `/EXPORT:adbhid_` linker directives so linking it into an
  executable or another DLL does not re-export `libadbhid` symbols.
- **The agents.** Built once by the `agents` job with the Android NDK of the runner image
  (`ANDROID_NDK_LATEST_HOME`), `-DANDROID_PLATFORM=android-26`, `MinSizeRel`, for
  `arm64-v8a`, `armeabi-v7a`, `x86_64` and `x86`. The NDK version is the runner image's, so the agent
  bytes can differ between releases without a source change; the agent file on the phone is named by its
  SHA-256, so a changed agent is simply pushed again.

## Language binding packages

The Python (`bindings/python`), C# (`bindings/csharp`), and Rust
(`bindings/rust`) bindings are generated from `include/adbhid.h` by
`tools/bindings/generate.py`:

- **PyPI (`adbhid`) and NuGet (`AdbHid`).** Contain the pure language
  declarations (`ctypes` and P/Invoke) only; they do not bundle native
  binaries. Point them at `libadbhid.so`, `libadbhid.dylib`, or `adbhid.dll`
  from a release archive or source build: in Python pass its path to
  `adbhid.load(path)`; in .NET put it on the native library search path.
- **Rust (`adbhid-sys` and `adbhid`).** Built from the repository workspace
  against `ADBHID_LIB_DIR`; crates are not published to `crates.io` yet.

## Licenses {#licenses}

`libadbhid` is released under the MIT License ([LICENSE](../LICENSE)). Every
tracked C, C++, Python, C#, Rust, and shell source file carries an
`SPDX-License-Identifier: MIT` header, verified by
`tools/check_license_headers.py`.

The library has no third-party runtime dependency, so no archive carries third-party
code or license text; [THIRD_PARTY_NOTICES.md](../THIRD_PARTY_NOTICES.md) lists what
is used only at build and test time.

| Component | License | Files in repository / binary archive |
| --- | --- | --- |
| `libadbhid` (library, agent, headers, bindings, examples, tools) | MIT | `LICENSE`, `NOTICE`, `share/doc/libadbhid/LICENSE`, `share/doc/libadbhid/NOTICE` |
| Release and archive SBOMs | SPDX 2.3 | `libadbhid-X.Y.Z.spdx.json` (release asset) and `share/doc/libadbhid/libadbhid.spdx.json` (inside each binary archive) |
