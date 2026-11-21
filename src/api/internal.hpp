// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
#pragma once

/*
 * This file owns the private C-handle representations and shared invariants.
 * It contains no public ABI declarations beyond the opaque tag definitions.
 */

#include "adbhid.h"
#include "adbhid_frames.h"
#include "hid/report_layout.hpp"
#include "hid/validator.hpp"
#include "transport/transport.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <variant>
#include <vector>

namespace adb::detail {

struct KeyboardConfig {
    adbhid_keyboard_options options{};
};

struct MouseConfig {
    adbhid_mouse_options options{};
};

struct ConsumerConfig {
    adbhid_toggle_options options{};
    std::vector<std::uint16_t> allowed_usages;
    std::vector<adbhid_usage_semantic> usage_semantics;
    std::vector<std::string> expected_linux_event_types;
    std::vector<std::string> expected_linux_codes;
};

struct GamepadAxisConfig {
    adbhid_gamepad_axis_option axis{};
    std::string expected_linux_code;
    std::string expected_android_axis;
};

struct GamepadConfig {
    adbhid_gamepad_options options{};
    std::vector<GamepadAxisConfig> axes;
};

/* Profile-agnostic contact-field representation shared by Touchscreen and
 * Touchpad. button_count is always here; Touchscreen always passes zero, so
 * the button state machine below needs no profile_kind branch. */
struct TouchFields {
    adbhid_report_id_option report_id{};
    std::uint32_t maximum_contacts{};
    std::uint32_t contacts_per_report{};
    adbhid_integer_field contact_id{};
    adbhid_integer_field x{};
    adbhid_integer_field y{};
    adbhid_integer_field contact_count{};
    std::uint32_t enable_pressure{};
    adbhid_integer_field pressure{};
    std::uint32_t enable_width{};
    adbhid_integer_field width{};
    std::uint32_t enable_height{};
    adbhid_integer_field height{};
    std::uint32_t enable_azimuth{};
    adbhid_integer_field azimuth{};
    std::uint32_t enable_scan_time{};
    adbhid_integer_field scan_time{};
    std::uint32_t scan_time_unit_100us{};
    std::uint32_t enable_contact_count_maximum_feature_declaration{};
    std::uint32_t enable_multi_packet_frames{};
    std::uint32_t button_count{};
};

struct TouchConfig {
    TouchFields fields{};
};

struct PenConfig {
    adbhid_pen_options options{};
    std::vector<std::uint16_t> barrel_usages;
};

struct RawConfig {
    std::vector<adbhid_raw_report> reports;
    std::vector<std::uint8_t> trailing_valid_masks;
};

/* Fixed-size diagnostics may cross from the internal event thread to an
 * application thread and may outlive a consumed Device handle. All strings
 * stored here are static literals; this latch never allocates. */
struct DeferredError {
    adb::transport::ErrorInfo transport{};
    const char* field{};
    const char* reason{};
    std::uint16_t report_id{};
    std::uint16_t node_id{};
    bool pending{};
};

/* One uhid device of a Device: the Nodes that share it, in open order, and what the phone has for
 * them. Nodes with the same number in adbhid_node_placement share it, and must have one identity.
 */
struct Registration {
    std::uint32_t number{};
    /* The device number the phone has now, or 0 when it has none. */
    std::uint16_t applied_hid_id{};
    /* A destroy for this number failed, so the phone may still have it: send it again first. */
    std::uint16_t owed_hid_id{};
    /* The members differ from what the phone has: a batch, or a failed step, left work to do. */
    bool stale{};
    std::vector<struct ::adbhid_node*> members;
};

using SpecConfig = std::variant<std::monostate, KeyboardConfig, MouseConfig, ConsumerConfig,
                                GamepadConfig, TouchConfig, PenConfig, RawConfig>;

// One touch contact as the state machine keeps it; not part of the public ABI.
struct TouchContact {
    std::uint32_t contact_id;
    std::int32_t x;
    std::int32_t y;
    std::int32_t pressure;
    std::int32_t width;
    std::int32_t height;
    std::int32_t azimuth;
};

enum class ContactPhase : std::uint8_t { none, down, up };

struct ContactState {
    ContactPhase phase{ContactPhase::none};
    TouchContact sample{};
    /* A Down edge must reach one accepted frame before Up may replace it. */
    bool lifecycle_transition_pending{};
};

struct KeyboardState {
    std::vector<std::uint8_t> pressed_bitmap;
    std::vector<std::uint8_t> key_transitions;
    std::size_t pressed_bitmap_count{};
    std::uint8_t modifiers{};
    std::uint8_t modifier_transitions{};
};

struct MouseState {
    std::vector<std::uint8_t> buttons;
    std::vector<std::uint8_t> button_transitions;
    std::int64_t dx{};
    std::int64_t dy{};
    std::int64_t wheel{};
    std::int64_t pan{};
};

struct ConsumerState {
    // One entry per allowed Usage, in allow-list order.
    std::vector<std::uint8_t> pressed;
    std::vector<std::uint8_t> transitions;
};

struct GamepadState {
    std::vector<std::int32_t> axes;
    std::vector<std::uint8_t> buttons;
    std::vector<std::uint8_t> button_transitions;
    bool hat_has_direction{};
    std::int32_t hat{};
    bool hat_transition_pending{};
};

struct TouchState {
    std::array<ContactState, 16> contacts{};
    std::vector<std::uint8_t> buttons;
    std::vector<std::uint8_t> button_transitions;
    std::uint32_t scan_time{};
    std::size_t packet_cursor{};
    std::chrono::steady_clock::time_point scan_epoch{};
    bool scan_epoch_active{};
};

struct PenState {
    adbhid_pen_sample desired{};
    adbhid_pen_sample emitted{};
    std::uint32_t barrel_transitions{};
    bool tool_switch_departure{};
    bool in_range_transition_pending{};
    bool tip_transition_pending{};
    bool eraser_transition_pending{};
};

struct BatteryState {
    bool has_value{};
    std::int32_t strength{};
};

struct RawState {
    const std::uint8_t* pending{};
    std::size_t pending_length{};
};

using NodeState = std::variant<std::monostate, KeyboardState, MouseState, ConsumerState,
                               GamepadState, TouchState, PenState, RawState>;

void set_error(adbhid_result result, const char* field, const char* reason,
               std::int32_t native_status = 0, std::int32_t request = 0, std::uint16_t hid_id = 0,
               std::uint16_t report_id = 0, std::uint32_t offset = 0,
               std::uint32_t length = 0) noexcept;
void clear_error() noexcept;
/* Records which Node the last error concerns (adbhid_error_detail.node_id). */
void set_error_node(std::uint16_t node_id) noexcept;
adbhid_result finish_result(adbhid_result result, const char* field, const char* reason,
                            std::int32_t native_status = 0, std::int32_t request = 0,
                            std::uint16_t hid_id = 0, std::uint16_t report_id = 0,
                            std::uint32_t offset = 0, std::uint32_t length = 0) noexcept;
const char* result_name(adbhid_result result) noexcept;
bool retain_spec(struct adbhid_spec* spec) noexcept;
bool release_spec(struct adbhid_spec* spec) noexcept;
void emit_log(const struct adbhid_context* context, adbhid_log_level level,
              const char* message) noexcept;

struct LogEventStatus {
    adbhid_result result{ADBHID_OK};
    std::int32_t native_status{};
    std::int32_t request{};
    std::uint32_t offset{};
    std::uint32_t length{};
};

void log_event(const struct adbhid_context* context, adbhid_log_level level, const char* event,
               const struct adbhid_device* device, const struct adbhid_node* node,
               LogEventStatus status = {}) noexcept;

/* The event mode is fixed before a Context or Node becomes observable. A null
 * mutex therefore selects the caller-serialized fast path without acquiring a
 * lock; internal-thread mode stores the corresponding mutex here. */
class ModeMutexGuard final {
  public:
    explicit ModeMutexGuard(std::mutex* mutex) : mutex_(mutex) {
        if (mutex_ != nullptr) {
            mutex_->lock();
        }
    }

