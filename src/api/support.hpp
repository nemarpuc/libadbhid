// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
#pragma once

/*
 * Helpers shared by the translation units of the C ABI, and the macros that keep exceptions
 * from crossing it.
 */

#include "api/internal.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <new>

#define ADBHID_C_RESULT_CATCH(api_name)                                                            \
    catch (const std::bad_alloc&) {                                                                \
        ::adb::detail::set_error(ADBHID_ERR_INTERNAL, api_name,                                    \
                                 "Memory allocation failed inside the public C ABI call.");        \
        return ADBHID_ERR_INTERNAL;                                                                \
    }                                                                                              \
    catch (...) {                                                                                  \
        ::adb::detail::set_error(                                                                  \
            ADBHID_ERR_INTERNAL, api_name,                                                         \
            "An internal C++ operation failed inside the public C ABI call.");                     \
        return ADBHID_ERR_INTERNAL;                                                                \
    }

#define ADBHID_C_VALUE_CATCH(api_name, fallback)                                                   \
    catch (const std::bad_alloc&) {                                                                \
        ::adb::detail::set_error(ADBHID_ERR_INTERNAL, api_name,                                    \
                                 "Memory allocation failed inside the public C ABI call.");        \
        return fallback;                                                                           \
    }                                                                                              \
    catch (...) {                                                                                  \
        ::adb::detail::set_error(                                                                  \
            ADBHID_ERR_INTERNAL, api_name,                                                         \
            "An internal C++ operation failed inside the public C ABI call.");                     \
        return fallback;                                                                           \
    }

#define ADBHID_C_VOID_CATCH(api_name)                                                              \
    catch (const std::bad_alloc&) {                                                                \
        ::adb::detail::set_error(ADBHID_ERR_INTERNAL, api_name,                                    \
                                 "Memory allocation failed inside the public C ABI call.");        \
    }                                                                                              \
    catch (...) {                                                                                  \
        ::adb::detail::set_error(                                                                  \
            ADBHID_ERR_INTERNAL, api_name,                                                         \
            "An internal C++ operation failed inside the public C ABI call.");                     \
    }

