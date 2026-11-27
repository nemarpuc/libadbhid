// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * Public C ABI: discovery and Device lifetime.
 */

#include "api/support.hpp"

#include "../../proto/adbhid_frames.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <memory>
#include <new>
#include <utility>

using adb::detail::check_commit_timeouts;
using adb::detail::commit_device;
using adb::detail::completion_reason;
using adb::detail::copy_candidate;
using adb::detail::copy_config;
using adb::detail::device_close_impl;
using adb::detail::finish_transport_result;
using adb::detail::preflight_context;
using adb::detail::prepare_device_options;
using adb::detail::refresh_discovery_views;
using adb::detail::report_id;
using adb::detail::set_error;
using adb::detail::timeout_is_set;

extern "C" {

adbhid_result ADBHID_CALL adbhid_discover(adbhid_context* context, const std::uint32_t timeout_ms,
                                          adbhid_discovery** out_discovery) try {
    ADBHID_SERIALIZED(context, "adbhid_discover");
    adb::detail::clear_error();
    if (out_discovery != nullptr)
        *out_discovery = nullptr;
    if (context == nullptr || out_discovery == nullptr) {
        set_error(ADBHID_ERR_PARAM, "discover", "A Context and an output pointer are required.");
        return ADBHID_ERR_PARAM;
    }
    if (!timeout_is_set(timeout_ms, "timeout_ms"))
        return ADBHID_ERR_UNSET_FIELD;
    const adbhid_result deferred = preflight_context(context);
    if (deferred != ADBHID_OK)
        return deferred;
    auto discovery = std::unique_ptr<adbhid_discovery>(new (std::nothrow) adbhid_discovery());
    if (discovery == nullptr) {
        set_error(ADBHID_ERR_INTERNAL, "discovery",
                  "Memory allocation for the discovery result failed.");
        return ADBHID_ERR_INTERNAL;
    }
    std::vector<adb::transport::Candidate> candidates;
    const adbhid_result result = context->runtime->discover(timeout_ms, &candidates);
    if (result != ADBHID_OK) {
        return finish_transport_result(result, "discovery",
                                       "The adb server could not list its devices.");
    }
    discovery->entries.reserve(candidates.size());
    for (auto& candidate : candidates) {
        adbhid_discovery_entry entry{};
        entry.candidate = std::move(candidate);
        discovery->entries.push_back(std::move(entry));
    }
    refresh_discovery_views(discovery.get());
    *out_discovery = discovery.release();
    adb::detail::clear_error();
    return ADBHID_OK;
}
ADBHID_C_RESULT_CATCH("discover")

std::size_t ADBHID_CALL adbhid_discovery_count(const adbhid_discovery* discovery) try {
    adb::detail::clear_error();
    if (discovery == nullptr) {
        set_error(ADBHID_ERR_PARAM, "discovery",
                  "The discovery handle is null; zero is the failure sentinel.");
        return 0U;
    }
    return discovery->entries.size();
}
ADBHID_C_VALUE_CATCH("discovery.count", 0U)

const adbhid_device_info* ADBHID_CALL adbhid_discovery_get(const adbhid_discovery* discovery,
                                                           const std::size_t index) try {
    adb::detail::clear_error();
    if (discovery == nullptr || index >= discovery->entries.size()) {
        set_error(ADBHID_ERR_PARAM, discovery == nullptr ? "discovery" : "discovery.index",
                  discovery == nullptr ? "The discovery handle is null."
                                       : "The discovery index is outside the owned result list.",
                  0, 0, 0, 0,
                  static_cast<std::uint32_t>(
                      std::min<std::size_t>(index, std::numeric_limits<std::uint32_t>::max())),
                  static_cast<std::uint32_t>(
                      std::min<std::size_t>(discovery == nullptr ? 0U : discovery->entries.size(),
                                            std::numeric_limits<std::uint32_t>::max())));
        return nullptr;
    }
    return &discovery->entries[index].public_info;
}
ADBHID_C_VALUE_CATCH("discovery.get", nullptr)

void ADBHID_CALL adbhid_discovery_destroy(adbhid_discovery* discovery) try {
    adb::detail::clear_error();
    if (discovery == nullptr) {
        set_error(ADBHID_ERR_PARAM, "discovery", "The discovery handle is null.");
        return;
    }
    delete discovery;
}
ADBHID_C_VOID_CATCH("discovery.destroy")

adbhid_result ADBHID_CALL adbhid_device_open(adbhid_context* context,
                                             const adbhid_device_info* selected,
                                             const adbhid_device_options* options,
                                             adbhid_device** out_device) try {
    ADBHID_SERIALIZED(context, "adbhid_device_open");
    adb::detail::clear_error();
    if (out_device != nullptr)
        *out_device = nullptr;
    if (context == nullptr || selected == nullptr || out_device == nullptr) {
        set_error(ADBHID_ERR_PARAM, "device.open", "Context, selection, and output are required.");
        return ADBHID_ERR_PARAM;
    }
    const adbhid_result deferred = preflight_context(context);
    if (deferred != ADBHID_OK)
        return deferred;
    if (selected->serial == nullptr || selected->serial[0] == '\0') {
        set_error(ADBHID_ERR_UNSET_FIELD, "device.serial",
                  "The adb serial of the device to open is required.");
        return ADBHID_ERR_UNSET_FIELD;
    }
    adbhid_device_options effective_options{};
    const adbhid_result validation = prepare_device_options(options, &effective_options);
    if (validation != ADBHID_OK)
        return validation;
    auto device = std::unique_ptr<adbhid_device>(new (std::nothrow) adbhid_device());
    if (device == nullptr) {
        set_error(ADBHID_ERR_INTERNAL, "device", "Memory allocation for the Device failed.");
        return ADBHID_ERR_INTERNAL;
    }
    try {
        device->context = context;
        device->config = copy_config(effective_options, context->options.event_mode);
        device->linux_hid = effective_options.linux_hid;
        device->validate_reports = effective_options.validate_reports == 1U;
        const auto candidate = copy_candidate(*selected);
        const adbhid_result result = adb::transport::Device::open(
            context->runtime, candidate, device->config, &device->transport);
        if (result != ADBHID_OK) {
            return finish_transport_result(result, "device.open",
                                           "The device could not be reached through adb or its "
                                           "agent could not be started.");
        }
        {
            const adb::detail::ModeMutexGuard guard(context->active_state_mutex);
            // Every live Device can move from devices to graveyard without an
            // allocation. This keeps close teardown recoverable even under OOM.
            const std::size_t live_capacity =
                context->devices.size() + context->graveyard.size() + 1U;
            context->devices.reserve(live_capacity);
            context->graveyard.reserve(live_capacity);
            context->devices.push_back(device.get());
        }
    } catch (...) {
        if (device->transport != nullptr) {
            delete device->transport;
            device->transport = nullptr;
        }
        throw;
    }
    *out_device = device.release();
    adb::detail::log_event(context, ADBHID_LOG_INFO, "device_open", *out_device, nullptr);
    adb::detail::clear_error();
    return ADBHID_OK;
}
ADBHID_C_RESULT_CATCH("device.open")

adbhid_result ADBHID_CALL adbhid_device_close(adbhid_device* device,
                                              const std::uint32_t control_timeout_ms,
                                              const std::uint32_t drain_timeout_ms) try {
    ADBHID_SERIALIZED(adb::detail::serialization_context(device), "adbhid_device_close");
    adb::detail::clear_error();
    if (device != nullptr && (!timeout_is_set(control_timeout_ms, "control_timeout_ms") ||
                              !timeout_is_set(drain_timeout_ms, "drain_timeout_ms"))) {
        return ADBHID_ERR_UNSET_FIELD;
    }
    bool consumed = false;
    return device_close_impl(device, &consumed, control_timeout_ms, drain_timeout_ms);
}
ADBHID_C_RESULT_CATCH("device.close")

adbhid_result ADBHID_CALL adbhid_device_batch_begin(adbhid_device* device) try {
    ADBHID_SERIALIZED(adb::detail::serialization_context(device), "adbhid_device_batch_begin");
    adb::detail::clear_error();
    if (device == nullptr || device->transport == nullptr ||
        device->closing.load(std::memory_order_acquire)) {
        set_error(ADBHID_ERR_PARAM, "device.batch_begin",
                  "A live, open Device handle is required.");
        return ADBHID_ERR_PARAM;
    }
    if (device->in_batch) {
        set_error(ADBHID_ERR_BUSY, "device.batch_begin", "A batch is already open on the Device.");
        return ADBHID_ERR_BUSY;
    }
    device->in_batch = true;
    return ADBHID_OK;
}
ADBHID_C_RESULT_CATCH("device.batch_begin")

adbhid_result ADBHID_CALL adbhid_device_batch_end(adbhid_device* device,
                                                  const adbhid_commit_timeouts* timeouts) try {
    ADBHID_SERIALIZED(adb::detail::serialization_context(device), "adbhid_device_batch_end");
    adb::detail::clear_error();
    if (device == nullptr || device->transport == nullptr ||
        device->closing.load(std::memory_order_acquire)) {
        set_error(ADBHID_ERR_PARAM, "device.batch_end", "A live, open Device handle is required.");
        return ADBHID_ERR_PARAM;
    }
    const adbhid_result checked = check_commit_timeouts(timeouts);
    if (checked != ADBHID_OK)
        return checked;
    if (!device->in_batch) {
        set_error(ADBHID_ERR_BUSY, "device.batch_end", "No batch is open on the Device.");
        return ADBHID_ERR_BUSY;
    }
    device->in_batch = false;
    return commit_device(device, *timeouts);
}
ADBHID_C_RESULT_CATCH("device.batch_end")

adbhid_result ADBHID_CALL adbhid_device_commit(adbhid_device* device,
                                               const adbhid_commit_timeouts* timeouts) try {
    ADBHID_SERIALIZED(adb::detail::serialization_context(device), "adbhid_device_commit");
    adb::detail::clear_error();
    if (device == nullptr || device->transport == nullptr ||
        device->closing.load(std::memory_order_acquire)) {
        set_error(ADBHID_ERR_PARAM, "device.commit", "A live, open Device handle is required.");
        return ADBHID_ERR_PARAM;
    }
    const adbhid_result checked = check_commit_timeouts(timeouts);
    if (checked != ADBHID_OK)
        return checked;
    const adbhid_result deferred = preflight_context(device->context);
    if (deferred != ADBHID_OK)
        return deferred;
    device->in_batch = false;
    return commit_device(device, *timeouts);
}
ADBHID_C_RESULT_CATCH("device.commit")

adbhid_result ADBHID_CALL adbhid_device_latched_error(adbhid_device* device) try {
    ADBHID_SERIALIZED(adb::detail::serialization_context(device), "adbhid_device_latched_error");
    adb::detail::clear_error();
    if (device == nullptr || device->closing.load(std::memory_order_acquire) ||
        device->transport == nullptr) {
        set_error(ADBHID_ERR_PARAM, "device.latched_error",
                  "A live, open Device handle is required.");
        return ADBHID_ERR_PARAM;
    }
    adb::transport::ErrorInfo error{};
    const adbhid_result result = device->transport->latched_error(&error);
    if (result == ADBHID_OK) {
        return preflight_context(device->context);
    }
    set_error(result, "device.latched_error",
              error.request == ADBHID_FRAME_INPUT
                  ? completion_reason(result)
                  : "The Device retained a prior transport failure.",
              error.native_status, error.request, error.hid_id, error.report_id, error.offset,
              error.length);
    return result;
}
ADBHID_C_RESULT_CATCH("device.latched_error")

// Not under the serialization check: it is the one call the event sink may make, on its own thread.
// It reads nothing of the Device but its transport, which outlives every call of the sink.
adbhid_result ADBHID_CALL adbhid_device_control_reply(
    adbhid_device* device, const std::uint32_t token, const adbhid_control_action action,
    const std::uint8_t* data, const std::size_t length, const std::uint32_t send_timeout_ms) try {
    adb::detail::clear_error();
    if (!adb::detail::timeout_is_set(send_timeout_ms, "send_timeout_ms")) {
        return ADBHID_ERR_UNSET_FIELD;
    }
    // A control_token is the library's uhid device number above the agent's token.
    const std::uint32_t hid_id = token >> 8U;
    const auto agent_token = static_cast<std::uint8_t>(token & 0xFFU);
    if (device == nullptr || device->transport == nullptr || hid_id == 0U || hid_id > 0xFFFFU ||
        agent_token == 0U ||
        (action != ADBHID_CONTROL_ACTION_ANSWER && action != ADBHID_CONTROL_ACTION_STALL &&
         action != ADBHID_CONTROL_ACTION_DROP) ||
        (data == nullptr && length != 0U) ||
        (action != ADBHID_CONTROL_ACTION_ANSWER && length != 0U)) {
        adb::detail::set_error(ADBHID_ERR_PARAM, "device.control_reply",
                               "A Device, the control_token of an event, a known action, and data "
                               "only with ANSWER are required.");
        return ADBHID_ERR_PARAM;
    }
    if (length > ADBHID_FRAME_MAX_DATA) {
        adb::detail::set_error(ADBHID_ERR_OVERFLOW, "device.control_reply",
                               "A reply carries at most 4096 bytes.");
        return ADBHID_ERR_OVERFLOW;
    }
    std::uint8_t wire_action = ADBHID_FRAME_REPLY_ANSWER;
    if (action == ADBHID_CONTROL_ACTION_STALL) {
        wire_action = ADBHID_FRAME_REPLY_STALL;
    } else if (action == ADBHID_CONTROL_ACTION_DROP) {
        wire_action = ADBHID_FRAME_REPLY_DROP;
    }
    const adbhid_result result =
        device->transport->reply(static_cast<std::uint16_t>(hid_id), agent_token, wire_action, data,
                                 length, send_timeout_ms);
    if (result != ADBHID_OK) {
        return adb::detail::finish_transport_result(result, "device.control_reply",
                                                    "The reply was not written.");
    }
    return ADBHID_OK;
}
ADBHID_C_RESULT_CATCH("device.control_reply")

} // extern "C"
