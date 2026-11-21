// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Checks that the C++ header forwards to the C ABI under namespace adbhid. */
#include "adbhid.hpp"

#include <cstdint>

// Every wait is an argument of the call and has no default; these are the tests' own choices.
inline constexpr std::uint32_t kControlTimeoutMs = 20U;
inline constexpr std::uint32_t kSendTimeoutMs = 20U;
inline constexpr std::uint32_t kDrainTimeoutMs = 20U;

int main() {
    if (adbhid::version() != adbhid_version() || adbhid::result_name(ADBHID_OK) == nullptr ||
        adbhid::keyboard_key(nullptr, 0U, 0U) != ADBHID_ERR_PARAM ||
        adbhid::mouse_move(nullptr, 0, 0) != ADBHID_ERR_PARAM ||
        adbhid::node_submit(nullptr, kSendTimeoutMs) != ADBHID_ERR_PARAM ||
        adbhid::context_create(nullptr, nullptr) != ADBHID_ERR_PARAM ||
        adbhid::last_error() != adbhid_last_error()) {
        return 1;
    }

    const adbhid_device_options device = adbhid::device_options();
    if (device.struct_size != sizeof(device) || device.validate_reports != 0U ||
        adbhid::node_placement().struct_size != sizeof(adbhid_node_placement)) {
        return 1;
    }

    const adbhid_keyboard_options keyboard = adbhid::keyboard_options();
    adbhid_spec* raw_spec = nullptr;
    if (adbhid::spec_create_keyboard(&keyboard, &raw_spec) != ADBHID_OK) {
        return 1;
    }
    const adbhid::SpecPtr spec{raw_spec};
    adbhid_capability_manifest manifest = adbhid::capability_manifest();
    if (adbhid::spec_manifest(spec.get(), &manifest) != ADBHID_OK ||
        manifest.profile_kind != ADBHID_PROFILE_KEYBOARD) {
        return 1;
    }
    const adbhid::DiscoveryPtr empty{};
    return 0;
}
