// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * The battery report any generated profile can carry: its mutator.
 */

#include "profiles/state_support.hpp"

using namespace adb::state_build;

extern "C" {

static adbhid_result adbhid_battery_update_impl(adbhid_node* node, const std::int32_t strength) {
    adb::detail::clear_error();
    if (node == nullptr || node->closed || node->spec == nullptr || !node->spec->has_battery) {
        set_error(ADBHID_ERR_PARAM, "battery.update", "The node has no battery report.");
        return ADBHID_ERR_PARAM;
    }
    const adbhid_result link = link_available(node, "battery.update");
    if (link != ADBHID_OK)
        return link;
    if (node->transfer_inflight.load(std::memory_order_acquire)) {
        set_error(ADBHID_ERR_BUSY, "battery.update", "The node has one report in flight.");
        return ADBHID_ERR_BUSY;
    }
    if (!in_range(strength, node->spec->battery.strength)) {
        set_error(ADBHID_ERR_PARAM, "battery.strength", "The value is outside the declared range.");
        return ADBHID_ERR_PARAM;
    }
    // The first value is always a change, even when it equals the zero the
    // state starts with.
    const bool changed = !node->battery.has_value || node->battery.strength != strength;
    node->battery.has_value = true;
    node->battery.strength = strength;
    node->battery_dirty = node->battery_dirty || changed;
    return ADBHID_OK;
}

adbhid_result ADBHID_CALL adbhid_battery_update(adbhid_node* node, const std::int32_t strength) {
    return abi_state_result(node, "battery.update",
                            [&] { return adbhid_battery_update_impl(node, strength); });
}

} // extern "C"
