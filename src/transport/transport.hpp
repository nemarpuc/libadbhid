// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Declares the adb transport boundary and its ownership model; HID profile semantics remain in
 * the layers above it. */
#pragma once

/*
 * This header is the boundary of the adb transport. It exposes only plain host-side values to the
 * API and profile layers; no socket type crosses it.
 */

#include "adbhid.h"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "transport/adb_wire.hpp"
#include "transport/net.hpp"

namespace adb::transport {

class Device;

struct Candidate {
    std::string serial;
    std::string state;
    std::string product;
    std::string model;
    std::string device;
    std::string transport_id;
};

struct DeviceConfig {
    adbhid_event_mode event_mode{};
    std::uint32_t connect_timeout_ms{};
    std::uint32_t maximum_report_bytes{};
    std::string agent_directory;
    adbhid_event_sink event_sink{};
    void* event_user{};
};

struct Identity {
    std::string name;
    std::string phys;
    std::string uniq;
    std::uint16_t bus{};
    std::uint32_t vendor{};
    std::uint32_t product{};
    std::uint32_t version{};
    std::uint32_t country{};
};

/* One control rule of a uhid device (the agent's table; adbhid_control_rule is its public form). */
struct ControlRule {
    std::uint8_t direction{};   /* ADBHID_FRAME_DIR_* */
    std::uint8_t report_type{}; /* 0 Feature, 1 Output, 2 Input, ADBHID_RULE_ANY_TYPE any */
    std::uint8_t match_report_id{};
    std::uint8_t report_id{};
    std::uint8_t action{};    /* ADBHID_FRAME_RULE_* */
    std::uint8_t when_late{}; /* ADBHID_FRAME_LATE_* */
    std::uint16_t timeout_ms{};
    std::vector<std::uint8_t> bytes;
};

/* An event waiting for adbhid_node_poll_event (a Device without an event sink). */
struct QueuedEvent {
    adbhid_event_kind kind{};
    std::uint32_t registration{};
    adbhid_report_type report_type{};
    std::uint32_t report_id{};
    std::uint32_t value{};
    std::uint32_t control_token{};
    std::vector<std::uint8_t> data;
};

/* What the events of a uhid device carry besides what the agent sends. */
struct HidInfo {
    std::uint32_t registration{};
    bool report_ids{}; /* its reports start with a Report ID */
};

using Completion = void (*)(void* user, adbhid_result result, std::int32_t native_status) noexcept;

struct PreparedTransfer {
    void* slot{};
    std::uint8_t* payload{};
    std::size_t capacity{};
};

struct ErrorInfo {
    adbhid_result result{ADBHID_OK};
    std::int32_t native_status{};
    std::int32_t request{};
    std::uint16_t hid_id{};
    std::uint32_t offset{};
    std::uint32_t length{};
    std::uint16_t report_id{};
};

ErrorInfo last_error() noexcept;
bool is_cancelled_completion_status(std::int32_t native_status) noexcept;
void reset_error() noexcept;
void record_error(adbhid_result result, std::int32_t native_status = 0, std::int32_t request = 0,
                  std::uint16_t hid_id = 0, std::uint32_t offset = 0,
                  std::uint32_t length = 0) noexcept;

/* The agent images this build carries (src/transport/agent_blob.cpp, generated). */
struct AgentImage {
    const char* abi;
    const std::uint8_t* data;
    std::size_t size;
    const char* hash; /* 16 lowercase hex digits of the SHA-256 */
};
const AgentImage* agent_images(std::size_t* count) noexcept;

class Runtime final {
  public:
    static adbhid_result create(adbhid_event_mode event_mode, const std::string& host,
                                std::uint16_t port, Runtime** out) noexcept;
    ~Runtime() noexcept;

    Runtime(const Runtime&) = delete;
    Runtime& operator=(const Runtime&) = delete;

    /* Reads from every Device's connection for up to timeout_ms and handles what arrived. */
    adbhid_result poll(std::uint32_t timeout_ms) noexcept;
    void interrupt_event_handler() noexcept;
    /* `host:devices-l` on a new connection. */
    adbhid_result discover(std::uint32_t timeout_ms, std::vector<Candidate>* out);

    const std::string& host() const noexcept { return host_; }
    std::uint16_t port() const noexcept { return port_; }

  private:
    Runtime() noexcept = default;
    friend class Device;
    /* False when the Device cannot be listed; it would never be polled. */
    bool add(Device* device) noexcept;
    void remove(Device* device) noexcept;

    std::string host_;
    std::uint16_t port_{};
    adbhid_event_mode event_mode_{};
    net::Socket wake_reader_;
    net::Socket wake_writer_;
    // Cold path only: add/remove happen at open/close. poll holds it while it dispatches, so a
    // Device cannot be removed in the middle of a dispatch.
    std::mutex devices_mutex_;
    std::vector<Device*> devices_;
};

/* One Android device: a shell stream to the agent that runs on it. All state the reader thread
 * and the caller share is under mutex_; the write side is the caller's alone (the Context
 * serializes calls). */
class Device final {
  public:
    static adbhid_result open(Runtime* runtime, const Candidate& candidate,
                              const DeviceConfig& config, Device** out);
    ~Device() noexcept;

    Device(const Device&) = delete;
    Device& operator=(const Device&) = delete;

