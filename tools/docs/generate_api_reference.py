#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 libadbhid contributors
"""Writes the "Function reference" of docs/API.md from the comments of include/adbhid.h.

The summary, Ownership, Blocking, Threads (the header's "Synchronization") and Returns text of every
entry is the header's, so the page cannot drift from it. The parameter lines are the page's own: they
are kept from the existing entry of the same function, and PARAMETERS below holds the ones for
functions that have none yet or whose meaning changed.

    python3 tools/docs/generate_api_reference.py          rewrite the section
    python3 tools/docs/generate_api_reference.py --check  fail when the page differs
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
HEADER = ROOT / "include/adbhid.h"
PAGE = ROOT / "docs/API.md"
MARK = "## Function reference {#function-reference}"

EXPORT_RE = re.compile(
    r"ADBHID_API\s+(?P<ret>[^;]*?)\bADBHID_CALL\s+(?P<name>adbhid_[A-Za-z0-9_]+)\s*\((?P<args>[^;]*?)\)\s*;",
    re.DOTALL,
)
DIVIDER_RE = re.compile(r"^/\* ---- (?P<title>[^-]+?) -+", re.MULTILINE)
GROUPS = {"Diagnostics": "Diagnostics", "Context": "Context", "Discovery": "Discovery", "Device": "Device",
          "Spec": "Spec", "Node": "Node", "Input": "Input"}
DEFAULTS = {"Ownership": "Nothing is kept or handed over.", "Blocking": "None.", "Threads": "Context domain."}

PARAMETERS = {
    "adbhid_context_create": [
        "`options`: the options; start from `adbhid_context_options_init`. `server_host` and `server_port` are the adb server's address.",
        "`out_context`: receives the new Context; set to null first and left null when the call fails."],
    "adbhid_discover": [
        "`context`: the Context.",
        "`control_timeout_ms`: the deadline of each request to the adb server, in milliseconds; zero is `ADBHID_ERR_UNSET_FIELD`.",
        "`out_discovery`: receives the new snapshot; set to null first and left null when the call fails."],
    "adbhid_device_open": [
        "`context`: the Context.",
        "`selected`: the device: an entry of `adbhid_discovery_get`, or one the caller filled in (only `serial` is read).",
        "`options`: the options; start from `adbhid_device_options_init` and set `agent_directory`.",
        "`out_device`: receives the new Device; set to null first and left null when the call fails."],
    "adbhid_node_set_rule_data": [
        "`node`: the Node.",
        "`rule_index`: the number of one of the Node's ANSWER rules, in the order of its placement.",
        "`bytes`: the answer; it starts with the Report ID when the descriptor has them. May be null when `length` is 0.",
        "`length`: the size of `bytes`, at most 4096.",
        "`control_timeout_ms`: how long to wait for the agent's reply (required, nonzero)."],
    "adbhid_node_reply": [
        "`node`: the Node.",
        "`token`: the `token` of the event that carried the held request, 1 to 255.",
        "`action`: an `adbhid_reply_action`.",
        "`bytes`: the report, for `ADBHID_REPLY_ANSWER` to a GET_REPORT; otherwise null.",
        "`length`: the size of `bytes`, at most 4096.",
        "`send_timeout_ms`: how long writing the frame may wait (required, nonzero)."],
    "adbhid_node_poll_output": [
        "`node`: the Node.",
        "`event`: receives the event; `struct_size` must be set (`adbhid_output_event_init` is not provided: assign `sizeof(adbhid_output_event)`).",
        "`buffer`: receives the report bytes of the event.",
        "`capacity`: the size of `buffer` in bytes."],
}


def clean(text: str) -> str:
    return " ".join(text.split())


def header_entries() -> list[tuple[str, str, str, dict[str, str], str]]:
    text = HEADER.read_text(encoding="utf-8")
    dividers = [(m.start(), m.group("title").strip()) for m in DIVIDER_RE.finditer(text)]
    entries = []
    for match in EXPORT_RE.finditer(text):
        close = text.rfind("*/", 0, match.start())
        opening = text.rfind("/*", 0, close)
        lines = [re.sub(r"^ ?\* ?", "", line) for line in text[opening + 2 : close].strip("\n").split("\n")]
        lines = [line.rstrip() for line in lines]
        fields: dict[str, list[str]] = {}
        current = "summary"
        fields[current] = []
        for line in lines[1:]:
            label = re.match(r"(Ownership|Blocking|Synchronization|Returns):\s*(.*)", line)
            if label:
                current = "Threads" if label.group(1) == "Synchronization" else label.group(1)
                fields[current] = [label.group(2)]
            else:
                fields[current].append(line)
        group = ""
        for position, title in dividers:
            if position < match.start() and title in GROUPS:
                group = GROUPS[title]
        signature = clean(f"{clean(match.group('ret'))} {match.group('name')}({clean(match.group('args'))});")
        signature = signature.replace("( ", "(").replace(" )", ")")
        signature = re.sub(r"\bADBHID_API\b\s*", "", signature)
        entries.append((group, match.group("name"), signature, {k: clean(" ".join(v)) for k, v in fields.items()},
                        match.group("name")))
    return entries


def old_parameters(page: str) -> dict[str, list[str]]:
    found: dict[str, list[str]] = {}
    for block in re.split(r"\n(?=#### )", page[page.index(MARK):]):
        match = re.match(r"#### (adbhid_\w+)", block)
        if match:
            found[match.group(1)] = re.findall(r"^- (.*)$", block, re.MULTILINE)
    return found


def render(page: str) -> str:
    kept = old_parameters(page)
    out = [MARK, ""]
    out += [
        "One entry per exported function, in the order of `include/adbhid.h`. The summary, Ownership,",
        "Blocking, Threads (the header's \"Synchronization\") and Returns text of every entry is the header's,",
        "written here by `tools/docs/generate_api_reference.py`; CI fails when this section differs from the",
        "header. Each entry lists only what is particular to the function: the rules every function follows",
        "(results recorded for `adbhid_last_error`, `out_*` pointers set to null first, the close rule, zero",
        "timeouts refused, `ADBHID_ERR_INTERNAL` from any call) are in [Errors](#errors),",
        "[Close and destroy](#close-and-destroy) and [Timeouts](#timeouts). \"Context domain\" means the call must",
        "not run at the same time as any other call on the same Context, its Devices or Nodes",
        "([Event modes and threading](#event-modes-and-threading)).",
        "",
    ]
    last_group = None
    for group, name, signature, fields, _ in header_entries():
        if group != last_group:
            out += [f"### {group}", ""]
            last_group = group
        out += [f"#### {name}", "", "```c", signature, "```", ""]
        if fields.get("summary"):
            out += [fields["summary"], ""]
        params = PARAMETERS.get(name, kept.get(name, []))
        if params:
            out += [f"- {line}" for line in params] + [""]
        for label in ("Ownership", "Blocking", "Threads"):
            out += [f"**{label}:** {fields.get(label) or DEFAULTS[label]}", ""]
        out += [f"**Returns:** {fields['Returns']}", ""]
    return "\n".join(out).rstrip("\n") + "\n"


def main() -> int:
    page = PAGE.read_text(encoding="utf-8")
    new = page[: page.index(MARK)] + render(page)
    if "--check" in sys.argv:
        if new != page:
            print("docs/API.md differs from include/adbhid.h: run tools/docs/generate_api_reference.py", file=sys.stderr)
            return 1
        return 0
    PAGE.write_text(new, encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
