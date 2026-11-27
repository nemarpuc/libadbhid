// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Keyboard profile: a full-NKRO one-bit Variable bitmap over one contiguous
 * Usage range. Every simultaneously pressed key gets its own bit, so there is
 * no array slot count and no ErrorRollOver overflow to configure. */
#include "profile_example.h"

static const char* const k_send_sequence[] = {
    "adbhid_keyboard_key(node, 0x04, 1)   press Keyboard a/A; the library sets its bitmap bit",
    "adbhid_node_submit(node, send_ms)  one accepted edge, one INPUT frame",
    "adbhid_keyboard_key(node, 0x04, 0)   release it; a held edge must reach one report",
    "adbhid_node_submit(node, send_ms)  submitting an opposite edge too early is BUSY", NULL};

int main(void) {
    adbhid_keyboard_options options;
    adbhid_spec* spec = NULL;
    adbhid_result result;

    adbhid_keyboard_options_init(&options);

    result = adbhid_spec_create_keyboard(&options, &spec);
    return adbhid_example_run("keyboard", ADBHID_PROFILE_KEYBOARD, result, spec, k_send_sequence);
}
