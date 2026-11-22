// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * Public C ABI: opening and closing Nodes.
 */

#include "adbhid_frames.h"
#include "api/support.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <memory>
#include <new>
#include <string>

using adb::detail::apply_registration;
using adb::detail::check_commit_timeouts;
using adb::detail::check_identity;
using adb::detail::check_registration;
using adb::detail::check_spec_fits_device;
using adb::detail::close_live_node_until;
using adb::detail::find_registration;
using adb::detail::finish_transport_result;
using adb::detail::forget_empty_registrations;
using adb::detail::initialize_node_state;
using adb::detail::preflight_context;
using adb::detail::set_error;
using adb::detail::timeout_is_set;

namespace {

adb::transport::ControlRule to_transport_rule(const adbhid_control_rule& rule) {
    adb::transport::ControlRule copy;
    copy.direction = rule.direction == ADBHID_CONTROL_GET_REPORT
                         ? static_cast<std::uint8_t>(ADBHID_FRAME_DIR_GET)
                         : static_cast<std::uint8_t>(ADBHID_FRAME_DIR_SET);
    copy.report_type = rule.match_report_type != 0U
                           ? static_cast<std::uint8_t>(rule.report_type)
                           : static_cast<std::uint8_t>(ADBHID_RULE_ANY_TYPE);
    copy.match_report_id = static_cast<std::uint8_t>(rule.match_report_id);
    copy.report_id = static_cast<std::uint8_t>(rule.report_id);
    switch (rule.action) {
    case ADBHID_CONTROL_ANSWER:
        copy.action = ADBHID_FRAME_RULE_ANSWER;
        break;
    case ADBHID_CONTROL_ACCEPT:
        copy.action = ADBHID_FRAME_RULE_ACCEPT;
        break;
    case ADBHID_CONTROL_ASK:
        copy.action = ADBHID_FRAME_RULE_ASK;
        break;
    default:
        copy.action = ADBHID_FRAME_RULE_STALL;
        break;
    }
    copy.when_late = rule.when_late == ADBHID_LATE_DROP
                         ? static_cast<std::uint8_t>(ADBHID_FRAME_LATE_DROP)
                         : static_cast<std::uint8_t>(ADBHID_FRAME_LATE_STALL);
    copy.timeout_ms = static_cast<std::uint16_t>(rule.timeout_ms);
    if (rule.length != 0U) {
        copy.bytes.assign(rule.bytes, rule.bytes + rule.length);
    }
    return copy;
}

} // namespace

