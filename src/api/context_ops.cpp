// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * Context-side internals shared by the C ABI entry points: deferred errors, option checks,
 * the graveyard of closed devices and device-number allocation.
 */

#include "api/support.hpp"

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <utility>

using adb::detail::allocate_hid_id;
using adb::detail::check_identity;
using adb::detail::check_spec_fits_device;
using adb::detail::copy_candidate;
using adb::detail::copy_config;
using adb::detail::current_deferred_error;
using adb::detail::DeferredErrorInput;
using adb::detail::destroy_drained_device;
using adb::detail::finish_transport_result;
using adb::detail::graph_drained;
using adb::detail::graveyard_empty;
using adb::detail::last_active_device;
using adb::detail::latch_context_error;
using adb::detail::latch_terminal_event_error;
using adb::detail::make_deferred_error;
using adb::detail::park_in_graveyard;
using adb::detail::peek_context_error;
using adb::detail::peek_terminal_event_error;
using adb::detail::preflight_context;
using adb::detail::prepare_device_options;
using adb::detail::publish_deferred_error;
using adb::detail::reap_graveyard;
using adb::detail::refresh_discovery_views;
using adb::detail::report_id;
using adb::detail::request_event_thread_stop;
using adb::detail::set_error;
using adb::detail::take_context_error;
using adb::detail::timeout_is_set;
using adb::detail::validate_context_options;

namespace {

// The limits have no default: each is the caller's, and zero means none.
bool required_policies_nonzero(const adbhid_device_options& options) noexcept {
    return options.maximum_report_bytes != 0U && options.connect_timeout_ms != 0U &&
           options.agent_directory != nullptr && options.linux_hid.descriptor_bytes != 0U &&
           options.linux_hid.fields_per_report != 0U &&
           options.linux_hid.global_stack_depth != 0U && options.linux_hid.usages != 0U &&
           options.linux_hid.report_data_bits != 0U && options.linux_hid.report_size_bits != 0U;
}

// A directory the library can put in a command line: absolute, no spaces or shell characters.
bool agent_directory_is_plain(const char* directory) noexcept {
    if (directory[0] != '/') {
        return false;
    }
    std::size_t length = 0U;
    for (; directory[length] != '\0'; ++length) {
        const char c = directory[length];
        const bool plain = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                           (c >= '0' && c <= '9') || c == '/' || c == '.' || c == '_' || c == '-';
        if (!plain || length >= 200U) {
            return false;
        }
    }
    return length > 1U && directory[length - 1U] != '/';
}

// A graveyard entry is parked only by an explicit close, so the fast path in
// reap_graveyard must observe the same emptiness the mutex-held view reports.
static_assert(sizeof(std::atomic<std::size_t>) >= sizeof(std::size_t),
              "graveyard_size must hold a container size");

std::uint32_t saturate_u32(const std::uint64_t value) noexcept {
    return static_cast<std::uint32_t>(
        std::min<std::uint64_t>(value, std::numeric_limits<std::uint32_t>::max()));
}

} // namespace

