// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * Registrations: making the phone's uhid devices match the open Nodes. A Device holds
 * registrations; each has the Nodes that share one uhid device. Applying one drains its Nodes,
 * destroys the uhid device the phone has and creates the joined descriptor's under a new number.
 * Registrations are applied one at a time (docs/PROTOCOL.md).
 */

#include "api/support.hpp"

#include "profiles/hid_layer.hpp"

#include <algorithm>
#include <chrono>

using adb::detail::allocate_hid_id;
using adb::detail::check_descriptor_fits_device;
using adb::detail::finish_transport_result;
using adb::detail::JoinedDescriptor;
using adb::detail::JoinRefusal;
using adb::detail::make_neutral;
using adb::detail::poll_until_idle;
using adb::detail::remaining_milliseconds;
using adb::detail::set_error;

namespace adb::detail {

namespace {

// The members have no HID device on the phone any more.
void forget_applied(Registration* registration) noexcept {
    registration->applied_hid_id = 0U;
    for (adbhid_node* member : registration->members) {
        member->hid_id = 0U;
    }
}

void mark_clean(adbhid_device* device, Registration* registration) noexcept {
    registration->stale = false;
    auto& order = device->stale_order;
    order.erase(std::remove(order.begin(), order.end(), registration), order.end());
}

adbhid_result unregister_one(adbhid_device* device, const std::uint16_t hid_id,
                             const std::uint32_t control_timeout_ms) noexcept {
    const adbhid_result unregister = device->transport->unregister_hid(hid_id, control_timeout_ms);
    if (unregister == ADBHID_OK || unregister == ADBHID_ERR_NO_DEVICE) {
        return ADBHID_OK;
    }
    static_cast<void>(finish_transport_result(unregister, "node.unregister",
                                              "Destroying the uhid device failed.", nullptr,
                                              ADBHID_FRAME_DESTROY));
    return unregister;
}

} // namespace

Registration* find_registration(adbhid_device* device, const std::uint32_t number) noexcept {
    for (const auto& registration : device->registrations) {
        if (registration->number == number) {
            return registration.get();
        }
    }
    return nullptr;
}

void mark_stale(adbhid_device* device, Registration* registration) {
    if (!registration->stale) {
        device->stale_order.push_back(registration);
        registration->stale = true;
    }
}

adbhid_result check_registration(const adbhid_device* device, const Registration* registration) {
    if (registration->members.empty()) {
        return ADBHID_OK;
    }
    std::vector<const adbhid_spec*> specs;
    specs.reserve(registration->members.size());
    for (const adbhid_node* member : registration->members) {
        specs.push_back(member->spec);
    }
    JoinedDescriptor joined;
    JoinRefusal refusal;
    const adbhid_result result = join_descriptors(specs, &joined, &refusal);
    if (result != ADBHID_OK) {
        set_error(refusal.result, refusal.field, refusal.reason, 0, 0, 0, refusal.report_id);
        return result;
    }
    return specs.size() == 1U
               ? ADBHID_OK
               : check_descriptor_fits_device(device, joined.bytes.size(), joined.requirements);
}

adbhid_result apply_registration(adbhid_device* device, Registration* registration,
                                 const adbhid_commit_timeouts& timeouts) {
    adb::transport::Device* transport = device->transport;
    // Until it succeeds the registration is out of step with the phone: a failure leaves it queued.
    mark_stale(device, registration);
    if (!transport->present()) {
        // Nothing can be registered or unregistered on a phone that is gone; the Nodes stay as
        // they are, frozen, and their reports say so.
        mark_clean(device, registration);
        return ADBHID_OK;
    }

    // 1. Compose: no I/O. A refusal changes nothing on the phone.
    JoinedDescriptor joined;
    if (!registration->members.empty()) {
        std::vector<const adbhid_spec*> specs;
        specs.reserve(registration->members.size());
        for (const adbhid_node* member : registration->members) {
            specs.push_back(member->spec);
        }
        JoinRefusal refusal;
        const adbhid_result composed = join_descriptors(specs, &joined, &refusal);
        if (composed != ADBHID_OK) {
            set_error(refusal.result, refusal.field, refusal.reason, 0, 0, 0, refusal.report_id);
            return composed;
        }
        if (specs.size() > 1U) {
            const adbhid_result fits =
                check_descriptor_fits_device(device, joined.bytes.size(), joined.requirements);
            if (fits != ADBHID_OK) {
                return fits;
            }
        }
    }

    // 2. Drain: the Nodes the phone has get their neutral report within one shared deadline.
    // The HID device they were reporting to is about to go.
    if (registration->applied_hid_id != 0U) {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(timeouts.drain_timeout_ms);
        for (adbhid_node* member : registration->members) {
            if (member->hid_id == 0U) {
                continue;
            }
            make_neutral(member);
            const adbhid_result drained = poll_until_idle(
                member, std::max<std::uint32_t>(remaining_milliseconds(deadline), 1U), true);
            if (drained != ADBHID_OK) {
                return drained;
            }
        }
    }

    // 3. Unregister: an ID owed from an earlier failure first, then the one the phone has.
    if (registration->owed_hid_id != 0U) {
        const adbhid_result owed =
            unregister_one(device, registration->owed_hid_id, timeouts.control_timeout_ms);
        if (owed != ADBHID_OK) {
            return owed;
        }
        registration->owed_hid_id = 0U;
    }
    if (registration->applied_hid_id != 0U) {
        const std::uint16_t applied = registration->applied_hid_id;
        forget_applied(registration);
        const adbhid_result unregister =
            unregister_one(device, applied, timeouts.control_timeout_ms);
        if (unregister != ADBHID_OK) {
            // The phone may still have it: the next apply sends the destroy again first.
            registration->owed_hid_id = applied;
            return unregister;
        }
    }
    if (registration->members.empty()) {
        mark_clean(device, registration);
        return ADBHID_OK;
    }

    // 4. Register the joined descriptor under a new HID ID.
    std::uint16_t hid_id = 0U;
    const adbhid_result allocated = allocate_hid_id(device, &hid_id);
    if (allocated != ADBHID_OK) {
        return allocated;
    }
    const adbhid_node* first = registration->members.front();
    // Members of one uhid device share its identity; the first member's is the one sent, and the
    // control rules of all members are joined in open order.
    std::vector<adb::transport::ControlRule> rules;
    for (const adbhid_node* member : registration->members) {
        rules.insert(rules.end(), member->rules.begin(), member->rules.end());
    }
    const adb::transport::HidInfo info{registration->number,
                                       adb::detail::node_uses_report_ids(first)};
    const adbhid_result registered =
        transport->register_hid(hid_id, info, first->identity, rules, joined.bytes.data(),
                                joined.bytes.size(), timeouts.control_timeout_ms);
    if (registered != ADBHID_OK) {
        adb::detail::log_event(
            device->context, ADBHID_LOG_ERROR, "node_register", device, first,
            adb::detail::LogEventStatus{registered, 0, ADBHID_FRAME_CREATE, 0U,
                                        static_cast<std::uint32_t>(joined.bytes.size())});
        static_cast<void>(finish_transport_result(
            registered, "node.register", "Creating the uhid device failed.", nullptr,
            ADBHID_FRAME_CREATE, 0U, static_cast<std::uint32_t>(joined.bytes.size())));
        return registered;
    }
    registration->applied_hid_id = hid_id;
    for (adbhid_node* member : registration->members) {
        member->hid_id = hid_id;
        // The new HID device has never seen a battery level.
        member->battery_dirty = member->battery.has_value;
    }
    adb::detail::log_event(
        device->context, ADBHID_LOG_INFO, "node_register", device, first,
        adb::detail::LogEventStatus{ADBHID_OK, 0, ADBHID_FRAME_CREATE, 0U,
                                    static_cast<std::uint32_t>(joined.bytes.size())});
    mark_clean(device, registration);
    return ADBHID_OK;
}

adbhid_result commit_device(adbhid_device* device, const adbhid_commit_timeouts& timeouts) {
    adbhid_result first_result = ADBHID_OK;
    DeferredError first_error{};
    // apply_registration edits stale_order, so walk a copy.
    std::vector<Registration*> order = device->stale_order;
    for (const auto& registration : device->registrations) {
        // One that could not be queued (an allocation failed) is still stale.
        if (registration->stale &&
            std::find(order.begin(), order.end(), registration.get()) == order.end()) {
            order.push_back(registration.get());
        }
    }
    for (Registration* registration : order) {
        const adbhid_result result = apply_registration(device, registration, timeouts);
        if (result != ADBHID_OK && first_result == ADBHID_OK) {
            first_result = result;
            first_error = current_deferred_error(result, "device.commit",
                                                 "A registration could not be applied.");
        }
    }
    forget_empty_registrations(device);
    return first_result == ADBHID_OK ? ADBHID_OK : publish_deferred_error(first_error);
}

void forget_empty_registrations(adbhid_device* device) noexcept {
    auto& all = device->registrations;
    all.erase(std::remove_if(all.begin(), all.end(),
                             [](const std::unique_ptr<Registration>& registration) {
                                 return registration->members.empty() &&
                                        registration->applied_hid_id == 0U &&
                                        registration->owed_hid_id == 0U && !registration->stale;
                             }),
              all.end());
}

} // namespace adb::detail
