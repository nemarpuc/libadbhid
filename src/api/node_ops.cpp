// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * Node-side internals shared by the C ABI entry points: report state, neutralizing, and the
 * drain and teardown sequence of Nodes, Channels and Devices.
 */

#include "api/support.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <limits>
#include <new>
#include <thread>
#include <utility>

using adb::detail::close_live_node_until;
using adb::detail::completion_reason;
using adb::detail::consume_completion;
using adb::detail::current_deferred_error;
using adb::detail::DeferredErrorInput;
using adb::detail::destroy_drained_device;
using adb::detail::device_close_impl;
using adb::detail::finish_transport_result;
using adb::detail::graph_drained;
using adb::detail::has_non_neutral_state;
using adb::detail::initialize_node_state;
using adb::detail::make_deferred_error;
using adb::detail::park_in_graveyard;
using adb::detail::poll_until_idle;
using adb::detail::preflight_context;
using adb::detail::publish_deferred_error;
using adb::detail::remaining_milliseconds;
using adb::detail::report_id;
using adb::detail::set_error;
using adb::detail::wait_for_report_drain;

namespace {

bool touch_frame_in_progress(const adbhid_node* node) noexcept {
    const auto* touch =
        node == nullptr ? nullptr : std::get_if<adb::detail::TouchState>(&node->state);
    return touch != nullptr && touch->packet_cursor != 0U;
}

} // namespace

