// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Drags one finger back and forth across the screen five times, so a person
 * watching the phone can confirm real touch input actually arrives.
 *
 * See docs/QUICKSTART.md for the full setup this assumes. Any screen can be
 * on when you run this; no text field is needed. Ctrl+C to stop early. */
#include "verify_common.h"

int main(void) {
    adbhid_context* context = NULL;
    adbhid_device* device = NULL;
    if (verify_open_first_device(&context, &device) != 0)
        return 1;

    /* A single fixed-slot Multi-Touch contact. The logical range 0..32767 is
     * unitless on the wire; the target's input stack maps it onto the actual
     * screen extent, so this drags fully across the screen regardless of its
     * physical size. */
    adbhid_touchscreen_options options;
    adbhid_touchscreen_options_init(&options);
    options.maximum_contacts = 1U;
    options.contacts_per_report = 1U;
    options.contact_count = adbhid_integer_field_make(0, 1, 1U);

    adbhid_spec* spec = NULL;
    adbhid_result result = adbhid_spec_create_touchscreen(&options, &spec);
    if (result != ADBHID_OK) {
        adbhid_device_close(device, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
        adbhid_context_destroy(context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
        return verify_fail("touchscreen spec create", result);
    }
    const adbhid_node_placement node_placement = verify_placement(1U);
    const adbhid_commit_timeouts node_timeouts = verify_timeouts();
    adbhid_node* node = NULL;
    result = adbhid_node_open(device, spec, &node_placement, &node_timeouts, &node);
    adbhid_spec_release(spec);
    if (result != ADBHID_OK) {
        adbhid_device_close(device, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
        adbhid_context_destroy(context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
        return verify_fail("touchscreen node open", result);
    }
    /* Android registers the HID asynchronously; input sent at once may be
     * refused or lost (docs/API.md). */
    verify_sleep_ms(100);

    printf("dragging across the screen 5 times over about 6 seconds. Watch the phone.\n");

    const int32_t y = 16000;
    const int steps = 40;
    for (int cycle = 0; cycle < 5; ++cycle) {
        const int32_t start_x = (cycle % 2 == 0) ? 3000 : 29000;
        const int32_t end_x = (cycle % 2 == 0) ? 29000 : 3000;

        result = adbhid_touchscreen_contact(node, 0U, 1U, start_x, y, NULL);
        if (result != ADBHID_OK) {
            adbhid_node_close(node, &node_timeouts);
            adbhid_device_close(device, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
            adbhid_context_destroy(context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
            return verify_fail("touch down", result);
        }
        result = verify_submit(node);
        if (result != ADBHID_OK) {
            adbhid_node_close(node, &node_timeouts);
            adbhid_device_close(device, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
            adbhid_context_destroy(context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
            return verify_fail("submit touch down", result);
        }

        for (int i = 1; i <= steps; ++i) {
            const int32_t x = start_x + (int32_t)((int64_t)(end_x - start_x) * i / steps);
            result = adbhid_touchscreen_contact(node, 0U, 1U, x, y, NULL);
            if (result != ADBHID_OK) {
                adbhid_node_close(node, &node_timeouts);
                adbhid_device_close(device, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
                adbhid_context_destroy(context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
                return verify_fail("touch move", result);
            }
            result = verify_submit(node);
            if (result != ADBHID_OK) {
                adbhid_node_close(node, &node_timeouts);
                adbhid_device_close(device, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
                adbhid_context_destroy(context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
                return verify_fail("submit touch move", result);
            }
            verify_sleep_ms(30);
        }

        result = adbhid_touchscreen_contact(node, 0U, 0U, end_x, y, NULL);
        if (result != ADBHID_OK) {
            adbhid_node_close(node, &node_timeouts);
            adbhid_device_close(device, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
            adbhid_context_destroy(context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
            return verify_fail("touch up", result);
        }
        result = verify_submit(node);
        if (result != ADBHID_OK) {
            adbhid_node_close(node, &node_timeouts);
            adbhid_device_close(device, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
            adbhid_context_destroy(context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
            return verify_fail("submit touch up", result);
        }
        verify_sleep_ms(300);
    }

    printf("done. Expected result: 5 left-right drags visible on screen.\n");
    adbhid_node_close(node, &node_timeouts);
    adbhid_device_close(device, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
    adbhid_context_destroy(context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
    return 0;
}