    ~ModeMutexGuard() noexcept {
        if (mutex_ != nullptr) {
            mutex_->unlock();
        }
    }

    ModeMutexGuard(const ModeMutexGuard&) = delete;
    ModeMutexGuard& operator=(const ModeMutexGuard&) = delete;

  private:
    std::mutex* mutex_{};
};

bool valid_boolean(std::uint32_t value) noexcept;
bool valid_struct(const void* value, std::uint32_t actual_size, std::uint32_t expected_size,
                  const char* field) noexcept;

adbhid_result serialize_node(struct adbhid_node* node, std::uint8_t* report, std::size_t capacity,
                             std::size_t* report_length) noexcept;
adbhid_result validate_serialized_report(const struct adbhid_spec* spec, const std::uint8_t* report,
                                         std::size_t report_length) noexcept;
adbhid_result validate_serialized_report(const struct adbhid_spec* spec,
                                         const adb::hid::ReportLayout& layout,
                                         const std::uint8_t* report,
                                         std::size_t report_length) noexcept;
adbhid_result serialize_battery(const struct adbhid_node* node, std::uint8_t* report,
                                std::size_t capacity, std::size_t* report_length) noexcept;
void transfer_complete(void* user, adbhid_result result, std::int32_t native_status) noexcept;

} // namespace adb::detail