namespace adb::detail {

adbhid_result finish_transport_result(const adbhid_result result, const char* field,
                                      const char* reason, const adbhid_node* node,
                                      const std::int32_t fallback_request,
                                      const std::uint32_t fallback_offset,
                                      const std::uint32_t fallback_length) noexcept {
    if (result == ADBHID_OK) {
        adb::detail::clear_error();
        return ADBHID_OK;
    }
    adb::transport::ErrorInfo transport_error = adb::transport::last_error();
    if (transport_error.result != result) {
        transport_error = adb::transport::ErrorInfo{
            result,           0,
            fallback_request, node == nullptr ? std::uint16_t{0} : node->hid_id,
            fallback_offset,  fallback_length,
            report_id(node)};
    }
    const std::uint16_t hid_id = transport_error.hid_id != 0U
                                     ? transport_error.hid_id
                                     : (node == nullptr ? std::uint16_t{0} : node->hid_id);
    const std::uint16_t transport_report_id =
        transport_error.request == ADBHID_FRAME_INPUT ? transport_error.report_id : report_id(node);
    set_error(result, field, reason, transport_error.native_status,
              transport_error.request != 0 ? transport_error.request : fallback_request, hid_id,
              transport_report_id,
              transport_error.offset != 0U ? transport_error.offset : fallback_offset,
              transport_error.length != 0U ? transport_error.length : fallback_length);
    if (node != nullptr) {
        adb::detail::set_error_node(node->node_id);
    }
    return result;
}

adb::detail::DeferredError make_deferred_error(DeferredErrorInput input) noexcept {
    adb::detail::DeferredError error{};
    error.transport = input.transport;
    error.field = input.field;
    error.reason = input.reason;
    error.report_id = input.report_id;
    error.node_id = input.node_id;
    error.pending = input.transport.result != ADBHID_OK;
    return error;
}

adb::detail::DeferredError current_deferred_error(const adbhid_result result, const char* field,
                                                  const char* reason, const adbhid_node* node,
                                                  const std::int32_t fallback_request,
                                                  const std::uint32_t fallback_offset,
                                                  const std::uint32_t fallback_length) noexcept {
    const adbhid_error_detail* detail = adbhid_last_error();
    if (detail != nullptr && detail->code == result) {
        return make_deferred_error(DeferredErrorInput{
            adb::transport::ErrorInfo{result, detail->transport_status, detail->request,
                                      detail->hid_id, detail->offset, detail->length,
                                      detail->report_id},
            detail->field == nullptr ? field : detail->field,
            detail->reason == nullptr ? reason : detail->reason, detail->report_id,
            detail->node_id});
    }

    adb::transport::ErrorInfo transport_error = adb::transport::last_error();
    if (transport_error.result != result) {
        transport_error = adb::transport::ErrorInfo{
            result,           0,
            fallback_request, node == nullptr ? std::uint16_t{0U} : node->hid_id,
            fallback_offset,  fallback_length,
            report_id(node)};
    }
    return make_deferred_error(DeferredErrorInput{
        adb::transport::ErrorInfo{
            result, transport_error.native_status,
            transport_error.request != 0 ? transport_error.request : fallback_request,
            transport_error.hid_id != 0U ? transport_error.hid_id
                                         : (node == nullptr ? std::uint16_t{0U} : node->hid_id),
            transport_error.offset != 0U ? transport_error.offset : fallback_offset,
            transport_error.length != 0U ? transport_error.length : fallback_length,
            transport_error.request == ADBHID_FRAME_INPUT ? transport_error.report_id
                                                          : report_id(node)},
        field, reason,
        transport_error.request == ADBHID_FRAME_INPUT ? transport_error.report_id : report_id(node),
        node == nullptr ? std::uint16_t{0U} : node->node_id});
}

adbhid_result publish_deferred_error(const adb::detail::DeferredError& error) noexcept {
    if (!error.pending || error.transport.result == ADBHID_OK) {
        adb::detail::clear_error();
        return ADBHID_OK;
    }
    set_error(error.transport.result, error.field == nullptr ? "context" : error.field,
              error.reason == nullptr ? "A deferred Context operation failed." : error.reason,
              error.transport.native_status, error.transport.request, error.transport.hid_id,
              error.report_id, error.transport.offset, error.transport.length);
    adb::detail::set_error_node(error.node_id);
    return error.transport.result;
}

void latch_context_error(adbhid_context* context,
                         const adb::detail::DeferredError& error) noexcept {
    if (context == nullptr || !error.pending || error.transport.result == ADBHID_OK) {
        return;
    }
    {
        const adb::detail::ModeMutexGuard guard(context->active_state_mutex);
        if (!context->deferred_error.pending) {
            context->deferred_error = error;
        }
    }
    context->graveyard_cv.notify_all();
}

bool peek_context_error(adbhid_context* context, adb::detail::DeferredError* output) noexcept {
    if (context == nullptr || output == nullptr)
        return false;
    const adb::detail::ModeMutexGuard guard(context->active_state_mutex);
    if (!context->deferred_error.pending)
        return false;
    *output = context->deferred_error;
    return true;
}

bool take_context_error(adbhid_context* context, adb::detail::DeferredError* output) noexcept {
    if (context == nullptr || output == nullptr)
        return false;
    const adb::detail::ModeMutexGuard guard(context->active_state_mutex);
    if (!context->deferred_error.pending)
        return false;
    *output = context->deferred_error;
    context->deferred_error = adb::detail::DeferredError{};
    return true;
}

void latch_terminal_event_error(adbhid_context* context,
                                const adb::detail::DeferredError& error) noexcept {
    if (context == nullptr || !error.pending || error.transport.result == ADBHID_OK)
        return;
    {
        const adb::detail::ModeMutexGuard guard(context->active_state_mutex);
        context->event_thread_error = error;
        if (!context->deferred_error.pending)
            context->deferred_error = error;
    }
    context->event_thread_failed.store(true, std::memory_order_release);
    context->graveyard_cv.notify_all();
}

void request_event_thread_stop(adbhid_context* context) noexcept {
    if (context == nullptr)
        return;
    context->stop_event_thread.store(true, std::memory_order_release);
    if (context->options.event_mode == ADBHID_EVENT_INTERNAL_THREAD &&
        context->runtime != nullptr &&
        !context->event_thread_exited.load(std::memory_order_acquire)) {
        context->runtime->interrupt_event_handler();
    }
    context->graveyard_cv.notify_all();
}

bool peek_terminal_event_error(adbhid_context* context,
                               adb::detail::DeferredError* output) noexcept {
    if (context == nullptr || output == nullptr ||
        !context->event_thread_failed.load(std::memory_order_acquire)) {
        return false;
    }
    const adb::detail::ModeMutexGuard guard(context->active_state_mutex);
    if (!context->event_thread_error.pending)
        return false;
    *output = context->event_thread_error;
    return true;
}

adbhid_result preflight_context(adbhid_context* context) noexcept {
    adb::detail::DeferredError error{};
    if (peek_terminal_event_error(context, &error))
        return publish_deferred_error(error);
    return take_context_error(context, &error) ? publish_deferred_error(error) : ADBHID_OK;
}

adbhid_result validate_context_options(const adbhid_context_options* options) noexcept {
    if (options == nullptr ||
        !adb::detail::valid_struct(options, options->struct_size,
                                   static_cast<std::uint32_t>(sizeof(*options)),
                                   "context_options")) {
        return ADBHID_ERR_PARAM;
    }
    if (options->reserved != 0U ||
        (options->event_mode != ADBHID_EVENT_CALLER_POLL &&
         options->event_mode != ADBHID_EVENT_INTERNAL_THREAD) ||
        options->log_level < ADBHID_LOG_DISABLED || options->log_level > ADBHID_LOG_TRACE ||
        (options->log_level != ADBHID_LOG_DISABLED && options->log_sink == nullptr) ||
        options->reserved16 != 0U || options->reserved32 != 0U) {
        set_error(ADBHID_ERR_UNSET_FIELD, "context_options",
                  "event_mode, log_level, and any enabled log sink must be explicitly valid; "
                  "reserved fields must be zero.");
        return ADBHID_ERR_UNSET_FIELD;
    }
    if (options->server_host == nullptr || options->server_host[0] == '\0' ||
        options->server_port == 0U) {
        set_error(ADBHID_ERR_UNSET_FIELD, "context_options.server",
                  "server_host and server_port are required; the adb server's address has no "
                  "default.");
        return ADBHID_ERR_UNSET_FIELD;
    }
    if (std::strlen(options->server_host) > 255U) {
        set_error(ADBHID_ERR_OVERFLOW, "context_options.server_host",
                  "The server host name is longer than 255 bytes.");
        return ADBHID_ERR_OVERFLOW;
    }
    return ADBHID_OK;
}

adbhid_result prepare_device_options(const adbhid_device_options* options,
                                     adbhid_device_options* effective) noexcept {
    if (options == nullptr || !adb::detail::valid_struct(
                                  options, options->struct_size,
                                  static_cast<std::uint32_t>(sizeof(*options)), "device_options")) {
        return ADBHID_ERR_PARAM;
    }
    *effective = *options;
    if (effective->reserved != 0U || effective->reserved32 != 0U ||
        !required_policies_nonzero(*effective) ||
        !adb::detail::valid_boolean(effective->validate_reports)) {
        set_error(ADBHID_ERR_UNSET_FIELD, "device_options",
                  "Every limit, the connect timeout and the agent directory are required, and "
                  "every flag must be 0 or 1.");
        return ADBHID_ERR_UNSET_FIELD;
    }
    if (!agent_directory_is_plain(effective->agent_directory)) {
        set_error(ADBHID_ERR_PARAM, "device_options.agent_directory",
                  "The agent directory must be an absolute path of letters, digits, '/', '.', '_' "
                  "and '-', without a trailing slash.");
        return ADBHID_ERR_PARAM;
    }
    if (effective->maximum_report_bytes > ADBHID_FRAME_MAX_DATA) {
        set_error(ADBHID_ERR_OVERFLOW, "device_options.maximum_report_bytes",
                  "A report cannot be larger than 4096 bytes (one uhid event).");
        return ADBHID_ERR_OVERFLOW;
    }
    return ADBHID_OK;
}

adb::transport::Candidate copy_candidate(const adbhid_device_info& info) {
    adb::transport::Candidate candidate{};
    if (info.serial != nullptr)
        candidate.serial = info.serial;
    if (info.state != nullptr)
        candidate.state = info.state;
    if (info.product != nullptr)
        candidate.product = info.product;
    if (info.model != nullptr)
        candidate.model = info.model;
    if (info.device != nullptr)
        candidate.device = info.device;
    if (info.transport_id != nullptr)
        candidate.transport_id = info.transport_id;
    return candidate;
}

adb::transport::DeviceConfig copy_config(const adbhid_device_options& options,
                                         const adbhid_event_mode event_mode) {
    adb::transport::DeviceConfig config{};
    config.event_mode = event_mode;
    config.connect_timeout_ms = options.connect_timeout_ms;
    config.maximum_report_bytes = options.maximum_report_bytes;
    config.agent_directory = options.agent_directory;
    config.event_sink = options.event_sink;
    config.event_user = options.event_user;
    return config;
}

// Every wait is the caller's, per call, and has no default: zero is an error.
bool timeout_is_set(const std::uint32_t value, const char* field) noexcept {
    if (value != 0U) {
        return true;
    }
    set_error(ADBHID_ERR_UNSET_FIELD, field, "This timeout must be set; it has no default.");
    return false;
}

void refresh_discovery_views(adbhid_discovery* discovery) noexcept {
    for (auto& entry : discovery->entries) {
        entry.public_info = adbhid_device_info{
            entry.candidate.serial.c_str(),  entry.candidate.state.c_str(),
            entry.candidate.product.c_str(), entry.candidate.model.c_str(),
            entry.candidate.device.c_str(),  entry.candidate.transport_id.c_str()};
    }
}

void park_in_graveyard(adbhid_context* context, adbhid_device* device) noexcept {
    const adb::detail::ModeMutexGuard guard(context->active_state_mutex);
    context->graveyard.push_back(device);
    context->graveyard_size.store(context->graveyard.size(), std::memory_order_release);
}

void reap_graveyard(adbhid_context* context) noexcept {
    if (context == nullptr || context->graveyard_size.load(std::memory_order_acquire) == 0U) {
        return;
    }
    for (;;) {
        adbhid_device* ready = nullptr;
        {
            const adb::detail::ModeMutexGuard guard(context->active_state_mutex);
            const auto found =
                std::find_if(context->graveyard.begin(), context->graveyard.end(),
                             [](const adbhid_device* device) { return graph_drained(device); });
            if (found == context->graveyard.end()) {
                return;
            }
            ready = *found;
            context->graveyard.erase(found);
            context->graveyard_size.store(context->graveyard.size(), std::memory_order_release);
        }
        const adb::detail::DeferredError outcome = destroy_drained_device(ready);
        latch_context_error(context, outcome);
        context->graveyard_cv.notify_all();
    }
}

bool graveyard_empty(adbhid_context* context) noexcept {
    const adb::detail::ModeMutexGuard guard(context->active_state_mutex);
    return context->graveyard.empty();
}

adbhid_device* last_active_device(adbhid_context* context) noexcept {
    const adb::detail::ModeMutexGuard guard(context->active_state_mutex);
    return context->devices.empty() ? nullptr : context->devices.back();
}

adbhid_result allocate_hid_id(adbhid_device* device, std::uint16_t* hid_id) noexcept {
    if (device == nullptr || hid_id == nullptr) {
        set_error(ADBHID_ERR_PARAM, "device.hid_id",
                  "A live device and device-number output pointer are required.");
        return ADBHID_ERR_PARAM;
    }
    if (device->next_hid_id > std::numeric_limits<std::uint16_t>::max()) {
        set_error(ADBHID_ERR_OVERFLOW, "device.hid_id",
                  "The monotonic uhid device numbers of this Device are exhausted.");
        return ADBHID_ERR_OVERFLOW;
    }
    *hid_id = static_cast<std::uint16_t>(device->next_hid_id++);
    return ADBHID_OK;
}

adbhid_result check_commit_timeouts(const adbhid_commit_timeouts* timeouts) noexcept {
    if (timeouts == nullptr ||
        !valid_struct(timeouts, timeouts->struct_size,
                      static_cast<std::uint32_t>(sizeof(*timeouts)), "commit_timeouts")) {
        return ADBHID_ERR_PARAM;
    }
    if (!timeout_is_set(timeouts->control_timeout_ms, "control_timeout_ms") ||
        !timeout_is_set(timeouts->drain_timeout_ms, "drain_timeout_ms")) {
        return ADBHID_ERR_UNSET_FIELD;
    }
    return ADBHID_OK;
}

// One control rule: every field is checked against what the action reads, so a rule never
// carries a value the agent would ignore.
adbhid_result check_control_rule(const adbhid_control_rule& rule) noexcept {
    const bool get = rule.direction == ADBHID_CONTROL_GET_REPORT;
    if ((!get && rule.direction != ADBHID_CONTROL_SET_REPORT) || rule.action == 0) {
        set_error(ADBHID_ERR_UNSET_FIELD, "node.rules", "A rule needs a direction and an action.");
        return ADBHID_ERR_UNSET_FIELD;
    }
    if (rule.match_report_type > 1U || rule.match_report_id > 1U ||
        (rule.match_report_type == 1U && (rule.report_type < ADBHID_REPORT_TYPE_FEATURE ||
                                          rule.report_type > ADBHID_REPORT_TYPE_INPUT)) ||
        (rule.match_report_id == 1U && rule.report_id > 255U) ||
        (rule.match_report_type == 0U && rule.report_type != 0) ||
        (rule.match_report_id == 0U && rule.report_id != 0U)) {
        set_error(ADBHID_ERR_PARAM, "node.rules",
                  "A match flag is 0 or 1, the report type is 0 to 2, the Report ID at most 255, "
                  "and a value is set only when its flag is.");
        return ADBHID_ERR_PARAM;
    }
    const bool answer = rule.action == ADBHID_CONTROL_ANSWER;
    const bool ask = rule.action == ADBHID_CONTROL_ASK;
    if ((!answer && !ask && rule.action != ADBHID_CONTROL_ACCEPT &&
         rule.action != ADBHID_CONTROL_STALL) ||
        (answer && !get) || (rule.action == ADBHID_CONTROL_ACCEPT && get)) {
        set_error(ADBHID_ERR_PARAM, "node.rules",
                  "ANSWER is for GET_REPORT only, ACCEPT for SET_REPORT only; ASK and STALL for "
                  "both.");
        return ADBHID_ERR_PARAM;
    }
    if (ask && (rule.timeout_ms == 0U || rule.when_late == 0)) {
        set_error(ADBHID_ERR_UNSET_FIELD, "node.rules",
                  "An ASK rule needs timeout_ms and when_late; neither has a default.");
        return ADBHID_ERR_UNSET_FIELD;
    }
    if ((ask && (rule.timeout_ms > ADBHID_CONTROL_MAX_TIMEOUT_MS ||
                 (rule.when_late != ADBHID_CONTROL_ACTION_STALL &&
                  rule.when_late != ADBHID_CONTROL_ACTION_DROP))) ||
        (!ask && (rule.timeout_ms != 0U || rule.when_late != 0))) {
        set_error(ADBHID_ERR_PARAM, "node.rules",
                  "timeout_ms (1 to 5000) and when_late are for ASK rules only.");
        return ADBHID_ERR_PARAM;
    }
    if (rule.length > ADBHID_FRAME_MAX_DATA) {
        set_error(ADBHID_ERR_OVERFLOW, "node.rules", "The bytes of a rule are at most 4096.");
        return ADBHID_ERR_OVERFLOW;
    }
    if ((rule.length != 0U && rule.data == nullptr) ||
        (!answer && (rule.length != 0U || rule.data != nullptr))) {
        set_error(ADBHID_ERR_PARAM, "node.rules",
                  "data and length are for ANSWER rules only, and data is not null with a "
                  "length.");
        return ADBHID_ERR_PARAM;
    }
    return ADBHID_OK;
}

// The placement's identity and feature answers: what the uhid device will call itself.
adbhid_result check_identity(const adbhid_node_placement& placement) noexcept {
    const adbhid_identity& identity = placement.identity;
    if (placement.reserved != 0U || placement.reserved32 != 0U || identity.reserved != 0U) {
        set_error(ADBHID_ERR_UNSET_FIELD, "node.placement",
                  "reserved must be zero in the placement and its identity.");
        return ADBHID_ERR_UNSET_FIELD;
    }
    if (identity.name == nullptr || identity.name[0] == '\0' || identity.bus == 0U) {
        set_error(ADBHID_ERR_UNSET_FIELD, "node.identity",
                  "The identity needs a name and a nonzero bus; neither has a default.");
        return ADBHID_ERR_UNSET_FIELD;
    }
    if (identity.bus > 0xFFFFU || std::strlen(identity.name) >= ADBHID_NAME_BYTES ||
        (identity.phys != nullptr && std::strlen(identity.phys) >= ADBHID_PHYS_BYTES) ||
        (identity.uniq != nullptr && std::strlen(identity.uniq) >= ADBHID_UNIQ_BYTES)) {
        set_error(ADBHID_ERR_OVERFLOW, "node.identity",
                  "bus is above 65535, or name (127), phys (63) or uniq (63) is too long.");
        return ADBHID_ERR_OVERFLOW;
    }
    if (placement.rule_count != 0U && placement.rules == nullptr) {
        set_error(ADBHID_ERR_PARAM, "node.rules", "rule_count is nonzero but rules is null.");
        return ADBHID_ERR_PARAM;
    }
    if (placement.rule_count > ADBHID_AGENT_MAX_RULES) {
        set_error(ADBHID_ERR_OVERFLOW, "node.rules", "At most 16 control rules per Node.");
        return ADBHID_ERR_OVERFLOW;
    }
    for (std::size_t i = 0U; i < placement.rule_count; ++i) {
        const adbhid_result checked = check_control_rule(placement.rules[i]);
        if (checked != ADBHID_OK) {
            return checked;
        }
    }
    return ADBHID_OK;
}

// Every limit is checked before the first frame, so a Spec the kernel would refuse is never sent.
// A refused limit reports the Device's value in offset and the Spec's in length.
adbhid_result check_descriptor_fits_device(const adbhid_device* device,
                                           const std::size_t descriptor_bytes,
                                           const adb::hid::DescriptorRequirements& needs) noexcept {
    if (descriptor_bytes == 0U || descriptor_bytes > ADBHID_FRAME_MAX_DATA) {
        set_error(ADBHID_ERR_OVERFLOW, "spec.descriptor.wire",
                  "The descriptor is empty or larger than 4096 bytes (one uhid create event).");
        return ADBHID_ERR_OVERFLOW;
    }
    struct Limit {
        const char* field;
        const char* reason;
        std::uint64_t allowed;
        std::uint64_t needed;
    };
    const adbhid_linux_hid_policy& linux_hid = device->linux_hid;
    const std::array<Limit, 6> limits{{
        {"spec.descriptor.linux_policy", "The descriptor exceeds linux_hid.descriptor_bytes.",
         linux_hid.descriptor_bytes, descriptor_bytes},
        {"spec.requirements.maximum_fields_per_report",
         "A report has more fields than linux_hid.fields_per_report.", linux_hid.fields_per_report,
         needs.maximum_fields_per_report},
        {"spec.requirements.maximum_global_stack_depth",
         "The descriptor pushes deeper than linux_hid.global_stack_depth.",
         linux_hid.global_stack_depth, needs.maximum_global_stack_depth},
        {"spec.requirements.maximum_report_size_bits",
         "A Report Size is larger than linux_hid.report_size_bits.", linux_hid.report_size_bits,
         needs.maximum_report_size_bits},
        {"spec.requirements.maximum_usages",
         "The descriptor has more Usages than linux_hid.usages.", linux_hid.usages,
         needs.maximum_usages},
        {"spec.requirements.maximum_report_data_bits",
         "A report is larger than linux_hid.report_data_bits.", linux_hid.report_data_bits,
         needs.maximum_report_data_bits},
    }};
    for (const Limit& limit : limits) {
        if (limit.needed > limit.allowed) {
            set_error(ADBHID_ERR_OVERFLOW, limit.field, limit.reason, 0, 0, 0, 0,
                      saturate_u32(limit.allowed), saturate_u32(limit.needed));
            return ADBHID_ERR_OVERFLOW;
        }
    }
    return ADBHID_OK;
}

adbhid_result check_spec_fits_device(const adbhid_device* device,
                                     const adbhid_spec* spec) noexcept {
    const adbhid_result descriptor =
        check_descriptor_fits_device(device, spec->descriptor.size(), spec->requirements);
    if (descriptor != ADBHID_OK) {
        return descriptor;
    }
    for (const auto& report : spec->report_capabilities) {
        if (report.wire_length > device->config.maximum_report_bytes) {
            set_error(ADBHID_ERR_OVERFLOW, "spec.report",
                      "A report is larger than maximum_report_bytes.");
            return ADBHID_ERR_OVERFLOW;
        }
    }
    return ADBHID_OK;
}

} // namespace adb::detail

#if defined(ADBHID_CHECK_SERIALIZATION)
namespace adb::detail {
void serialization_violation(const char* api) noexcept {
    // Not through the log sink: it belongs to the caller and may itself be mid-call.
    std::fprintf(stderr,
                 "libadbhid: %s was called while another thread is inside a call on the same "
                 "Context; the caller must serialize them.\n",
                 api);
    std::fflush(stderr);
    std::abort();
}
} // namespace adb::detail
#endif