namespace adb::detail {

bool node_uses_report_ids(const adbhid_node* node) noexcept {
    if (node == nullptr || node->spec == nullptr) {
        return false;
    }
    if (node->registration != nullptr && node->registration->members.size() > 1U) {
        return true;
    }
    const adbhid_spec* spec = node->spec;
    if (spec->kind == ADBHID_PROFILE_RAW) {
        return std::any_of(
            spec->report_capabilities.begin(), spec->report_capabilities.end(),
            [](const adbhid_report_capability& report) { return report.report_id.enabled == 1U; });
    }
    return spec->layout.has_report_id || (spec->has_battery && spec->battery_layout.has_report_id);
}

std::uint16_t report_id(const adbhid_node* node) noexcept {
    return node != nullptr && node->spec != nullptr && node->spec->layout.has_report_id
               ? node->spec->layout.report_id
               : 0U;
}

const char* completion_reason(const adbhid_result result) noexcept {
    switch (result) {
    case ADBHID_ERR_STALL:
        return "The agent refused the report (the uhid device may not exist yet); nothing was "
               "applied and the state stays pending for a resend.";
    case ADBHID_ERR_TIMEOUT:
        return "The adb connection did not accept the report in time; delivery cannot be "
               "established.";
    case ADBHID_ERR_NO_DEVICE:
        return "The device disappeared before or while the report was sent.";
    case ADBHID_ERR_OVERFLOW:
        return "The report is larger than one uhid event.";
    case ADBHID_ERR_IO:
        return "The adb connection failed while the report was written.";
    default:
        return "Sending the report failed.";
    }
}

adbhid_result consume_completion(adbhid_node* node, const char* field) noexcept {
    const adbhid_result result =
        node->completion_result.exchange(ADBHID_OK, std::memory_order_acq_rel);
    if (result == ADBHID_OK) {
        node->completion_native_status.store(0, std::memory_order_relaxed);
        node->completion_report_length.store(0U, std::memory_order_relaxed);
        node->completion_report_id.store(0U, std::memory_order_relaxed);
        return ADBHID_OK;
    }
    const std::int32_t native_status =
        node->completion_native_status.exchange(0, std::memory_order_relaxed);
    const std::uint32_t length =
        node->completion_report_length.exchange(0U, std::memory_order_relaxed);
    const std::uint16_t completed_report_id =
        node->completion_report_id.exchange(0U, std::memory_order_relaxed);
    set_error(result, field, completion_reason(result), native_status, ADBHID_FRAME_INPUT,
              node->hid_id, completed_report_id, 0U, length);
    adb::detail::set_error_node(node->node_id);
    return result;
}

// drop_battery is the close path: a battery level has no neutral value, so an
// unsent one is discarded instead of being sent on the way out.
adbhid_result poll_until_idle(adbhid_node* node, const std::uint32_t timeout_ms,
                              const bool drop_battery) {
    if (timeout_ms == 0U) {
        set_error(ADBHID_ERR_UNSET_FIELD, "timeout_ms", "A nonzero timeout is required.");
        return ADBHID_ERR_UNSET_FIELD;
    }
    const adbhid_result preflight = preflight_context(node->device->context);
    if (preflight != ADBHID_OK)
        return preflight;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    do {
        // Set when every pool slot is taken by other Nodes: this Node has no
        // transfer of its own to wait for, so it waits for any slot instead.
        bool pool_busy = false;
        std::uint64_t slot_generation = 0U;
        if (!node->transfer_inflight.load(std::memory_order_acquire)) {
            const adbhid_result completion = consume_completion(node, "node.completion");
            if (completion != ADBHID_OK)
                return completion;
            if (drop_battery) {
                node->battery_dirty = false;
            }
            if (!node->dirty && !node->battery_dirty)
                return ADBHID_OK;
            slot_generation = node->device->slot_generation.load();
            // The blocking timeout also bounds each report it sends: what is left of it.
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                                  deadline - std::chrono::steady_clock::now())
                                  .count();
            const std::uint32_t send_timeout_ms = static_cast<std::uint32_t>(std::clamp<long long>(
                left, 1LL, static_cast<long long>(std::numeric_limits<std::uint32_t>::max())));
            const adbhid_result submit = adbhid_node_submit(node, send_timeout_ms);
            if (submit != ADBHID_OK && submit != ADBHID_ERR_BUSY)
                return submit;
            pool_busy = submit == ADBHID_ERR_BUSY &&
                        !node->transfer_inflight.load(std::memory_order_acquire);
        }
        if (node->device->context->options.event_mode == ADBHID_EVENT_CALLER_POLL) {
            const adbhid_result poll = node->device->context->runtime->poll(1U);
            if (poll != ADBHID_OK && poll != ADBHID_ERR_TIMEOUT) {
                return finish_transport_result(poll, "context.poll",
                                               "connection event handling failed.", node);
            }
        } else if (pool_busy) {
            // Woken by the next completion on this Device (see
            // transfer_complete()); a bump before this wait makes it return
            // at once, so no release is missed. The quantum only rechecks
            // Context errors.
            adbhid_device* device = node->device;
            std::unique_lock<std::mutex> lock(device->slot_mutex);
            device->slot_waiters.fetch_add(1U);
            const auto quantum = std::chrono::steady_clock::now() + std::chrono::milliseconds(10U);
            static_cast<void>(device->slot_cv.wait_until(
                lock, std::min(deadline, quantum), [device, slot_generation]() noexcept {
                    return device->slot_generation.load() != slot_generation;
                }));
            device->slot_waiters.fetch_sub(1U);
            lock.unlock();
            const adbhid_result event_error = preflight_context(node->device->context);
            if (event_error != ADBHID_OK)
                return event_error;
        } else {
            std::unique_lock<std::mutex> lock(node->completion_mutex);
            node->completion_waiters.fetch_add(1U, std::memory_order_acq_rel);
            const auto quantum = std::chrono::steady_clock::now() + std::chrono::milliseconds(10U);
            static_cast<void>(node->completion_cv.wait_until(
                lock, std::min(deadline, quantum), [node]() noexcept {
                    return !node->transfer_inflight.load(std::memory_order_acquire);
                }));
            node->completion_waiters.fetch_sub(1U, std::memory_order_acq_rel);
            // Do not nest the Context mutex below the per-Node completion
            // mutex. The event thread publishes Context errors independently.
            lock.unlock();
            const adbhid_result event_error = preflight_context(node->device->context);
            if (event_error != ADBHID_OK)
                return event_error;
        }
    } while (std::chrono::steady_clock::now() < deadline);
    set_error(ADBHID_ERR_TIMEOUT, "node.submit_blocking",
              "The report sequence did not reach a terminal callback before the deadline.", 0, 57,
              node->hid_id, report_id(node), 0U,
              static_cast<std::uint32_t>(node->spec->layout.wire_bytes));
    adb::detail::set_error_node(node->node_id);
    return ADBHID_ERR_TIMEOUT;
}

std::uint32_t
remaining_milliseconds(const std::chrono::steady_clock::time_point deadline) noexcept {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) {
        return 0U;
    }
    const auto remaining =
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
    if (remaining <= 0) {
        return 1U;
    }
    return remaining > static_cast<std::chrono::milliseconds::rep>(
                           std::numeric_limits<std::uint32_t>::max())
               ? std::numeric_limits<std::uint32_t>::max()
               : static_cast<std::uint32_t>(remaining);
}

