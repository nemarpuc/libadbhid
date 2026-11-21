// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* One Context, every ready device the adb server lists: a keyboard and a mouse that share one uhid
 * device (a "combo"), and a touchscreen of its own, all opened in one batch. It types a key, moves
 * the mouse, taps the screen and listens for LED changes from the phone. docs/EXAMPLES.md explains
 * each value.
 *
 *   adbhid_example_c shared     the caller reads from the connection itself
 * (ADBHID_EVENT_CALLER_POLL) adbhid_example_c threaded   the library reads in a thread of its own
 * (ADBHID_EVENT_INTERNAL_THREAD)
 *
 * The adb server is at ADB_SERVER_HOST:ADB_SERVER_PORT, else 127.0.0.1:5037. Without a server the
 * program says so and exits 0, so it can run in CI, which has no phone. */
#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif
#include "adbhid.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <time.h>
#endif

static void sleep_ms(int milliseconds) {
#if defined(_WIN32)
    Sleep((DWORD)milliseconds);
#else
    struct timespec ts;
    ts.tv_sec = milliseconds / 1000;
    ts.tv_nsec = (long)(milliseconds % 1000) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

static const uint32_t k_timeout_ms = 2000U;
static const uint32_t k_drain_ms = 1000U;
static const uint16_t k_keyboard_a_usage = 0x04U; /* HUT 1.7 section 10. */

static int report(const char* what, adbhid_result result) {
    const adbhid_error_detail* detail = adbhid_last_error();
    fprintf(stderr, "%s: %s (%s)\n", what, adbhid_result_name(result),
            detail != NULL && detail->reason != NULL ? detail->reason : "no reason");
    return 1;
}

static adbhid_node_placement placement(uint32_t registration, const char* name) {
    adbhid_node_placement value;
    adbhid_node_placement_init(&value);
    value.registration = registration;
    value.identity.name = name;
    value.identity.bus = 3U; /* BUS_USB: Android treats the device as external. */
    value.identity.vendor = 0x18D1U;
    value.identity.product = 0x4EE1U;
    return value;
}

static int drive(adbhid_context* context, adbhid_device* device, int threaded) {
    adbhid_keyboard_options keyboard_options;
    adbhid_keyboard_options_init(&keyboard_options);
    keyboard_options.report_id.enabled = 1U; /* Nodes that share a device need Report IDs. */
    keyboard_options.report_id.value = 1U;
    adbhid_mouse_options mouse_options;
    adbhid_mouse_options_init(&mouse_options);
    mouse_options.report_id.enabled = 1U;
    mouse_options.report_id.value = 2U;
    adbhid_touchscreen_options touch_options;
    adbhid_touchscreen_options_init(&touch_options);
    adbhid_spec *keyboard_spec = NULL, *mouse_spec = NULL, *touch_spec = NULL;
    adbhid_result result = adbhid_spec_create_keyboard(&keyboard_options, &keyboard_spec);
    if (result == ADBHID_OK)
        result = adbhid_spec_create_mouse(&mouse_options, &mouse_spec);
    if (result == ADBHID_OK)
        result = adbhid_spec_create_touchscreen(&touch_options, &touch_spec);
    if (result != ADBHID_OK)
        return report("spec create", result);

    adbhid_commit_timeouts timeouts;
    adbhid_commit_timeouts_init(&timeouts);
    timeouts.control_timeout_ms = k_timeout_ms;
    timeouts.drain_timeout_ms = k_drain_ms;

    /* A batch sends nothing until it ends, then creates each uhid device once. */
    adbhid_node *keyboard = NULL, *mouse = NULL, *touch = NULL;
    const adbhid_node_placement combo = placement(1U, "libadbhid combo");
    const adbhid_node_placement screen = placement(2U, "libadbhid touchscreen");
    result = adbhid_device_batch_begin(device);
    if (result == ADBHID_OK)
        result = adbhid_node_open(device, keyboard_spec, &combo, &timeouts, &keyboard);
    if (result == ADBHID_OK)
        result = adbhid_node_open(device, mouse_spec, &combo, &timeouts, &mouse);
    if (result == ADBHID_OK)
        result = adbhid_node_open(device, touch_spec, &screen, &timeouts, &touch);
    if (result == ADBHID_OK)
        result = adbhid_device_batch_end(device, &timeouts);
    adbhid_spec_release(keyboard_spec);
    adbhid_spec_release(mouse_spec);
    adbhid_spec_release(touch_spec);
    if (result != ADBHID_OK)
        return report("node open", result);

    (void)adbhid_keyboard_key(keyboard, k_keyboard_a_usage, 1U);
    result = adbhid_node_submit_blocking(keyboard, k_timeout_ms);
    sleep_ms(30);
    (void)adbhid_keyboard_key(keyboard, k_keyboard_a_usage, 0U);
    if (result == ADBHID_OK)
        result = adbhid_node_submit_blocking(keyboard, k_timeout_ms);
    (void)adbhid_mouse_move(mouse, 30, 10);
    if (result == ADBHID_OK)
        result = adbhid_node_submit_blocking(mouse, k_timeout_ms);
    if (result != ADBHID_OK)
        return report("send", result);

    /* LEDs and rumble come back as output events. The caller-poll mode reads them here. */
    for (int i = 0; i < 5; ++i) {
        if (!threaded)
            (void)adbhid_context_poll(context, 20U);
        uint8_t bytes[64];
        adbhid_output_event event;
        memset(&event, 0, sizeof(event));
        event.struct_size = sizeof(event);
        if (adbhid_node_poll_output(keyboard, &event, bytes, sizeof(bytes)) == ADBHID_OK)
            printf("output event %d, %u bytes\n", (int)event.kind, (unsigned)event.length);
        else
            sleep_ms(10);
    }
    return 0;
}

int main(int argc, char** argv) {
    const int threaded = argc > 1 && strcmp(argv[1], "threaded") == 0;
    const char* host = getenv("ADB_SERVER_HOST");
    const char* port = getenv("ADB_SERVER_PORT");
    adbhid_context_options context_options;
    adbhid_context_options_init(&context_options);
    context_options.event_mode = threaded ? ADBHID_EVENT_INTERNAL_THREAD : ADBHID_EVENT_CALLER_POLL;
    context_options.server_host = host != NULL ? host : "127.0.0.1";
    context_options.server_port = port != NULL ? (uint16_t)strtoul(port, NULL, 10) : 5037U;
    adbhid_context* context = NULL;
    adbhid_result result = adbhid_context_create(&context_options, &context);
    if (result != ADBHID_OK)
        return report("context create", result);

    adbhid_discovery* discovery = NULL;
    /* Windows reports a refused connection only after about two seconds. */
    result = adbhid_discover(context, 5000U, &discovery);
    if (result == ADBHID_ERR_NO_SERVER) {
        printf("no adb server at %s:%u; nothing to do\n", context_options.server_host,
               (unsigned)context_options.server_port);
        (void)adbhid_context_destroy_blocking(context, k_timeout_ms, k_drain_ms, k_drain_ms);
        return 0;
    }
    if (result != ADBHID_OK) {
        (void)adbhid_context_destroy_blocking(context, k_timeout_ms, k_drain_ms, k_drain_ms);
        return report("discover", result);
    }

    int failed = 0;
    for (size_t i = 0U; i < adbhid_discovery_count(discovery) && !failed; ++i) {
        const adbhid_device_info* info = adbhid_discovery_get(discovery, i);
        if (info == NULL || strcmp(info->state, "device") != 0) {
            printf("skipping %s (%s)\n", info != NULL ? info->serial : "?",
                   info != NULL ? info->state : "?");
            continue;
        }
        adbhid_device_options device_options;
        adbhid_device_options_init(&device_options);
        device_options.agent_directory = "/data/local/tmp";
        device_options.connect_timeout_ms = 5000U;
        device_options.maximum_report_bytes = 256U;
        device_options.validate_reports = 1U;
        device_options.linux_hid.descriptor_bytes = 4096U;
        device_options.linux_hid.fields_per_report = 256U;
        device_options.linux_hid.global_stack_depth = 4U;
        device_options.linux_hid.usages = 12288U;
        device_options.linux_hid.report_data_bits = 65528U;
        device_options.linux_hid.report_size_bits = 256U;
        adbhid_device* device = NULL;
        result = adbhid_device_open(context, info, &device_options, &device);
        if (result != ADBHID_OK) {
            failed = report("device open", result);
            break;
        }
        printf("opened %s\n", info->serial);
        failed = drive(context, device, threaded);
        /* Closing the Device closes its Nodes: neutral reports go out, the uhid devices are
         * destroyed and the agent ends. */
        result = adbhid_device_close(device, k_timeout_ms, k_drain_ms);
        if (result != ADBHID_OK)
            failed = report("device close", result);
    }
    adbhid_discovery_destroy(discovery);
    result = adbhid_context_destroy_blocking(context, k_timeout_ms, k_drain_ms, k_drain_ms);
    if (result != ADBHID_OK)
        failed = report("context destroy", result);
    return failed;
}