struct adbhid_spec {
    std::atomic<std::uint32_t> references{1U};
    adbhid_profile_kind kind{};
    adbhid_android_status android_status{};
    std::vector<std::uint8_t> descriptor;
    adb::hid::ReportLayout layout;
    adb::hid::DescriptorRequirements requirements;
    std::vector<adbhid_report_capability> report_capabilities;
    adb::detail::SpecConfig config;
    // The optional battery report: a second Input report with its own layout.
    bool has_battery{};
    adbhid_battery_report battery{};
    adb::hid::ReportLayout battery_layout;
};

struct adbhid_context {
    adb::transport::Runtime* runtime{};
    adbhid_context_options options{};
    std::vector<struct adbhid_device*> devices;
    std::vector<struct adbhid_device*> graveyard;
    // Read without the Context mutex so an idle poll never locks just to find
    // the graveyard empty, which is the state of every ordinary send cycle.
    std::atomic<std::size_t> graveyard_size{0U};
    std::atomic<bool> stop_event_thread{false};
    std::atomic<bool> event_thread_failed{false};
    std::atomic<bool> event_thread_exited{false};
    std::thread event_thread;
    std::mutex mutex;
    std::mutex* active_state_mutex{};
    std::condition_variable graveyard_cv;
    adb::detail::DeferredError deferred_error;
    // Unlike ordinary first-error delivery, an event-thread termination is a
    // persistent fatal state: accepting more asynchronous work would leave it
    // without an event pump.
    adb::detail::DeferredError event_thread_error;
#if defined(ADBHID_CHECK_SERIALIZATION)
    // The thread inside a call on this Context, and how deep (a public call
    // may make another). Only that thread touches call_depth.
    std::atomic<std::thread::id> call_thread{};
    std::uint32_t call_depth{};
#endif
};

struct adbhid_discovery_entry {
    adb::transport::Candidate candidate;
    adbhid_device_info public_info{};
};

struct adbhid_discovery {
    std::vector<adbhid_discovery_entry> entries;
};

struct adbhid_device {
    adbhid_context* context{};
    adb::transport::Device* transport{};
    adb::transport::DeviceConfig config{};
    // The waits of the close call that consumed this Device, kept for a teardown
    // the Context graveyard finishes later.
    std::uint32_t close_control_timeout_ms{};
    std::uint32_t close_drain_timeout_ms{};
    adbhid_linux_hid_policy linux_hid{};
    bool validate_reports{};
    // The library's numbers for the uhid devices: from 1, never reused while the Device is open.
    std::uint32_t next_hid_id{1U};
    std::vector<struct adbhid_node*> nodes;
    // Registrations by caller number, and the stale ones in the order they first changed.
    std::vector<std::unique_ptr<adb::detail::Registration>> registrations;
    std::vector<adb::detail::Registration*> stale_order;
    bool in_batch{};
    // The library's Node numbers: from 1, never reused while the Device is open.
    std::uint16_t next_node_id{1U};
    std::atomic<bool> closing{false};
    adbhid_result close_result{ADBHID_OK};
    adb::detail::DeferredError close_error;
    // Pool-slot release signal. Every report completion bumps the generation
    // (its slot is already free by then); a submit_blocking caller that found
    // every slot taken waits for the next bump instead of polling.
    std::mutex slot_mutex;
    std::condition_variable slot_cv;
    std::atomic<std::uint32_t> slot_waiters{0U};
    std::atomic<std::uint64_t> slot_generation{0U};
};

