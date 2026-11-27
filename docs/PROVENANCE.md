# Provenance

libadbhid is the sibling of libaoahid. The libs/ rule forbids a dependency between libraries, so what is shared was
copied once and then changed independently. This page records what came from where, so a fix in one can be looked for
in the other.

| Source | Commit | What was copied | Changes here |
|---|---|---|---|
| libaoahid `v0.2.3` | `b2a5b6c334d927b75e52b1f4904481b47ad59dcd` | `src/hid/`, `src/profiles/`, the shape of `src/api/`, `include/` structure, `tests/unit`, `tests/golden`, `tests/fuzz`, `tests/abi`, `tests/hidtools`, `bindings/`, and `tools/` (`check_*`, `symbol-lint`, `tools/bindings/generate.py`, `generate-support-table`, `release/`, `docs/`) | Renamed `aoahid` to `adbhid` and namespace `aoa` to `adb`; the Spec factories take the identity from the placement; HID IDs and the libusb transfer pool are removed; output events and control rules added |
| libaoahid `v0.2.3` | same | Not copied: `src/transport/` (libusb and AOA requests 51 to 57), `tests/fake_libusb/`, `udev/` | Replaced by `src/transport/` (adb) and `agent/` |
| libmimusb | not recorded | The file layout rule (one `spec_<x>.cpp` and `state_<x>.cpp` per profile, `src/api` split by object), the placement and timeouts shape of `node_open`, the document set | |

`tools/bindings/generate.py` is shared with libaoahid and libmimusb; the copies differ only in the copyright line.

`src/hid/` and `src/profiles/` are kept in step with libaoahid: `tools/shared_sources.diff` names a libaoahid commit
and every difference from it (after renaming `aoahid` to `adbhid`), and `tools/check_shared_sources.py` fails CI when
the sources and that record disagree.
