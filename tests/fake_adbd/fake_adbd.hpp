// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* A fake adb server and a fake agent, for tests that run on every platform. It listens on a
 * loopback port and speaks the parts of the adb server protocol the library uses (smart sockets,
 * host:devices-l, host:transport, shell,v2 and sync), and the agent's frame protocol over the
 * shell stream. It never runs the real agent; tests/agent covers that one. */
#pragma once

#include "adbhid_frames.h"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace fake {

struct Created {
    std::uint8_t node{};
    std::uint16_t bus{};
    std::uint32_t vendor{};
    std::uint32_t product{};
    std::uint32_t version{};
    std::uint32_t country{};
    std::string name;
    std::string phys;
    std::string uniq;
    std::vector<std::uint8_t> descriptor;
};

struct Input {
    std::uint8_t node{};
    std::vector<std::uint8_t> bytes;
};

/* A RULE frame as the agent received it. */
struct Rule {
    std::uint8_t node{};
    std::uint8_t index{};
    std::uint8_t direction{};
    std::uint8_t report_type{};
    std::uint8_t match_report_id{};
    std::uint8_t report_id{};
    std::uint8_t action{};
    std::uint8_t when_late{};
    std::uint16_t timeout_ms{};
    std::vector<std::uint8_t> bytes;
};

/* A REPLY frame as the agent received it. */
struct Reply {
    std::uint8_t node{};
    std::uint8_t token{};
    std::uint8_t action{};
    std::vector<std::uint8_t> bytes;
};

/* What one fake phone is and how it misbehaves. Set before the test opens it. */
struct PhoneConfig {
    std::string serial{"fake-serial"};
    std::string state{"device"};
    std::string abilist{"arm64-v8a,armeabi-v7a,armeabi"};
    std::uint8_t agent_version{static_cast<std::uint8_t>(ADBHID_FRAME_VERSION)};
    std::uint8_t agent_sdk{36U};
    std::uint32_t uhid_errno{0U};     /* HELLO's errno: nonzero means /dev/uhid cannot be opened */
    std::uint32_t create_errno{0U};   /* STATUS errno for CREATE */
    bool exec_fails{false};           /* the agent path cannot be executed (exit 126) */
    bool refuse_transport{false};     /* host:transport answers FAIL */
    bool reject_sync{false};          /* sync: answers FAIL */
    std::size_t die_after_inputs{0U}; /* the agent closes the stream after this many INPUT frames
                                       * (0: never) */
};

/* True on the server's own threads, so a test that fails allocations can leave them alone. */
bool on_server_thread() noexcept;

class Server final {
  public:
    Server();
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    /* Starts listening on a free loopback port. False when that fails. */
    bool start();
    void stop();
    std::uint16_t port() const;

    /* Adds a phone; its index is the order of adding. */
    std::size_t add_phone(const PhoneConfig& config);
    void configure(std::size_t phone, const PhoneConfig& config);

    /* ---- What the tests look at ---- */
    std::size_t pushes() const; /* sync SEND requests that completed */
    std::vector<std::string> pushed_paths() const;
    std::vector<std::uint8_t> pushed_file(std::size_t index) const;
    std::uint32_t pushed_mode(std::size_t index) const;
    std::size_t agent_starts() const;
    std::size_t agent_exits() const; /* agents whose stream ended */
    bool agent_running() const;
    std::vector<Created> created() const;
    std::vector<std::uint8_t> destroyed() const; /* node numbers, in order */
    std::vector<Input> inputs() const;
    std::vector<Rule> rules() const;
    std::vector<Reply> replies() const;
    std::size_t transport_requests() const;
    std::vector<std::string> shell_commands() const;

    /* ---- What the tests do ---- */
    /* Sends an OUTPUT frame (kind is adbhid_frame_output_kind) to the running agent. */
    bool push_output(std::uint8_t node, std::uint8_t kind, std::uint8_t report_type,
                     std::uint8_t report_id, const std::vector<std::uint8_t>& bytes,
                     std::uint8_t token = 0U);
    /* Sends an ERROR frame for node. */
    bool push_error(std::uint8_t node, std::uint8_t request_type, std::uint32_t error);
    /* Sends bytes the agent never would, to see the library refuse them. */
    bool push_raw_stdout(const std::vector<std::uint8_t>& bytes);
    /* Ends the running agent's stream (the phone went away). */
    void drop_agent();
    /* Waits until pred-like conditions are true, polling; true when reached in time. */
    bool wait_inputs(std::size_t count, std::uint32_t timeout_ms) const;
    bool wait_created(std::size_t count, std::uint32_t timeout_ms) const;
    bool wait_replies(std::size_t count, std::uint32_t timeout_ms) const;
    bool wait_agent_exit(std::size_t count, std::uint32_t timeout_ms) const;

  private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace fake
