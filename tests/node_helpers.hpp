// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Test-only helpers for opening Nodes: a placement and a pair of waits written as one expression.
 * They never enter the library ABI. */
#pragma once

#include "adbhid.h"

#include <array>
#include <cstddef>
#include <cstdint>

// A placement with a registration number of its own, so Nodes opened one after another are
// separate uhid devices, and an identity on the USB bus (3). A test that wants a shared
// registration, or another identity, builds its placement by hand. The structure lives in a ring
// of static slots, so a call may be written inline in an argument list.
inline const adbhid_node_placement* separate_placement(const std::uint32_t bus = 3U) {
    static std::array<adbhid_node_placement, 64U> ring{};
    static std::size_t at = 0U;
    static std::uint32_t next_registration = 1000U;
    adbhid_node_placement& placement = ring[at++ % ring.size()];
    placement = adbhid_node_placement{};
    placement.struct_size = static_cast<std::uint32_t>(sizeof(placement));
    placement.registration = next_registration++;
    placement.identity.name = "libadbhid test device";
    placement.identity.bus = bus;
    placement.identity.vendor = 0x18D1U;
    placement.identity.product = 0x4EE1U;
    return &placement;
}

// Both waits of a commit, kept in a ring of static slots like separate_placement.
inline const adbhid_commit_timeouts* commit_timeouts_of(const std::uint32_t control_timeout_ms,
                                                        const std::uint32_t drain_timeout_ms) {
    static std::array<adbhid_commit_timeouts, 64U> ring{};
    static std::size_t at = 0U;
    adbhid_commit_timeouts& timeouts = ring[at++ % ring.size()];
    timeouts = adbhid_commit_timeouts{static_cast<std::uint32_t>(sizeof(timeouts)), 0U,
                                      control_timeout_ms, drain_timeout_ms};
    return &timeouts;
}
