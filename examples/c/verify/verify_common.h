// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Shared device-connection helper for examples/c/verify/. Each program here
 * is meant to be run against a real phone and watched, not just compiled: it
 * prints what to do, waits, then does one clearly described thing. See
 * docs/QUICKSTART.md for the full walkthrough this directory implements.
 */
#ifndef ADBHID_VERIFY_COMMON_H
#define ADBHID_VERIFY_COMMON_H

#if !defined(_WIN32) && !defined(_POSIX_C_SOURCE)
/* Must be defined before any system header is included in this translation
 * unit, or glibc's feature-test-macro selection will already be locked in
 * and nanosleep() below will not be declared. */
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

/* nanosleep is POSIX-only; MSVC/Windows has no equivalent libc symbol, so this
 * dispatches to Sleep() there instead. Every verify_*.c program uses this
 * instead of calling nanosleep directly. */
static void verify_sleep_ms(int milliseconds) {
#if defined(_WIN32)
    Sleep((DWORD)milliseconds);
#else
    struct timespec ts;
    ts.tv_sec = milliseconds / 1000;
    ts.tv_nsec = (long)(milliseconds % 1000) * 1000000L;
    nanosleep(&ts, NULL);
#endif
}

/* One Node per registration: each Node is its own uhid device on the phone. The identity is what
 * the phone's input system sees: bus 3 (BUS_USB) makes Android treat the device as an external
 * keyboard or mouse; VERIFY_BUS=24 (0x18, BUS_I2C) makes it a built-in one (docs/PROTOCOL.md). */
static adbhid_node_placement verify_placement(uint32_t registration) {
    const char* text = getenv("VERIFY_BUS");
    adbhid_node_placement placement;
    adbhid_node_placement_init(&placement);
    placement.registration = registration;
    placement.identity.name = "libadbhid verify";
    placement.identity.bus = text != NULL ? (uint32_t)strtoul(text, NULL, 0) : 3U;
    placement.identity.vendor = 0x18D1U;
    placement.identity.product = 0x4EE1U;
    return placement;
}

static adbhid_commit_timeouts verify_timeouts(void) {
    adbhid_commit_timeouts timeouts;
    adbhid_commit_timeouts_init(&timeouts);
    timeouts.control_timeout_ms = ADBHID_CONTROL_TIMEOUT_MS;
    timeouts.drain_timeout_ms = ADBHID_DRAIN_TIMEOUT_MS;
    return timeouts;
}

static int verify_fail(const char* what, adbhid_result result) {
    /* Read before adbhid_result_name(), a public call that replaces the record;
     * argument evaluation order would otherwise decide which one is printed. */
    const adbhid_error_detail* detail = adbhid_last_error();
    const char* field = detail != NULL && detail->field != NULL ? detail->field : "no field";
    const char* reason = detail != NULL && detail->reason != NULL ? detail->reason : "no reason";
    fprintf(stderr, "%s failed: %s (%s: %s)\n", what, adbhid_result_name(result), field, reason);
    return 1;
}

/* The library never retries. A report the agent refuses (ADBHID_ERR_STALL) stays pending, so this
 * program resends it itself, a bounded number of times. A timeout is not resent: it may have been
 * delivered. */
static adbhid_result verify_submit(adbhid_node* node) {
    adbhid_result result = ADBHID_ERR_STALL;
    for (int attempt = 0; attempt < 20 && result == ADBHID_ERR_STALL; ++attempt) {
        if (attempt != 0)
            verify_sleep_ms(1);
        result = adbhid_node_submit_blocking(node, ADBHID_SEND_TIMEOUT_MS);
    }
    return result;
}

/* Discovers the devices the adb server (ADB_SERVER_HOST and ADB_SERVER_PORT, else 127.0.0.1:5037)
 * lists and opens the first one that is ready. On success the caller owns *out_context and
 * *out_device and must close/destroy them; on failure both are left null and a message has already
 * been printed. */
static int verify_open_first_device(adbhid_context** out_context, adbhid_device** out_device) {
    *out_context = NULL;
    *out_device = NULL;

    const char* host = getenv("ADB_SERVER_HOST");
    const char* port_text = getenv("ADB_SERVER_PORT");
    adbhid_context_options context_options;
    adbhid_context_options_init(&context_options);
    context_options.server_host = host != NULL ? host : "127.0.0.1";
    context_options.server_port =
        port_text != NULL ? (uint16_t)strtoul(port_text, NULL, 10) : 5037U;
    adbhid_result result = adbhid_context_create(&context_options, out_context);
    if (result != ADBHID_OK)
        return verify_fail("context create", result);

    adbhid_discovery* discovery = NULL;
    result = adbhid_discover(*out_context, ADBHID_CONTROL_TIMEOUT_MS, &discovery);
    if (result != ADBHID_OK) {
        adbhid_context_destroy(*out_context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
        *out_context = NULL;
        return verify_fail("discover (is the adb server running? try `adb start-server`)", result);
    }
    const adbhid_device_info* info = NULL;
    for (size_t i = 0U; i < adbhid_discovery_count(discovery); ++i) {
        const adbhid_device_info* candidate = adbhid_discovery_get(discovery, i);
        if (candidate != NULL && strcmp(candidate->state, "device") == 0) {
            info = candidate;
            break;
        }
    }
    if (info == NULL) {
        fprintf(stderr, "no ready device. Is USB debugging on, and has the phone accepted this "
                        "computer's key (state \"unauthorized\" until it does)? "
                        "See docs/QUICKSTART.md.\n");
        adbhid_discovery_destroy(discovery);
        adbhid_context_destroy(*out_context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
        *out_context = NULL;
        return 1;
    }
    printf("using device: %s (%s)\n", info->model[0] != '\0' ? info->model : "(no model)",
           info->serial);

    adbhid_device_options device_options;
    adbhid_device_options_init(&device_options);
    device_options.agent_directory = "/data/local/tmp";
    device_options.connect_timeout_ms = 5000U;
    device_options.maximum_report_bytes = 256U;
    device_options.linux_hid.descriptor_bytes = 4096U;
    device_options.linux_hid.fields_per_report = 256U;
    device_options.linux_hid.global_stack_depth = 4U;
    device_options.linux_hid.usages = 12288U;
    device_options.linux_hid.report_data_bits = 65528U;
    device_options.linux_hid.report_size_bits = 256U;

    result = adbhid_device_open(*out_context, info, &device_options, out_device);
    adbhid_discovery_destroy(discovery);
    if (result != ADBHID_OK) {
        adbhid_context_destroy(*out_context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
        *out_context = NULL;
        return verify_fail("device open", result);
    }
    return 0;
}

#endif