    /* Rules and CREATE for one uhid device; hid_id is the library's number for it. */
    adbhid_result register_hid(std::uint16_t hid_id, const HidInfo& info, const Identity& identity,
                               const std::vector<ControlRule>& rules,
                               const std::uint8_t* descriptor, std::size_t descriptor_length,
                               std::uint32_t control_timeout_ms) noexcept;
    adbhid_result unregister_hid(std::uint16_t hid_id, std::uint32_t control_timeout_ms) noexcept;
    /* Puts a rule at table index `index` of a uhid device that already exists (the table's size
     * appends one). ADBHID_ERR_STALL when the agent refuses it (ENOSPC: 16 rules held). */
    adbhid_result set_rule(std::uint16_t hid_id, std::size_t index, const ControlRule& rule,
                           std::uint32_t control_timeout_ms) noexcept;
    /* Answers a held request of the uhid device with the agent's token. One frame is written;
     * nothing is awaited, and a uhid device that is gone drops it. Any thread. */
    adbhid_result reply(std::uint16_t hid_id, std::uint8_t token, std::uint8_t action,
                        const std::uint8_t* data, std::size_t length,
                        std::uint32_t send_timeout_ms) noexcept;
    adbhid_result acquire(std::uint16_t hid_id, std::size_t report_length, void* user,
                          Completion completion, PreparedTransfer* out) noexcept;
    /* Writes the report; the completion has been called when this returns. */
    adbhid_result submit(PreparedTransfer prepared, std::size_t report_length,
                         std::uint16_t report_id, std::uint32_t send_timeout_ms) noexcept;
    void abandon(PreparedTransfer prepared) noexcept;
    adbhid_result cancel_all() noexcept;
    bool drained() const noexcept;
    bool present() const noexcept;
    adbhid_result latched_error(ErrorInfo* detail = nullptr) noexcept;
    /* Takes the oldest event of the uhid device. ADBHID_ERR_TIMEOUT when none. */
    adbhid_result take_event(std::uint16_t hid_id, QueuedEvent* out, bool* dropped) noexcept;
    /* Puts an event taken by take_event back at the front of its queue. */
    void requeue_event(std::uint16_t hid_id, QueuedEvent&& event) noexcept;
    bool has_event_sink() const noexcept { return config_.event_sink != nullptr; }
    /* Asks the agent to end and waits for it; the uhid devices go with it. */
    adbhid_result close(std::uint32_t timeout_ms) noexcept;
    std::uint8_t agent_sdk() const noexcept { return agent_sdk_; }

  private:
    Device() = default; /* may throw: each event queue allocates */
    friend class Runtime;

    struct Status {
        bool valid{false};
        std::uint8_t request{};
        std::uint8_t node{};
        std::uint32_t error{};
    };
    struct Queue {
        std::deque<QueuedEvent> events;
        bool dropped{false};
        // In place: constructing a new deque allocates, and the callers cannot throw.
        void clear() noexcept {
            events.clear();
            dropped = false;
        }
    };

    /* Reads what is ready (waiting up to timeout_ms for the first byte) and handles it. */
    void pump(std::uint32_t timeout_ms) noexcept;
    void handle_bytes(const std::uint8_t* data, std::size_t length) noexcept;
    /* Under mutex_: bytes is type, node and payload. */
    void handle_frame_locked(const std::uint8_t* bytes, std::size_t length) noexcept;
    /* Under mutex_: the event an OUTPUT frame of node carries, its data inside bytes. False when
     * the frame is not one the library knows. */
    bool parse_event_locked(std::uint8_t node, const std::uint8_t* data, std::size_t length,
                            adbhid_event* event) const noexcept;
    void lose_locked(adbhid_result result, std::int32_t native_status,
                     std::int32_t request) noexcept;
    adbhid_result send_rule(std::uint8_t node, std::uint16_t hid_id, std::size_t index,
                            const ControlRule& rule, std::uint32_t control_timeout_ms) noexcept;
    adbhid_result write_frame(std::uint8_t type, std::uint8_t node, const std::uint8_t* data,
                              std::size_t length, std::uint32_t timeout_ms) noexcept;
    adbhid_result wait_status(std::uint8_t request, std::uint8_t node, std::uint32_t timeout_ms,
                              std::uint32_t* error) noexcept;
    adbhid_result create_hid(std::uint8_t node, std::uint16_t hid_id, const Identity& identity,
                             const std::vector<ControlRule>& rules, const std::uint8_t* descriptor,
                             std::size_t descriptor_length,
                             std::uint32_t control_timeout_ms) noexcept;
    int node_index(std::uint16_t hid_id) const noexcept;

    Runtime* runtime_{};
    DeviceConfig config_;
    net::Socket socket_;
    bool event_thread_{false};

    mutable std::mutex mutex_;
    std::condition_variable condition_;
    bool present_{true};
    ErrorInfo latched_{};
    bool exited_{false};
    int exit_code_{0};
    bool hello_{false};
    std::uint8_t hello_version_{};
    std::uint32_t hello_uhid_errno_{};
    std::string stderr_text_;
    static constexpr std::size_t kQueueDepth = 64U;
    Status status_;
    wire::ShellDecoder decoder_;
    std::vector<std::uint8_t> frames_;
    std::array<std::uint16_t, 64> node_hid_{};
    std::array<HidInfo, 64> node_info_{};
    std::array<Queue, 64> queues_;
    std::uint8_t agent_sdk_{};

    // Held for each write to the connection: a reply from the event sink may come from the event
    // thread while the caller sends a report. Taken before mutex_, never after it.
    std::mutex write_mutex_;
    // Write side: one scratch buffer, header room in front of the report payload.
    std::vector<std::uint8_t> scratch_;
    void* pending_user_{};
    Completion pending_completion_{};
    bool pending_{false};
    int pending_node_{-1};
    std::uint16_t pending_hid_{};
};

} // namespace adb::transport