adbhid_result drain_node_for_close(adbhid_node* node,
                                   const std::chrono::steady_clock::time_point deadline) noexcept {
    adbhid_device* device = node->device;
    adb::detail::DeferredError failure{};
    // Every step records its own error detail, which is kept for the first failure.
    const auto keep_first = [&](const adbhid_result result) {
        if (result != ADBHID_OK && !failure.pending)
            failure = current_deferred_error(result, "node.close", "A close step failed.", node);
    };
    const auto still_in_flight = [&]() {
        if (!node->transfer_inflight.load(std::memory_order_acquire))
            return false;
        set_error(ADBHID_CLOSE_PENDING, "node.close",
                  "A report transfer of the Node was still in flight at the close deadline.", 0, 57,
                  node->hid_id, report_id(node), 0U,
                  static_cast<std::uint32_t>(node->spec->layout.wire_bytes));
        adb::detail::set_error_node(node->node_id);
        return true;
    };

    // A touch frame that has started must be finished before the neutral frame replaces it.
    if (node->transfer_inflight.load(std::memory_order_acquire) || touch_frame_in_progress(node)) {
        const std::uint32_t remaining = remaining_milliseconds(deadline);
        if (remaining != 0U)
            keep_first(poll_until_idle(node, remaining, true));
    }
    if (still_in_flight())
        return ADBHID_CLOSE_PENDING;
    keep_first(consume_completion(node, "node.completion"));
    node->battery_dirty = false;

    // A Node the phone does not have (staged, or its registration unapplied) has nobody to tell.
    if (device->transport->present() && node->hid_id != 0U) {
        make_neutral(node);
        if (node->dirty) {
            const std::uint32_t remaining = remaining_milliseconds(deadline);
            if (remaining == 0U) {
                set_error(ADBHID_ERR_TIMEOUT, "node.close",
                          "No time was left to send the neutral report.");
                keep_first(ADBHID_ERR_TIMEOUT);
            } else {
                keep_first(poll_until_idle(node, remaining, true));
            }
            if (still_in_flight())
                return ADBHID_CLOSE_PENDING;
        }
    }
    return failure.pending ? publish_deferred_error(failure) : ADBHID_OK;
}

// The Node stays live only while a transfer of it is in flight, because the transfer's callback
// still points at it: that case returns ADBHID_CLOSE_PENDING. Every other result means the Node is
// gone. A step that fails does not stop the ones after it, and the first failure is returned.
adbhid_result close_live_node_until(adbhid_node* node,
                                    const std::chrono::steady_clock::time_point deadline,
                                    const adbhid_commit_timeouts& timeouts) {
    adbhid_device* device = node->device;
    adb::detail::Registration* registration = node->registration;
    adb::detail::DeferredError failure{};
    const auto keep_first = [&](const adbhid_result result) {
        if (result != ADBHID_OK && !failure.pending)
            failure = current_deferred_error(result, "node.close", "A close step failed.", node);
    };

    const adbhid_result drained = drain_node_for_close(node, deadline);
    if (drained == ADBHID_CLOSE_PENDING)
        return ADBHID_CLOSE_PENDING;
    keep_first(drained);

    // The Node leaves its registration. The phone's HID device still has its application until
    // the registration is applied: now, or at the end of a batch.
    auto& nodes = device->nodes;
    nodes.erase(std::remove(nodes.begin(), nodes.end(), node), nodes.end());
    if (registration != nullptr) {
        auto& members = registration->members;
        members.erase(std::remove(members.begin(), members.end(), node), members.end());
        node->registration = nullptr;
        try {
            adb::detail::mark_stale(device, registration);
        } catch (...) {
            // The registration keeps its applied state and is not queued: the next close, commit
            // or batch end applies it again. The error is the allocation failure.
            registration->stale = true;
            keep_first(ADBHID_ERR_INTERNAL);
        }
        if (!device->in_batch) {
            try {
                keep_first(adb::detail::apply_registration(device, registration, timeouts));
            } catch (...) {
                // An allocation failed while composing: the Node is gone either way, and the
                // registration stays stale for the next commit.
                registration->stale = true;
                keep_first(ADBHID_ERR_INTERNAL);
            }
            adb::detail::forget_empty_registrations(device);
        }
    }
    adb::detail::log_event(device->context, ADBHID_LOG_INFO, "node_close", device, node,
                           adb::detail::LogEventStatus{failure.transport.result, 0, 55});
    adb::detail::release_node_storage(node);
    return publish_deferred_error(failure);
}

} // namespace adb::detail
