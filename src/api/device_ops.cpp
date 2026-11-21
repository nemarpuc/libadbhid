// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * Device-side internals of the C ABI: the teardown of a Device and its children, the first-error
 * latch of a close, and the release of Node storage.
 */

#include "api/support.hpp"

#include <algorithm>
#include <chrono>
#include <new>
#include <thread>

using adb::detail::current_deferred_error;
using adb::detail::DeferredErrorInput;
using adb::detail::drain_node_for_close;
using adb::detail::finish_transport_result;
using adb::detail::make_deferred_error;
using adb::detail::park_in_graveyard;
using adb::detail::publish_deferred_error;
using adb::detail::remaining_milliseconds;
using adb::detail::set_error;

namespace adb::detail {

void remember_close_error(adbhid_device* device, const adb::detail::DeferredError& error) noexcept {
    if (device == nullptr || !error.pending || error.transport.result == ADBHID_OK ||
        device->close_error.pending) {
        return;
    }
    device->close_error = error;
    device->close_result = error.transport.result;
}

void remember_current_close_error(adbhid_device* device, const adbhid_result result,
                                  const char* field, const char* reason, const adbhid_node* node,
                                  const std::int32_t fallback_request,
                                  const std::uint32_t fallback_offset,
                                  const std::uint32_t fallback_length) noexcept {
    if (result == ADBHID_OK || result == ADBHID_CLOSE_PENDING)
        return;
    remember_close_error(device,
                         current_deferred_error(result, field, reason, node, fallback_request,
                                                fallback_offset, fallback_length));
}

void release_node_storage(adbhid_node* node) noexcept {
    if (node == nullptr) {
        return;
    }
    // Only internal-thread mode can race Node teardown against its callback.
    // Caller-poll callbacks execute inside the caller's synchronization domain,
    // so its null active mutex deliberately keeps teardown lock-free too.
    { const adb::detail::ModeMutexGuard callback_exit(node->active_completion_mutex); }
    node->closed = true;
    static_cast<void>(adb::detail::release_spec(node->spec));
    node->spec = nullptr;
    node->device = nullptr;
    delete node;
}

void remember_terminal_completion(adbhid_device* device, adbhid_node* node) noexcept {
    if (device == nullptr || node == nullptr)
        return;
    const adbhid_result result =
        node->completion_result.exchange(ADBHID_OK, std::memory_order_acq_rel);
    const std::int32_t native_status =
        node->completion_native_status.exchange(0, std::memory_order_relaxed);
    const std::uint32_t length =
        node->completion_report_length.exchange(0U, std::memory_order_relaxed);
    const std::uint16_t completed_report_id =
        node->completion_report_id.exchange(0U, std::memory_order_relaxed);
    if (result == ADBHID_OK || adb::transport::is_cancelled_completion_status(native_status)) {
        return;
    }
    remember_close_error(
        device,
        make_deferred_error(DeferredErrorInput{
            adb::transport::ErrorInfo{result, native_status, ADBHID_FRAME_INPUT, node->hid_id, 0U,
                                      length},
            "node.completion", completion_reason(result), completed_report_id, node->node_id}));
}

// A Device graph may be freed once its connection has nothing left to deliver. Reports complete
// as they are written, so this holds as soon as the transport says so.
bool graph_drained(const adbhid_device* device) noexcept {
    return device != nullptr && device->transport != nullptr && device->transport->drained();
}

bool wait_for_report_drain(adbhid_device* device,
                           const std::chrono::steady_clock::time_point deadline,
                           adbhid_result* poll_error) noexcept {
    *poll_error = ADBHID_OK;
    while (!device->transport->drained()) {
        if (remaining_milliseconds(deadline) == 0U) {
            return false;
        }
        if (device->context->options.event_mode == ADBHID_EVENT_CALLER_POLL) {
            const adbhid_result poll = device->context->runtime->poll(1U);
            if (poll != ADBHID_OK) {
                *poll_error = poll;
                return false;
            }
        } else {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }
    return true;
}

adb::detail::DeferredError destroy_drained_device(adbhid_device* device) noexcept {
    if (!graph_drained(device)) {
        return make_deferred_error(
            DeferredErrorInput{adb::transport::ErrorInfo{ADBHID_CLOSE_PENDING, 0, 0, 0U, 0U, 0U},
                               "device.close", "Terminal transfer callbacks have not drained."});
    }

    // One destroy for each uhid device the phone has, owed or applied, however many Nodes share it.
    if (device->transport->present()) {
        for (const auto& registration : device->registrations) {
            for (const std::uint16_t hid_id :
                 {registration->owed_hid_id, registration->applied_hid_id}) {
                if (hid_id == 0U) {
                    continue;
                }
                const adbhid_result unregister =
                    device->transport->unregister_hid(hid_id, device->close_control_timeout_ms);
                if (unregister != ADBHID_OK && unregister != ADBHID_ERR_NO_DEVICE) {
                    remember_current_close_error(device, unregister, "node.unregister",
                                                 "Destroying a uhid device failed during Device "
                                                 "teardown.",
                                                 nullptr, ADBHID_FRAME_DESTROY);
                }
            }
        }
    }
    while (!device->nodes.empty()) {
        adbhid_node* node = device->nodes.back();
        device->nodes.pop_back();
        node->closed = true;
        remember_terminal_completion(device, node);
        node->registration = nullptr;
        release_node_storage(node);
    }
    device->registrations.clear();
    device->stale_order.clear();

    // End the agent: its uhid devices go with it.
    if (device->transport->present()) {
        const adbhid_result ended = device->transport->close(device->close_control_timeout_ms);
        if (ended != ADBHID_OK && ended != ADBHID_ERR_NO_DEVICE) {
            remember_current_close_error(device, ended, "device.agent",
                                         "The agent did not end within the control timeout.");
        }
    }

    const adb::detail::DeferredError outcome = device->close_error;
    const adbhid_result result = outcome.pending ? outcome.transport.result : ADBHID_OK;
    adb::detail::log_event(device->context,
                           result == ADBHID_OK ? ADBHID_LOG_INFO : ADBHID_LOG_ERROR, "device_close",
                           device, nullptr, adb::detail::LogEventStatus{result});
    delete device->transport;
    device->transport = nullptr;
    device->context = nullptr;
    delete device;
    return outcome;
}

adbhid_result device_close_impl(adbhid_device* device, bool* consumed,
                                // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
                                const std::uint32_t control_timeout_ms,
                                const std::uint32_t drain_timeout_ms) try {
    adb::detail::clear_error();
    if (consumed == nullptr) {
        set_error(ADBHID_ERR_INTERNAL, "device.close",
                  "The internal Device ownership result pointer is null.");
        return ADBHID_ERR_INTERNAL;
    }
    *consumed = false;
    if (device == nullptr || device->transport == nullptr || device->context == nullptr) {
        set_error(ADBHID_ERR_PARAM, "device.close",
                  "A live Device attached to its Context and transport is required.");
        return ADBHID_ERR_PARAM;
    }
    adbhid_context* context = device->context;
    // Device open reserves both Context vectors for every live graph. Moving
    // this pointer from devices to graveyard therefore cannot allocate after
    // the closing flag consumes the public handle.
    {
        const adb::detail::ModeMutexGuard guard(context->active_state_mutex);
        bool expected = false;
        if (!device->closing.compare_exchange_strong(expected, true, std::memory_order_acq_rel,
                                                     std::memory_order_acquire)) {
            set_error(ADBHID_ERR_PARAM, "device.close",
                      "The Device handle was already consumed by an earlier close call.");
            return ADBHID_ERR_PARAM;
        }
        auto& devices = context->devices;
        devices.erase(std::remove(devices.begin(), devices.end(), device), devices.end());
        *consumed = true;
        // The Context graveyard may finish this teardown after the call returns.
        device->close_control_timeout_ms = control_timeout_ms;
        device->close_drain_timeout_ms = drain_timeout_ms;
    }

    const auto deadline = std::chrono::steady_clock::now() +
                          std::chrono::milliseconds(device->close_drain_timeout_ms);
    try {
        // The Nodes' neutral reports go out here; their registrations are unregistered once each
        // when the Device is destroyed. A Node whose report is still in flight, and the ones not
        // drained yet, stay for the graveyard.
        for (auto node = device->nodes.rbegin(); node != device->nodes.rend(); ++node) {
            const adbhid_result result = drain_node_for_close(*node, deadline);
            if (result == ADBHID_CLOSE_PENDING)
                break;
            remember_current_close_error(device, result, "node.close",
                                         "A Node close step failed during Device teardown.");
        }
    } catch (const std::bad_alloc&) {
        remember_close_error(
            device,
            make_deferred_error(DeferredErrorInput{
                adb::transport::ErrorInfo{ADBHID_ERR_INTERNAL, 0, 0, 0U, 0U, 0U}, "device.close",
                "Memory allocation failed after Device ownership was consumed; teardown "
                "continued."}));
    } catch (...) {
        remember_close_error(
            device,
            make_deferred_error(DeferredErrorInput{
                adb::transport::ErrorInfo{ADBHID_ERR_INTERNAL, 0, 0, 0U, 0U, 0U}, "device.close",
                "An internal operation failed after Device ownership was consumed; teardown "
                "continued."}));
    }

    const adbhid_result cancel = device->transport->cancel_all();
    if (cancel != ADBHID_OK && cancel != ADBHID_ERR_NO_DEVICE) {
        remember_current_close_error(device, cancel, "device.cancel",
                                     "Cancelling the Device's reports failed.", nullptr,
                                     ADBHID_FRAME_INPUT);
    }
    for (adbhid_node* node : device->nodes) {
        node->closed = true;
    }
    if (context->options.event_mode == ADBHID_EVENT_INTERNAL_THREAD) {
        // A Node close returns as soon as its last completion has published,
        // while the event thread may still be returning from that callback.
        // Give it what is left of the drain budget instead of parking a Device
        // whose transfers have all completed.
        while (!graph_drained(device) && remaining_milliseconds(deadline) != 0U) {
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    if (graph_drained(device)) {
        const adb::detail::DeferredError outcome = destroy_drained_device(device);
        return publish_deferred_error(outcome);
    }

    // The Context finishes the teardown once the callbacks have run (nodes and retained Specs are
    // their user_data); adbhid_context_poll and adbhid_context_destroy report its errors.
    adb::detail::log_event(context, ADBHID_LOG_INFO, "device_close_pending", device, nullptr,
                           adb::detail::LogEventStatus{ADBHID_CLOSE_PENDING});
    adb::detail::clear_error();
    // In internal-thread mode the event thread may reap the Device as soon as it is published.
    park_in_graveyard(context, device);
    return ADBHID_OK;
}
ADBHID_C_RESULT_CATCH("device.close")

} // namespace adb::detail