extern "C" {

adbhid_result ADBHID_CALL adbhid_node_open(adbhid_device* device, adbhid_spec* spec,
                                           const adbhid_node_placement* placement,
                                           const adbhid_commit_timeouts* timeouts,
                                           adbhid_node** out_node) try {
    ADBHID_SERIALIZED(adb::detail::serialization_context(device), "adbhid_node_open");
    adb::detail::clear_error();
    if (out_node == nullptr) {
        set_error(ADBHID_ERR_PARAM, "out_node", "The output pointer is null.");
        return ADBHID_ERR_PARAM;
    }
    *out_node = nullptr;
    if (device == nullptr || device->transport == nullptr || spec == nullptr) {
        set_error(ADBHID_ERR_PARAM, "node.open", "A live Device and immutable Spec are required.");
        return ADBHID_ERR_PARAM;
    }
    if (device->closing.load(std::memory_order_acquire)) {
        set_error(ADBHID_ERR_PARAM, "device",
                  "The Device handle was consumed by close and cannot open a Node.");
        return ADBHID_ERR_PARAM;
    }
    const adbhid_result checked_timeouts = check_commit_timeouts(timeouts);
    if (checked_timeouts != ADBHID_OK)
        return checked_timeouts;
    const adbhid_result deferred = preflight_context(device->context);
    if (deferred != ADBHID_OK)
        return deferred;
    if (placement == nullptr ||
        !adb::detail::valid_struct(placement, placement->struct_size,
                                   static_cast<std::uint32_t>(sizeof(*placement)),
                                   "node_placement")) {
        return ADBHID_ERR_PARAM;
    }
    if (placement->registration == 0U) {
        set_error(ADBHID_ERR_UNSET_FIELD, "node.registration",
                  "A nonzero registration number is required.");
        return ADBHID_ERR_UNSET_FIELD;
    }
    const adbhid_result identity_check = check_identity(*placement);
    if (identity_check != ADBHID_OK)
        return identity_check;
    const adbhid_result fits = check_spec_fits_device(device, spec);
    if (fits != ADBHID_OK)
        return fits;
    if (device->next_node_id == 0U) {
        set_error(ADBHID_ERR_OVERFLOW, "node.id", "The Device has no Node number left.");
        return ADBHID_ERR_OVERFLOW;
    }

    // Everything that can allocate happens before the first request. After Android accepts a
    // registration, publishing the Node into these pre-reserved vectors cannot allocate or orphan
    // it.
    adb::detail::Registration* registration = find_registration(device, placement->registration);
    const bool new_registration = registration == nullptr;
    if (!new_registration && !registration->members.empty()) {
        const adb::transport::Identity& have = registration->members.front()->identity;
        const adbhid_identity& want = placement->identity;
        const std::string phys = want.phys != nullptr ? want.phys : "";
        const std::string uniq = want.uniq != nullptr ? want.uniq : "";
        if (have.name != want.name || have.phys != phys || have.uniq != uniq ||
            have.bus != want.bus || have.vendor != want.vendor || have.product != want.product ||
            have.version != want.version || have.country != want.country) {
            set_error(ADBHID_ERR_PARAM, "node.identity",
                      "Nodes of one registration must have the same identity.");
            return ADBHID_ERR_PARAM;
        }
    }
    if (new_registration) {
        auto created = std::make_unique<adb::detail::Registration>();
        created->number = placement->registration;
        registration = created.get();
        device->registrations.push_back(std::move(created));
    }
    const bool was_stale = registration->stale;
    const std::uint16_t previous_hid_id = registration->applied_hid_id;

    auto node = std::unique_ptr<adbhid_node>(new (std::nothrow) adbhid_node());
    if (node == nullptr) {
        set_error(ADBHID_ERR_INTERNAL, "node", "Memory allocation for the Node failed.");
        forget_empty_registrations(device);
        return ADBHID_ERR_INTERNAL;
    }
    bool retained = false;
    bool joined = false;
    const auto undo = [&]() noexcept {
        if (joined) {
            auto& members = registration->members;
            members.erase(std::remove(members.begin(), members.end(), node.get()), members.end());
            joined = false;
        }
        if (retained) {
            static_cast<void>(adb::detail::release_spec(spec));
            retained = false;
        }
        forget_empty_registrations(device);
    };
    try {
        node->device = device;
        node->spec = spec;
        node->registration = registration;
        node->active_completion_mutex =
            device->context->options.event_mode == ADBHID_EVENT_INTERNAL_THREAD
                ? &node->completion_mutex
                : nullptr;
        node->identity.name = placement->identity.name;
        node->identity.phys = placement->identity.phys != nullptr ? placement->identity.phys : "";
        node->identity.uniq = placement->identity.uniq != nullptr ? placement->identity.uniq : "";
        node->identity.bus = static_cast<std::uint16_t>(placement->identity.bus);
        node->identity.vendor = placement->identity.vendor;
        node->identity.product = placement->identity.product;
        node->identity.version = placement->identity.version;
        node->identity.country = placement->identity.country;
        node->rules.reserve(placement->rule_count);
        for (std::uint32_t i = 0U; i < placement->rule_count; ++i) {
            node->rules.push_back(to_transport_rule(placement->rules[i]));
        }
        const adbhid_result initialized = initialize_node_state(node.get());
        if (initialized != ADBHID_OK) {
            undo();
            return initialized;
        }
        device->nodes.reserve(device->nodes.size() + 1U);
        registration->members.reserve(registration->members.size() + 1U);
        device->stale_order.reserve(device->stale_order.size() + 1U);
        if (!adb::detail::retain_spec(spec)) {
            set_error(ADBHID_ERR_OVERFLOW, "spec.references",
                      "The Spec reference count cannot be incremented for this Node.");
            undo();
            return ADBHID_ERR_OVERFLOW;
        }
        retained = true;
        registration->members.push_back(node.get());
        joined = true;
        // The checks that need no I/O, so a staged Node is refused now and not at batch end.
        const adbhid_result allowed = check_registration(device, registration);
        if (allowed != ADBHID_OK) {
            undo();
            return allowed;
        }
    } catch (...) {
        undo();
        throw;
    }

    // apply_registration allocates while composing; a failure there is an error like any other,
    // and must not leave the Node in the registration's members.
    const auto apply = [&]() noexcept -> adbhid_result {
        try {
            return apply_registration(device, registration, *timeouts);
        } catch (...) {
            registration->stale = true;
            set_error(ADBHID_ERR_INTERNAL, "node.open", "Memory allocation failed.");
            return ADBHID_ERR_INTERNAL;
        }
    };
    if (device->in_batch) {
        try {
            adb::detail::mark_stale(device, registration);
        } catch (...) {
            registration->stale = true; // the capacity was reserved above; kept for commit
        }
    } else {
        const adbhid_result applied = apply();
        if (applied != ADBHID_OK) {
            // Keep the error of the step that failed while the registration is put back.
            const adb::detail::DeferredError failure = adb::detail::current_deferred_error(
                applied, "node.open", "A registration step failed.");
            registration->members.erase(
                std::remove(registration->members.begin(), registration->members.end(), node.get()),
                registration->members.end());
            joined = false;
            if (!registration->members.empty() && registration->applied_hid_id != previous_hid_id) {
                // The old HID device went away with the failed step: register the old Nodes again.
                static_cast<void>(apply());
            } else {
                registration->stale = was_stale;
                if (!was_stale) {
                    auto& order = device->stale_order;
                    order.erase(std::remove(order.begin(), order.end(), registration), order.end());
                }
            }
            undo();
            return adb::detail::publish_deferred_error(failure);
        }
    }

    // Capacity was established above and the elements are raw pointers, so this publication
    // performs neither allocation nor user code.
    node->node_id = device->next_node_id++;
    device->nodes.push_back(node.get());
    *out_node = node.release();
    adb::detail::clear_error();
    return ADBHID_OK;
}
ADBHID_C_RESULT_CATCH("node.open")

std::uint16_t ADBHID_CALL adbhid_node_id(const adbhid_node* node) try {
    adb::detail::clear_error();
    if (node == nullptr || node->closed) {
        set_error(ADBHID_ERR_PARAM, "node",
                  "The Node handle is null or closed; zero is the failure sentinel.");
        return 0U;
    }
    return node->node_id;
}
ADBHID_C_VALUE_CATCH("node.id", 0U)

adbhid_result ADBHID_CALL adbhid_node_manifest(const adbhid_node* node,
                                               adbhid_capability_manifest* manifest) try {
    adb::detail::clear_error();
    if (node == nullptr || node->closed || node->spec == nullptr) {
        set_error(ADBHID_ERR_PARAM, "node.manifest", "A live node is required.");
        return ADBHID_ERR_PARAM;
    }
    return adbhid_spec_manifest(node->spec, manifest);
}
ADBHID_C_RESULT_CATCH("node.manifest")

adbhid_result ADBHID_CALL adbhid_node_close(adbhid_node* node,
                                            const adbhid_commit_timeouts* timeouts) try {
    ADBHID_SERIALIZED(adb::detail::serialization_context(node), "adbhid_node_close");
    adb::detail::clear_error();
    const adbhid_result checked_timeouts = check_commit_timeouts(timeouts);
    if (checked_timeouts != ADBHID_OK)
        return checked_timeouts;
    if (node == nullptr || node->closed || node->device == nullptr ||
        node->device->transport == nullptr ||
        node->device->closing.load(std::memory_order_acquire)) {
        set_error(ADBHID_ERR_PARAM, "node.close",
                  "The Node handle is null, closed, detached, or owned by a closing Device.");
        return ADBHID_ERR_PARAM;
    }
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(timeouts->drain_timeout_ms);
    return close_live_node_until(node, deadline, *timeouts);
}
ADBHID_C_RESULT_CATCH("node.close")

adbhid_result ADBHID_CALL adbhid_node_poll_output(adbhid_node* node, adbhid_output_event* event,
                                                  std::uint8_t* buffer,
                                                  const std::size_t capacity) try {
    ADBHID_SERIALIZED(adb::detail::serialization_context(node), "adbhid_node_poll_output");
    adb::detail::clear_error();
    if (node == nullptr || node->closed || node->device == nullptr ||
        node->device->transport == nullptr || event == nullptr ||
        !adb::detail::valid_struct(event, event->struct_size,
                                   static_cast<std::uint32_t>(sizeof(*event)), "output_event") ||
        (capacity != 0U && buffer == nullptr)) {
        set_error(ADBHID_ERR_PARAM, "node.poll_output",
                  "A live Node, an event with struct_size set, and a buffer for its capacity are "
                  "required.");
        return ADBHID_ERR_PARAM;
    }
    event->kind = ADBHID_OUTPUT_REPORT;
    event->token = 0U;
    event->report_type = 0U;
    event->report_id = 0U;
    event->length = 0U;
    if (node->hid_id == 0U) {
        return ADBHID_ERR_TIMEOUT;
    }
    adb::transport::OutputEvent taken;
    bool dropped = false;
    const adbhid_result result =
        node->device->transport->take_output(node->hid_id, &taken, &dropped);
    if (dropped) {
        set_error(ADBHID_ERR_OVERFLOW, "node.poll_output",
                  "Older events were dropped because the queue of 64 was full.");
        return ADBHID_ERR_OVERFLOW;
    }
    if (result != ADBHID_OK) {
        return result;
    }
    if (taken.data.size() > capacity) {
        event->length = static_cast<std::uint32_t>(taken.data.size());
        node->device->transport->requeue_output(node->hid_id, std::move(taken));
        set_error(ADBHID_ERR_OVERFLOW, "node.poll_output",
                  "The buffer is smaller than the event; event->length is the size needed.");
        return ADBHID_ERR_OVERFLOW;
    }
    if (!taken.data.empty()) {
        std::memcpy(buffer, taken.data.data(), taken.data.size());
    }
    event->kind = taken.kind;
    event->token = taken.token;
    event->report_type = taken.report_type;
    // The agent reports the first byte of an Output report as its ID. It is one only when the
    // descriptor has Report IDs, which the library knows and the agent does not.
    event->report_id =
        taken.kind == ADBHID_OUTPUT_REPORT
            ? (adb::detail::node_uses_report_ids(node) && !taken.data.empty() ? taken.data[0] : 0U)
            : taken.report_id;
    event->length = static_cast<std::uint32_t>(taken.data.size());
    return ADBHID_OK;
}
ADBHID_C_RESULT_CATCH("node.poll_output")

adbhid_result ADBHID_CALL adbhid_node_set_rule_data(adbhid_node* node,
                                                    const std::uint32_t rule_index,
                                                    const std::uint8_t* bytes,
                                                    const std::size_t length,
                                                    const std::uint32_t control_timeout_ms) try {
    ADBHID_SERIALIZED(adb::detail::serialization_context(node), "adbhid_node_set_rule_data");
    adb::detail::clear_error();
    if (!timeout_is_set(control_timeout_ms, "control_timeout_ms")) {
        return ADBHID_ERR_UNSET_FIELD;
    }
    if (node == nullptr || node->closed || node->device == nullptr ||
        node->device->transport == nullptr || rule_index >= node->rules.size() ||
        node->rules[rule_index].action != ADBHID_FRAME_RULE_ANSWER ||
        (bytes == nullptr && length != 0U)) {
        set_error(ADBHID_ERR_PARAM, "node.rule",
                  "A live Node, the number of one of its ANSWER rules, and bytes for their "
                  "length are required.");
        return ADBHID_ERR_PARAM;
    }
    if (length > ADBHID_FRAME_MAX_DATA) {
        set_error(ADBHID_ERR_OVERFLOW, "node.rule", "The bytes of a rule are at most 4096.");
        return ADBHID_ERR_OVERFLOW;
    }
    const adbhid_result deferred = preflight_context(node->device->context);
    if (deferred != ADBHID_OK)
        return deferred;
    if (node->hid_id == 0U || node->registration == nullptr) {
        set_error(
            ADBHID_ERR_BUSY, "node.registration",
            "The Node's registration is not on the phone: it is staged in a batch or its last "
            "step failed. adbhid_device_batch_end or adbhid_device_commit applies it.");
        adb::detail::set_error_node(node->node_id);
        return ADBHID_ERR_BUSY;
    }
    // The agent holds the rules of every Node of the registration in one table, in open order.
    std::size_t table_index = rule_index;
    for (const adbhid_node* member : node->registration->members) {
        if (member == node) {
            break;
        }
        table_index += member->rules.size();
    }
    adb::transport::ControlRule rule = node->rules[rule_index];
    rule.bytes.assign(bytes, bytes + length);
    const adbhid_result result =
        node->device->transport->set_rule(node->hid_id, table_index, rule, control_timeout_ms);
    if (result != ADBHID_OK) {
        adb::detail::set_error_node(node->node_id);
        return finish_transport_result(result, "node.rule", "The agent did not accept the rule.");
    }
    // Keep the bytes in the Node as well, so its registration is rebuilt with them.
    node->rules[rule_index] = std::move(rule);
    return ADBHID_OK;
}
ADBHID_C_RESULT_CATCH("node.set_rule_data")

adbhid_result ADBHID_CALL adbhid_node_reply(adbhid_node* node, const std::uint32_t token,
                                            const adbhid_reply_action action,
                                            const std::uint8_t* bytes, const std::size_t length,
                                            const std::uint32_t send_timeout_ms) try {
    ADBHID_SERIALIZED(adb::detail::serialization_context(node), "adbhid_node_reply");
    adb::detail::clear_error();
    if (!timeout_is_set(send_timeout_ms, "send_timeout_ms")) {
        return ADBHID_ERR_UNSET_FIELD;
    }
    if (node == nullptr || node->closed || node->device == nullptr ||
        node->device->transport == nullptr || token == 0U || token > 255U ||
        (action != ADBHID_REPLY_ANSWER && action != ADBHID_REPLY_STALL &&
         action != ADBHID_REPLY_DROP) ||
        (bytes == nullptr && length != 0U) || (action != ADBHID_REPLY_ANSWER && length != 0U)) {
        set_error(ADBHID_ERR_PARAM, "node.reply",
                  "A live Node, a token of 1 to 255, a known action, and bytes only with ANSWER "
                  "are required.");
        return ADBHID_ERR_PARAM;
    }
    if (length > ADBHID_FRAME_MAX_DATA) {
        set_error(ADBHID_ERR_OVERFLOW, "node.reply", "A reply carries at most 4096 bytes.");
        return ADBHID_ERR_OVERFLOW;
    }
    if (node->hid_id == 0U) {
        set_error(ADBHID_ERR_BUSY, "node.registration",
                  "The Node's registration is not on the phone.");
        adb::detail::set_error_node(node->node_id);
        return ADBHID_ERR_BUSY;
    }
    std::uint8_t wire_action = ADBHID_FRAME_REPLY_ANSWER;
    if (action == ADBHID_REPLY_STALL) {
        wire_action = ADBHID_FRAME_REPLY_STALL;
    } else if (action == ADBHID_REPLY_DROP) {
        wire_action = ADBHID_FRAME_REPLY_DROP;
    }
    const adbhid_result result =
        node->device->transport->reply(node->hid_id, static_cast<std::uint8_t>(token), wire_action,
                                       bytes, length, send_timeout_ms);
    if (result != ADBHID_OK) {
        adb::detail::set_error_node(node->node_id);
        return finish_transport_result(result, "node.reply", "The reply was not written.");
    }
    return ADBHID_OK;
}
ADBHID_C_RESULT_CATCH("node.reply")

} // extern "C"
