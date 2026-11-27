#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
"""Detects drift in the code libadbhid shares with libaoahid: src/hid and src/profiles.

tools/shared_sources.diff records a libaoahid commit and every difference between its files there,
with libaoahid's names replaced by libadbhid's, and the files here. The check fails when the files
here and that record disagree, so a change to shared code is either made in both libraries or
recorded as a difference on purpose. It also warns when libaoahid has changed these paths since the
recorded commit.

    python3 tools/check_shared_sources.py --upstream ../libaoahid             check
    python3 tools/check_shared_sources.py --upstream ../libaoahid --update    record the differences
    ... --update --commit REV                                                 against another commit
"""

from __future__ import annotations

import argparse
import difflib
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
RECORD = ROOT / "tools/shared_sources.diff"
SHARED = ("src/hid", "src/profiles")
NAMES = (
    (r"AOAHID", "ADBHID"),
    (r"aoahid", "adbhid"),
    (r"\bnamespace aoa\b", "namespace adb"),
    (r"\baoa::", "adb::"),
)
HEADER = "libaoahid "


def git(upstream: Path, *arguments: str) -> str:
    return subprocess.run(["git", "-C", str(upstream), *arguments], check=True,
                          capture_output=True, encoding="utf-8").stdout


def renamed(text: str) -> str:
    for pattern, replacement in NAMES:
        text = re.sub(pattern, replacement, text)
    return text


def differences(upstream: Path, commit: str) -> str:
    theirs = set(git(upstream, "ls-tree", "-r", "--name-only", commit, "--", *SHARED).split())
    mine = {path.relative_to(ROOT).as_posix()
            for directory in SHARED for path in (ROOT / directory).rglob("*") if path.is_file()}
    out: list[str] = []
    for name in sorted(theirs | mine):
        before = renamed(git(upstream, "show", f"{commit}:{name}")) if name in theirs else ""
        after = (ROOT / name).read_text(encoding="utf-8") if name in mine else ""
        # One context line keeps an unrelated edit near a recorded difference out of the record.
        out += difflib.unified_diff(before.splitlines(), after.splitlines(),
                                    f"libaoahid/{name}" if name in theirs else "/dev/null",
                                    f"libadbhid/{name}" if name in mine else "/dev/null",
                                    n=1, lineterm="")
    # Line numbers move with every edit above a hunk; only the changed text is the record.
    return "".join(("@@" if line.startswith("@@ ") else line) + "\n" for line in out)


def main() -> int:
    parser = argparse.ArgumentParser(description="Check the sources shared with libaoahid.")
    parser.add_argument("--upstream", type=Path, required=True, help="a git checkout of libaoahid")
    parser.add_argument("--update", action="store_true", help="rewrite tools/shared_sources.diff")
    parser.add_argument("--commit", help="with --update, the libaoahid commit to record")
    arguments = parser.parse_args()
    if arguments.commit and not arguments.update:
        parser.error("--commit goes with --update")

    recorded = RECORD.read_text(encoding="utf-8") if RECORD.exists() else ""
    first, _, body = recorded.partition("\n")
    commit = arguments.commit or (first[len(HEADER):] if first.startswith(HEADER) else "")
    if not commit:
        print(f"{RECORD.name}: no recorded commit; run with --update --commit REV", file=sys.stderr)
        return 1
    commit = git(arguments.upstream, "rev-parse", f"{commit}^{{commit}}").strip()
    current = differences(arguments.upstream, commit)

    if arguments.update:
        RECORD.write_text(f"{HEADER}{commit}\n{current}", encoding="utf-8", newline="\n")
        print(f"shared sources: recorded against libaoahid {commit[:12]}")
        return 0
    if current != body:
        print("\n".join(difflib.unified_diff(body.splitlines(), current.splitlines(), "recorded",
                                             "found", n=3, lineterm="")), file=sys.stderr)
        print("shared sources differ from the record: make the change in both libraries, or record "
              "it with --update", file=sys.stderr)
        return 1
    newer = git(arguments.upstream, "log", "--oneline", f"{commit}..HEAD", "--", *SHARED).strip()
    if newer:
        # A GitHub Actions warning annotation: newer upstream work needs a look, not a red build.
        print("::warning::libaoahid changed shared sources after the recorded commit: "
              + "; ".join(newer.splitlines()))
    print(f"shared sources: match the record against libaoahid {commit[:12]}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