namespace adb::detail {

// ---- context_ops.cpp: deferred errors, option checks, the graveyard and HID IDs ----

adbhid_result finish_transport_result(adbhid_result result, const char* field, const char* reason,
                                      const adbhid_node* node = nullptr,
                                      std::int32_t fallback_request = 0,
                                      std::uint32_t fallback_offset = 0U,
                                      std::uint32_t fallback_length = 0U) noexcept;

struct DeferredErrorInput {
    adb::transport::ErrorInfo transport{};
    const char* field{};
    const char* reason{};
    std::uint16_t report_id{};
    std::uint16_t node_id{};
};

DeferredError make_deferred_error(DeferredErrorInput input) noexcept;

DeferredError current_deferred_error(adbhid_result result, const char* field, const char* reason,
                                     const adbhid_node* node = nullptr,
                                     std::int32_t fallback_request = 0,
                                     std::uint32_t fallback_offset = 0U,
                                     std::uint32_t fallback_length = 0U) noexcept;

adbhid_result publish_deferred_error(const DeferredError& error) noexcept;

void latch_context_error(adbhid_context* context, const DeferredError& error) noexcept;

bool peek_context_error(adbhid_context* context, DeferredError* output) noexcept;

bool take_context_error(adbhid_context* context, DeferredError* output) noexcept;

void latch_terminal_event_error(adbhid_context* context, const DeferredError& error) noexcept;

void request_event_thread_stop(adbhid_context* context) noexcept;

bool peek_terminal_event_error(adbhid_context* context, DeferredError* output) noexcept;

adbhid_result preflight_context(adbhid_context* context) noexcept;

adbhid_result validate_context_options(const adbhid_context_options* options) noexcept;

adbhid_result prepare_device_options(const adbhid_device_options* options,
                                     adbhid_device_options* effective) noexcept;

adb::transport::Candidate copy_candidate(const adbhid_device_info& info);

adb::transport::DeviceConfig copy_config(const adbhid_device_options& options,
                                         adbhid_event_mode event_mode);

bool timeout_is_set(std::uint32_t value, const char* field) noexcept;

// Whether the reports of the Node's uhid device start with a Report ID. Nodes that share a
// registration always have IDs, because their descriptors are joined by them.
bool node_uses_report_ids(const struct adbhid_node* node) noexcept;

// A non-null, correctly sized adbhid_commit_timeouts with both waits set.
adbhid_result check_commit_timeouts(const adbhid_commit_timeouts* timeouts) noexcept;

void refresh_discovery_views(adbhid_discovery* discovery) noexcept;

void park_in_graveyard(adbhid_context* context, adbhid_device* device) noexcept;

void reap_graveyard(adbhid_context* context) noexcept;

bool graveyard_empty(adbhid_context* context) noexcept;

adbhid_device* last_active_device(adbhid_context* context) noexcept;

adbhid_result allocate_hid_id(adbhid_device* device, std::uint16_t* hid_id) noexcept;

adbhid_result check_identity(const adbhid_node_placement& placement) noexcept;

// The limits of the Device that a descriptor of this size and these requirements must meet. A
// joined descriptor is checked with it as a single Spec's is.
adbhid_result check_descriptor_fits_device(const adbhid_device* device,
                                           std::size_t descriptor_bytes,
                                           const adb::hid::DescriptorRequirements& needs) noexcept;

adbhid_result check_spec_fits_device(const adbhid_device* device, const adbhid_spec* spec) noexcept;

// ---- node_ops.cpp: report state, completion and the drain and teardown sequence ----

std::uint16_t report_id(const adbhid_node* node) noexcept;

const char* completion_reason(adbhid_result result) noexcept;

// Records and returns why a Node with no HID device on the phone cannot send: it is staged or its
// last step failed (BUSY), or the device is gone (NO_DEVICE).
adbhid_result unregistered_node_error(const adbhid_node* node) noexcept;

adbhid_result consume_completion(adbhid_node* node, const char* field) noexcept;

adbhid_result initialize_node_state(adbhid_node* node);

// ---- profiles/neutral.cpp ----

// Puts the Node's state at rest and marks it dirty when a neutral report must still be sent.
void make_neutral(adbhid_node* node) noexcept;

bool has_non_neutral_state(const adbhid_node* node) noexcept;

adbhid_result poll_until_idle(adbhid_node* node, std::uint32_t timeout_ms,
                              bool drop_battery = false);

std::uint32_t remaining_milliseconds(std::chrono::steady_clock::time_point deadline) noexcept;

// The part of closing that leaves the Node's registration alone: finishes a started touch frame and
// sends the neutral report. ADBHID_CLOSE_PENDING while a report of the Node is still in flight at
// the deadline (the error detail says so); otherwise the first error of a step, which does not stop
// the next. Device teardown uses it for each Node and unregisters each registration once.
adbhid_result drain_node_for_close(adbhid_node* node,
                                   std::chrono::steady_clock::time_point deadline) noexcept;

adbhid_result close_live_node_until(adbhid_node* node,
                                    std::chrono::steady_clock::time_point deadline,
                                    const adbhid_commit_timeouts& timeouts);

// ---- registration_ops.cpp: making the phone's HID devices match the open Nodes ----

Registration* find_registration(adbhid_device* device, std::uint32_t number) noexcept;

// Records that the registration's members differ from what the phone has. May allocate.
void mark_stale(adbhid_device* device, Registration* registration);

// The checks of a registration that need no I/O: its Specs may share a HID ID, and the joined
// descriptor fits the Device's policies. Sets the error detail on a refusal.
adbhid_result check_registration(const adbhid_device* device, const Registration* registration);

// Makes the phone's HID ID match the registration's members (the steps are in the file's header).
// A refusal or a failed step leaves it stale; the error detail names the step.
adbhid_result apply_registration(adbhid_device* device, Registration* registration,
                                 const adbhid_commit_timeouts& timeouts);

// Applies every stale registration in the order of its first change; the first error is returned
// and a failed registration does not stop the next one.
adbhid_result commit_device(adbhid_device* device, const adbhid_commit_timeouts& timeouts);

// Drops registrations with no member and nothing on the phone.
void forget_empty_registrations(adbhid_device* device) noexcept;

// ---- device_ops.cpp: Device teardown, Node storage and the first-error latch of a close ----

void remember_close_error(adbhid_device* device, const DeferredError& error) noexcept;

void remember_current_close_error(adbhid_device* device, adbhid_result result, const char* field,
                                  const char* reason, const adbhid_node* node = nullptr,
                                  std::int32_t fallback_request = 0,
                                  std::uint32_t fallback_offset = 0U,
                                  std::uint32_t fallback_length = 0U) noexcept;

void release_node_storage(adbhid_node* node) noexcept;

void remember_terminal_completion(adbhid_device* device, adbhid_node* node) noexcept;

bool graph_drained(const adbhid_device* device) noexcept;

bool wait_for_report_drain(adbhid_device* device, std::chrono::steady_clock::time_point deadline,
                           adbhid_result* poll_error) noexcept;

DeferredError destroy_drained_device(adbhid_device* device) noexcept;

adbhid_result device_close_impl(adbhid_device* device, bool* consumed,
                                // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
                                std::uint32_t control_timeout_ms, std::uint32_t drain_timeout_ms);

} // namespace adb::detail