struct adbhid_node {
    adbhid_device* device{};
    adbhid_spec* spec{};
    adb::detail::NodeState state;
    std::uint16_t node_id{};
    // The HID ID of the Node's registration while the phone has it, else 0 (staged or unapplied).
    std::uint16_t hid_id{};
    adb::detail::Registration* registration{};
    // What the Node's placement gave: the identity of its uhid device and the GET_REPORT answers.
    adb::transport::Identity identity;
    std::vector<adb::transport::FeatureAnswer> features;
    std::atomic<bool> transfer_inflight{false};
    std::atomic<std::uint32_t> completion_waiters{0U};
    std::mutex completion_mutex;
    std::mutex* active_completion_mutex{};
    std::condition_variable completion_cv;
    std::atomic<adbhid_result> completion_result{ADBHID_OK};
    std::atomic<std::int32_t> completion_native_status{0};
    std::atomic<std::uint32_t> completion_report_length{0U};
    std::atomic<std::uint16_t> completion_report_id{0U};
    std::int64_t submitted_dx{};
    std::int64_t submitted_dy{};
    std::int64_t submitted_wheel{};
    std::int64_t submitted_pan{};
    std::size_t submitted_report_length{};
    std::uint16_t submitted_report_id{};
    std::size_t submitted_touch_count{};
    bool submitted_touch_final_packet{};
    bool submitted_non_neutral{};
    bool emitted_non_neutral{};
    // Registration alone sends nothing; only a real mutation marks the Node.
    bool dirty{false};
    // The battery report of a Spec that has one. It is sent only when there
    // is no input report to send; has_value says a level was ever set.
    adb::detail::BatteryState battery{};
    bool battery_dirty{false};
    bool submitted_battery{false};
    bool closed{false};
};

#if defined(ADBHID_CHECK_SERIALIZATION)
namespace adb::detail {

[[noreturn]] void serialization_violation(const char* api) noexcept;

/* Debugging aid for the caller-serialization contract: two threads inside
 * calls on one Context end the process with the name of the second call.
 * It is not a lock and exists only in ADBHID_CHECK_SERIALIZATION builds. */
class SerializationCheck final {
  public:
    SerializationCheck(adbhid_context* context, const char* api) noexcept : context_(context) {
        if (context_ == nullptr) {
            return;
        }
        const std::thread::id self = std::this_thread::get_id();
        std::thread::id holder{};
        if (context_->call_thread.compare_exchange_strong(holder, self,
                                                          std::memory_order_acq_rel)) {
            context_->call_depth = 1U;
        } else if (holder == self) {
            ++context_->call_depth;
        } else {
            serialization_violation(api);
        }
    }

    ~SerializationCheck() noexcept {
        if (context_ != nullptr && --context_->call_depth == 0U) {
            context_->call_thread.store(std::thread::id{}, std::memory_order_release);
        }
    }

    SerializationCheck(const SerializationCheck&) = delete;
    SerializationCheck& operator=(const SerializationCheck&) = delete;

    // For a call that may free the Context: checks, holds nothing.
    static void probe(const adbhid_context* context, const char* api) noexcept {
        if (context == nullptr) {
            return;
        }
        const std::thread::id holder = context->call_thread.load(std::memory_order_acquire);
        if (holder != std::thread::id{} && holder != std::this_thread::get_id()) {
            serialization_violation(api);
        }
    }

  private:
    adbhid_context* context_{};
};

inline adbhid_context* serialization_context(const adbhid_device* device) noexcept {
    return device != nullptr ? device->context : nullptr;
}

inline adbhid_context* serialization_context(const adbhid_node* node) noexcept {
    // A closed Node may outlive its Device.
    return node != nullptr && !node->closed ? serialization_context(node->device) : nullptr;
}

inline adbhid_context* serialization_context(const adbhid_channel* channel) noexcept {
    return channel != nullptr ? serialization_context(channel->device) : nullptr;
}

// Channel reads and writes belong to the Context domain only in caller-poll mode.
inline adbhid_context* serialization_context_caller_poll(const adbhid_channel* channel) noexcept {
    adbhid_context* context = serialization_context(channel);
    if (context != nullptr && context->options.event_mode != ADBHID_EVENT_CALLER_POLL) {
        return nullptr;
    }
    return context;
}

} // namespace adb::detail

#define ADBHID_SERIALIZED(context_expr, api)                                                       \
    const ::adb::detail::SerializationCheck adbhid_serialization_check_((context_expr), (api))
#define ADBHID_SERIALIZED_PROBE(context_expr, api)                                                 \
    ::adb::detail::SerializationCheck::probe((context_expr), (api))
#else
#define ADBHID_SERIALIZED(context_expr, api) static_cast<void>(0)
#define ADBHID_SERIALIZED_PROBE(context_expr, api) static_cast<void>(0)
#endif
