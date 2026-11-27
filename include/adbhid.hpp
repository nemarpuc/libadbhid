// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
#pragma once

/* Every function of the C ABI in adbhid.h, forwarded unchanged under namespace adbhid without the
 * adbhid_ prefix; types, arguments, results and documentation are those of adbhid.h. On top of
 * them, at the end of this file: functions that return initialized options, and owning handles for
 * the two objects whose release cannot fail. */

#include "adbhid.h"

#include <memory>

namespace adbhid {

[[nodiscard]] inline const adbhid_error_detail* last_error() noexcept {
    return adbhid_last_error();
}
[[nodiscard]] inline const char* result_name(adbhid_result result) noexcept {
    return adbhid_result_name(result);
}
[[nodiscard]] inline uint32_t version() noexcept { return adbhid_version(); }
[[nodiscard]] inline adbhid_result context_create(const adbhid_context_options* options,
                                                  adbhid_context** out_context) noexcept {
    return adbhid_context_create(options, out_context);
}
[[nodiscard]] inline adbhid_result context_poll(adbhid_context* context,
                                                uint32_t timeout_ms) noexcept {
    return adbhid_context_poll(context, timeout_ms);
}
[[nodiscard]] inline adbhid_result context_destroy(adbhid_context* context,
                                                   uint32_t control_timeout_ms,
                                                   uint32_t drain_timeout_ms) noexcept {
    return adbhid_context_destroy(context, control_timeout_ms, drain_timeout_ms);
}
[[nodiscard]] inline adbhid_result context_destroy_blocking(adbhid_context* context,
                                                            uint32_t control_timeout_ms,
                                                            uint32_t drain_timeout_ms,
                                                            uint32_t timeout_ms) noexcept {
    return adbhid_context_destroy_blocking(context, control_timeout_ms, drain_timeout_ms,
                                           timeout_ms);
}
[[nodiscard]] inline adbhid_result discover(adbhid_context* context, uint32_t timeout_ms,
                                            adbhid_discovery** out_discovery) noexcept {
    return adbhid_discover(context, timeout_ms, out_discovery);
}
[[nodiscard]] inline size_t discovery_count(const adbhid_discovery* discovery) noexcept {
    return adbhid_discovery_count(discovery);
}
[[nodiscard]] inline const adbhid_device_info* discovery_get(const adbhid_discovery* discovery,
                                                             size_t index) noexcept {
    return adbhid_discovery_get(discovery, index);
}
inline void discovery_destroy(adbhid_discovery* discovery) noexcept {
    adbhid_discovery_destroy(discovery);
}
[[nodiscard]] inline adbhid_result device_open(adbhid_context* context,
                                               const adbhid_device_info* selected,
                                               const adbhid_device_options* options,
                                               adbhid_device** out_device) noexcept {
    return adbhid_device_open(context, selected, options, out_device);
}
[[nodiscard]] inline adbhid_result device_close(adbhid_device* device, uint32_t control_timeout_ms,
                                                uint32_t drain_timeout_ms) noexcept {
    return adbhid_device_close(device, control_timeout_ms, drain_timeout_ms);
}
[[nodiscard]] inline adbhid_result device_latched_error(adbhid_device* device) noexcept {
    return adbhid_device_latched_error(device);
}
[[nodiscard]] inline adbhid_result spec_create_keyboard(const adbhid_keyboard_options* options,
                                                        adbhid_spec** out_spec) noexcept {
    return adbhid_spec_create_keyboard(options, out_spec);
}
[[nodiscard]] inline adbhid_result spec_create_mouse(const adbhid_mouse_options* options,
                                                     adbhid_spec** out_spec) noexcept {
    return adbhid_spec_create_mouse(options, out_spec);
}
[[nodiscard]] inline adbhid_result spec_create_toggle(const adbhid_toggle_options* options,
                                                      adbhid_spec** out_spec) noexcept {
    return adbhid_spec_create_toggle(options, out_spec);
}
[[nodiscard]] inline adbhid_result spec_create_gamepad(const adbhid_gamepad_options* options,
                                                       adbhid_spec** out_spec) noexcept {
    return adbhid_spec_create_gamepad(options, out_spec);
}
[[nodiscard]] inline adbhid_result
spec_create_touchscreen(const adbhid_touchscreen_options* options,
                        adbhid_spec** out_spec) noexcept {
    return adbhid_spec_create_touchscreen(options, out_spec);
}
[[nodiscard]] inline adbhid_result spec_create_touchpad(const adbhid_touchpad_options* options,
                                                        adbhid_spec** out_spec) noexcept {
    return adbhid_spec_create_touchpad(options, out_spec);
}
[[nodiscard]] inline adbhid_result spec_create_pen(const adbhid_pen_options* options,
                                                   adbhid_spec** out_spec) noexcept {
    return adbhid_spec_create_pen(options, out_spec);
}
[[nodiscard]] inline adbhid_result spec_create_digitizer(const adbhid_digitizer_options* options,
                                                         adbhid_spec** out_spec) noexcept {
    return adbhid_spec_create_digitizer(options, out_spec);
}
[[nodiscard]] inline adbhid_result spec_create_raw(const adbhid_raw_options* options,
                                                   adbhid_spec** out_spec) noexcept {
    return adbhid_spec_create_raw(options, out_spec);
}
inline void spec_retain(adbhid_spec* spec) noexcept { adbhid_spec_retain(spec); }
inline void spec_release(adbhid_spec* spec) noexcept { adbhid_spec_release(spec); }
[[nodiscard]] inline adbhid_result spec_descriptor(const adbhid_spec* spec, const uint8_t** bytes,
                                                   size_t* length) noexcept {
    return adbhid_spec_descriptor(spec, bytes, length);
}
[[nodiscard]] inline adbhid_result spec_manifest(const adbhid_spec* spec,
                                                 adbhid_capability_manifest* manifest) noexcept {
    return adbhid_spec_manifest(spec, manifest);
}
[[nodiscard]] inline adbhid_result node_open(adbhid_device* device, adbhid_spec* spec,
                                             const adbhid_node_placement* placement,
                                             const adbhid_commit_timeouts* timeouts,
                                             adbhid_node** out_node) noexcept {
    return adbhid_node_open(device, spec, placement, timeouts, out_node);
}
[[nodiscard]] inline adbhid_result node_close(adbhid_node* node,
                                              const adbhid_commit_timeouts* timeouts) noexcept {
    return adbhid_node_close(node, timeouts);
}
[[nodiscard]] inline adbhid_result device_batch_begin(adbhid_device* device) noexcept {
    return adbhid_device_batch_begin(device);
}
[[nodiscard]] inline adbhid_result
device_batch_end(adbhid_device* device, const adbhid_commit_timeouts* timeouts) noexcept {
    return adbhid_device_batch_end(device, timeouts);
}
[[nodiscard]] inline adbhid_result device_commit(adbhid_device* device,
                                                 const adbhid_commit_timeouts* timeouts) noexcept {
    return adbhid_device_commit(device, timeouts);
}
[[nodiscard]] inline uint16_t node_id(const adbhid_node* node) noexcept {
    return adbhid_node_id(node);
}
[[nodiscard]] inline adbhid_result node_poll_event(adbhid_node* node, adbhid_event* event,
                                                   uint8_t* buffer, size_t capacity) noexcept {
    return adbhid_node_poll_event(node, event, buffer, capacity);
}
[[nodiscard]] inline adbhid_result node_set_rule_data(adbhid_node* node, size_t rule_index,
                                                      const uint8_t* data, size_t length,
                                                      uint32_t control_timeout_ms) noexcept {
    return adbhid_node_set_rule_data(node, rule_index, data, length, control_timeout_ms);
}
[[nodiscard]] inline adbhid_result device_control_reply(adbhid_device* device, uint32_t token,
                                                        adbhid_control_action action,
                                                        const uint8_t* data, size_t length,
                                                        uint32_t send_timeout_ms) noexcept {
    return adbhid_device_control_reply(device, token, action, data, length, send_timeout_ms);
}
[[nodiscard]] inline adbhid_result node_manifest(const adbhid_node* node,
                                                 adbhid_capability_manifest* manifest) noexcept {
    return adbhid_node_manifest(node, manifest);
}
[[nodiscard]] inline adbhid_result node_submit(adbhid_node* node,
                                               uint32_t send_timeout_ms) noexcept {
    return adbhid_node_submit(node, send_timeout_ms);
}
[[nodiscard]] inline adbhid_result node_submit_blocking(adbhid_node* node,
                                                        uint32_t timeout_ms) noexcept {
    return adbhid_node_submit_blocking(node, timeout_ms);
}
[[nodiscard]] inline adbhid_result keyboard_key(adbhid_node* node, uint16_t usage,
                                                uint32_t down) noexcept {
    return adbhid_keyboard_key(node, usage, down);
}
[[nodiscard]] inline adbhid_result mouse_move(adbhid_node* node, int32_t dx, int32_t dy) noexcept {
    return adbhid_mouse_move(node, dx, dy);
}
[[nodiscard]] inline adbhid_result mouse_scroll(adbhid_node* node, int32_t wheel,
                                                int32_t pan) noexcept {
    return adbhid_mouse_scroll(node, wheel, pan);
}
[[nodiscard]] inline adbhid_result mouse_button(adbhid_node* node, uint32_t button,
                                                uint32_t down) noexcept {
    return adbhid_mouse_button(node, button, down);
}
[[nodiscard]] inline adbhid_result toggle_usage(adbhid_node* node, uint16_t usage,
                                                uint32_t down) noexcept {
    return adbhid_toggle_usage(node, usage, down);
}
[[nodiscard]] inline adbhid_result gamepad_button(adbhid_node* node, uint32_t button,
                                                  uint32_t down) noexcept {
    return adbhid_gamepad_button(node, button, down);
}
[[nodiscard]] inline adbhid_result gamepad_axis(adbhid_node* node, size_t axis_index,
                                                int32_t value) noexcept {
    return adbhid_gamepad_axis(node, axis_index, value);
}
[[nodiscard]] inline adbhid_result gamepad_dpad(adbhid_node* node, uint32_t up, uint32_t down,
                                                uint32_t right, uint32_t left) noexcept {
    return adbhid_gamepad_dpad(node, up, down, right, left);
}
[[nodiscard]] inline adbhid_result
touchscreen_contact(adbhid_node* node, uint32_t contact_id, uint32_t down, int32_t x, int32_t y,
                    const adbhid_touchscreen_extra* extra) noexcept {
    return adbhid_touchscreen_contact(node, contact_id, down, x, y, extra);
}
[[nodiscard]] inline adbhid_result touchpad_contact(adbhid_node* node, uint32_t contact_id,
                                                    uint32_t down, int32_t x, int32_t y,
                                                    const adbhid_touchpad_extra* extra) noexcept {
    return adbhid_touchpad_contact(node, contact_id, down, x, y, extra);
}
[[nodiscard]] inline adbhid_result touchpad_button(adbhid_node* node, uint32_t button,
                                                   uint32_t down) noexcept {
    return adbhid_touchpad_button(node, button, down);
}
[[nodiscard]] inline adbhid_result pen_update(adbhid_node* node,
                                              const adbhid_pen_sample* sample) noexcept {
    return adbhid_pen_update(node, sample);
}
[[nodiscard]] inline adbhid_result
digitizer_update(adbhid_node* node, const adbhid_digitizer_sample* sample) noexcept {
    return adbhid_digitizer_update(node, sample);
}
[[nodiscard]] inline adbhid_result battery_update(adbhid_node* node, int32_t strength) noexcept {
    return adbhid_battery_update(node, strength);
}
[[nodiscard]] inline adbhid_result raw_submit(adbhid_node* node, const uint8_t* report,
                                              size_t length, uint32_t send_timeout_ms) noexcept {
    return adbhid_raw_submit(node, report, length, send_timeout_ms);
}

// ---- Initialized options ----------------------------------------------------------------
// Each returns what the C *_init function of the same name fills in:
//   auto options = adbhid::device_options();
[[nodiscard]] inline adbhid_context_options context_options() noexcept {
    adbhid_context_options value;
    adbhid_context_options_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_device_options device_options() noexcept {
    adbhid_device_options value;
    adbhid_device_options_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_node_placement node_placement() noexcept {
    adbhid_node_placement value;
    adbhid_node_placement_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_commit_timeouts commit_timeouts() noexcept {
    adbhid_commit_timeouts value;
    adbhid_commit_timeouts_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_keyboard_options keyboard_options() noexcept {
    adbhid_keyboard_options value;
    adbhid_keyboard_options_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_mouse_options mouse_options() noexcept {
    adbhid_mouse_options value;
    adbhid_mouse_options_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_toggle_options toggle_options() noexcept {
    adbhid_toggle_options value;
    adbhid_toggle_options_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_gamepad_options gamepad_options() noexcept {
    adbhid_gamepad_options value;
    adbhid_gamepad_options_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_touchscreen_options touchscreen_options() noexcept {
    adbhid_touchscreen_options value;
    adbhid_touchscreen_options_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_touchpad_options touchpad_options() noexcept {
    adbhid_touchpad_options value;
    adbhid_touchpad_options_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_pen_options pen_options() noexcept {
    adbhid_pen_options value;
    adbhid_pen_options_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_digitizer_options digitizer_options() noexcept {
    adbhid_digitizer_options value;
    adbhid_digitizer_options_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_raw_options raw_options() noexcept {
    adbhid_raw_options value;
    adbhid_raw_options_init(&value);
    return value;
}
[[nodiscard]] inline adbhid_capability_manifest capability_manifest() noexcept {
    adbhid_capability_manifest value;
    adbhid_capability_manifest_init(&value);
    return value;
}

// ---- Owning handles ---------------------------------------------------------------------
// A Context, Device or Node is closed with timeouts and may answer ADBHID_CLOSE_PENDING,
// which a destructor could neither report nor retry, so those stay plain pointers.
struct SpecRelease {
    void operator()(adbhid_spec* spec) const noexcept { adbhid_spec_release(spec); }
};
struct DiscoveryDestroy {
    void operator()(adbhid_discovery* discovery) const noexcept {
        adbhid_discovery_destroy(discovery);
    }
};
// Holds one reference: adbhid_spec* raw; adbhid::spec_create_mouse(&o, &raw); SpecPtr spec{raw};
using SpecPtr = std::unique_ptr<adbhid_spec, SpecRelease>;
using DiscoveryPtr = std::unique_ptr<adbhid_discovery, DiscoveryDestroy>;

} // namespace adbhid
