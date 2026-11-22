# Security Policy

## Supported Versions

Only the [latest release](https://github.com/nemarpuc/libadbhid/releases/latest)
receives security fixes. Before 1.0.0 a fix may come with a change of the
minor number.

## Scope and Threat Model

- **Sensitive input payloads.** Input reports can contain keystrokes,
  credentials, precise touch locations, and medical or accessibility data.
  `libadbhid` never sends report payload bytes to its log sink. Do not add
  payloads to application logs, crash reports, fixtures, or public bug reports;
  reproduce issues with synthetic non-sensitive input instead.
- **Untrusted descriptors.** Raw descriptors are untrusted input:
  `adbhid_spec_create_raw` reads item boundaries and works out wire lengths with
  checked arithmetic, but does not judge the descriptor: the phone's kernel does, when the
  device is created. It makes no Android-support claim.
- **Who can inject input.** Anyone who can talk to the adb server can make a phone
  type, tap and move a pointer: libadbhid adds no authentication of its own, and
  the phone's own protection is its "Allow USB debugging?" prompt, which authorizes a
  computer's adb key. Treat the adb server's port (`5037`, loopback by default) as a
  credential: do not expose it to other machines (`adb -a`), and do not accept the
  prompt for a computer you do not control.
- **Code on the phone.** The library pushes one program, the agent, to a directory
  the shell user can write (`/data/local/tmp` by default) and runs it as the shell
  user. The file name carries the first 16 hex digits of the agent's SHA-256, and a
  file of that name and size is reused without being read again, so anyone who can
  already write there as the shell user can replace it. Do not point
  `agent_directory` at a directory other apps can write.
- **A crashed program.** When the connection closes for any reason the agent
  destroys its uhid devices and exits.

## Reporting a Vulnerability

Report vulnerabilities privately through the repository's
[GitHub Security Advisories form](https://github.com/nemarpuc/libadbhid/security/advisories/new).
Do not put device serial numbers, adb traces containing device serial numbers or keys, or
undisclosed hardware identifiers in a public issue.
