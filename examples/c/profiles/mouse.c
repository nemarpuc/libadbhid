// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Mouse profile as adbhid_mouse_options_init sets it: five buttons, 16-bit relative X and Y, and
 * an 8-bit Wheel and AC Pan. */
#include "profile_example.h"

static const char* const k_send_sequence[] = {
    "adbhid_mouse_move(node, 10, -5)   pending totals are 64-bit and signed",
    "adbhid_mouse_scroll(node, 1, 0)   Wheel and AC Pan are independent",
    "adbhid_mouse_button(node, 1, 1)   buttons count from 1",
    "adbhid_node_submit(node, send_ms)  only the submitted fragment is consumed", NULL};

int main(void) {
    adbhid_mouse_options options;
    adbhid_spec* spec = NULL;
    adbhid_result result;

    adbhid_mouse_options_init(&options);

    result = adbhid_spec_create_mouse(&options, &spec);
    return adbhid_example_run("mouse", ADBHID_PROFILE_MOUSE, result, spec, k_send_sequence);
}
