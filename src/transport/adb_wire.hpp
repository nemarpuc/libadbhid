// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* The adb wire formats this library speaks, as pure functions over bytes (no sockets), so they
 * can be tested and fuzzed alone. Sources: AOSP packages/modules/adb docs/dev/services.md,
 * docs/dev/SYNC.TXT semantics (sync_protocol), shell_protocol.h (docs/PROTOCOL.md). */
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace adb::wire {

/* ---- Smart socket requests ("<4 hex digits length><text>") ---- */

/* Returns the request as the server expects it, or an empty string if text is longer than
 * 0xFFFF bytes. */
std::string smart_request(std::string_view text);

/* One line of `host:devices-l`. state is "device", "offline", "unauthorized", ... */
struct DeviceLine {
    std::string serial;
    std::string state;
    std::string product;
    std::string model;
    std::string device;
    std::string transport_id;
};

/* Parses the payload of `host:devices-l`; lines that do not have a serial and a state are
 * skipped. Unknown key:value fields are ignored. */
std::vector<DeviceLine> parse_devices(std::string_view text);

/* ---- Shell protocol v2: id u8 | length u32 (little-endian) | data ---- */

enum ShellId : std::uint8_t {
    kShellStdin = 0,
    kShellStdout = 1,
    kShellStderr = 2,
    kShellExit = 3,
    kShellCloseStdin = 4
};

constexpr std::size_t kShellHeaderBytes = 5U;
/* The largest packet this library sends; AOSP's receiver splits larger ones, ours never does. */
constexpr std::size_t kShellMaxPayload = 64U * 1024U;

void shell_put_header(std::uint8_t* out, std::uint8_t id, std::uint32_t length) noexcept;

struct ShellPacket {
    std::uint8_t id{};
    std::vector<std::uint8_t> data;
};

/* Reassembles shell packets from a byte stream of any chunking. A declared length above
 * max_payload marks the stream bad (a hostile or confused peer cannot make it allocate). */
class ShellDecoder final {
  public:
    explicit ShellDecoder(std::size_t max_payload = kShellMaxPayload) noexcept
        : max_payload_(max_payload) {}

    /* Appends bytes. Returns false once the stream is bad. */
    bool feed(const std::uint8_t* data, std::size_t length);
    /* Takes the next complete packet; false when none is complete. */
    bool next(ShellPacket* out);
    bool bad() const noexcept { return bad_; }

  private:
    std::size_t max_payload_;
    std::vector<std::uint8_t> pending_;
    bool bad_{false};
};

/* ---- Sync service: id (4 ASCII bytes) | u32 length/value ---- */

constexpr std::size_t kSyncHeaderBytes = 8U;
constexpr std::size_t kSyncMaxData = 64U * 1024U;

void sync_put_header(std::uint8_t* out, const char id[4], std::uint32_t value) noexcept;

/* The reply to STAT: "STAT" mode size mtime (16 bytes). mode 0 means the file does not exist. */
struct SyncStat {
    std::uint32_t mode{};
    std::uint32_t size{};
    std::uint32_t mtime{};
};
bool sync_parse_stat(const std::uint8_t* data, std::size_t length, SyncStat* out) noexcept;

/* "path,mode" for the SEND request (mode in decimal). */
std::string sync_send_target(std::string_view path, std::uint32_t mode);

} // namespace adb::wire
