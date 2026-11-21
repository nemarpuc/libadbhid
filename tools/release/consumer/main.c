// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Smoke-links an installed package through its public C ABI and checks only
 * version identity, leaving protocol tests to the source-tree suite. */
#include <adbhid.h>

#include <stdint.h>

int main(void) {
    const uint32_t expected = ((uint32_t)ADBHID_VERSION_MAJOR << 24U) |
                              ((uint32_t)ADBHID_VERSION_MINOR << 16U) |
                              (uint32_t)ADBHID_VERSION_PATCH;
    return adbhid_version() == expected ? 0 : 1;
}
