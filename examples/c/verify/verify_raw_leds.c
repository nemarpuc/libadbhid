// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Output and Feature reports through a raw descriptor of the caller's own.
 *
 * The descriptor is a boot-style keyboard with Report ID 1: an Input report (modifiers, a reserved
 * byte, six keys), an Output report (the five LEDs) and a vendor Feature report. The program
 * presses Caps Lock twice. Android toggles its Caps Lock state and writes the LED to the device, so
 * the phone sends an Output report back: the program prints each event it gets. Nothing needs to be
 * open on the phone.
 *
 * It also gives the Node two control rules: an ANSWER rule for GET_REPORT of Feature report 1,
 * whose bytes it changes after the Node is open, and an ASK rule for every SET_REPORT, which the
 * program would answer with adbhid_device_control_reply. The phone only sends these when an
 * application does, so that part is checked by the calls succeeding.
 *
 * See docs/QUICKSTART.md for the setup. Set VERIFY_BUS=24 to present the device as a built-in one.
 */
#include "verify_common.h"

static const uint8_t kDescriptor[] = {
    0x05, 0x01, 0x09, 0x06, 0xA1, 0x01, 0x85, 0x01,             /* Keyboard, Report ID 1 */
    0x05, 0x07, 0x19, 0xE0, 0x29, 0xE7, 0x15, 0x00, 0x25, 0x01, /* modifier bits */
    0x75, 0x01, 0x95, 0x08, 0x81, 0x02,                         /* Input */
    0x95, 0x01, 0x75, 0x08, 0x81, 0x01,                         /* Input: reserved byte */
    0x95, 0x06, 0x75, 0x08, 0x15, 0x00, 0x25, 0x65, 0x05, 0x07,
    0x19, 0x00, 0x29, 0x65, 0x81, 0x00, /* Input: six keys */
    0x05, 0x08, 0x19, 0x01, 0x29, 0x05, 0x15, 0x00, 0x25, 0x01,
    0x95, 0x05, 0x75, 0x01, 0x91, 0x02, /* Output: five LEDs */
    0x95, 0x01, 0x75, 0x03, 0x91, 0x01, /* Output: padding */
    0x06, 0x00, 0xFF, 0x09, 0x01, 0x75, 0x08, 0x95, 0x02, 0x15,
    0x00, 0x26, 0xFF, 0x00, 0xB1, 0x02, /* Feature: 2 bytes */
    0xC0};

#define KEY_CAPS_LOCK 0x39U

static adbhid_result press(adbhid_node* node, uint8_t key) {
    uint8_t report[9] = {1U, 0U, 0U, key, 0U, 0U, 0U, 0U, 0U};
    adbhid_result result = adbhid_raw_submit(node, report, sizeof(report), ADBHID_SEND_TIMEOUT_MS);
    if (result != ADBHID_OK)
        return result;
    verify_sleep_ms(80);
    report[3] = 0U;
    return adbhid_raw_submit(node, report, sizeof(report), ADBHID_SEND_TIMEOUT_MS);
}

/* Prints what the phone sent for about wait_ms milliseconds. Returns how many Output reports. */
static int show_events(adbhid_device* device, adbhid_node* node, int wait_ms) {
    int outputs = 0;
    for (int waited = 0; waited < wait_ms; waited += 20) {
        adbhid_event event;
        uint8_t buffer[64];
        memset(&event, 0, sizeof(event));
        event.struct_size = (uint32_t)sizeof(event);
        const adbhid_result result = adbhid_node_poll_event(node, &event, buffer, sizeof(buffer));
        if (result == ADBHID_ERR_TIMEOUT) {
            verify_sleep_ms(20);
            continue;
        }
        if (result != ADBHID_OK) {
            verify_fail("poll output", result);
            return -1;
        }
        printf("event kind=%d type=%u report_id=%u token=%u length=%u bytes:", (int)event.kind,
               (unsigned)event.report_type, (unsigned)event.report_id,
               (unsigned)event.control_token, (unsigned)event.length);
        for (size_t i = 0U; i < event.length; ++i)
            printf(" %02x", (unsigned)buffer[i]);
        printf("\n");
        if (event.control_token != 0U) { /* a request the ASK rule holds: accept it */
            const adbhid_result replied = adbhid_device_control_reply(
                device, event.control_token, ADBHID_CONTROL_ACTION_ANSWER, NULL, 0U,
                ADBHID_SEND_TIMEOUT_MS);
            if (replied != ADBHID_OK)
                verify_fail("reply", replied);
        }
        if (event.kind == ADBHID_EVENT_OUTPUT_REPORT)
            ++outputs;
    }
    return outputs;
}

int main(void) {
    adbhid_context* context = NULL;
    adbhid_device* device = NULL;
    if (verify_open_first_device(&context, &device) != 0)
        return 1;

    adbhid_raw_report report;
    memset(&report, 0, sizeof(report));
    report.report_id.enabled = 1U;
    report.report_id.value = 1U;
    report.wire_length = 9U;
    adbhid_raw_options options;
    adbhid_raw_options_init(&options);
    options.descriptor = kDescriptor;
    options.descriptor_length = sizeof(kDescriptor);
    options.reports = &report;
    options.report_count = 1U;
    options.acknowledges_no_android_support = 1U;
    options.requires_output = 1U;
    options.requires_feature_response = 1U;
    adbhid_spec* spec = NULL;
    adbhid_result result = adbhid_spec_create_raw(&options, &spec);
    adbhid_node* node = NULL;
    int status = 1;
    const adbhid_commit_timeouts timeouts = verify_timeouts();
    if (result != ADBHID_OK) {
        verify_fail("raw spec create", result);
        goto done;
    }
    const uint8_t initial[3] = {1U, 0x00U, 0x00U};
    adbhid_control_rule rules[2];
    memset(rules, 0, sizeof(rules));
    rules[0].direction = ADBHID_CONTROL_GET_REPORT;
    rules[0].match_report_type = 1U;
    rules[0].report_type = ADBHID_REPORT_TYPE_FEATURE;
    rules[0].match_report_id = 1U;
    rules[0].report_id = 1U;
    rules[0].action = ADBHID_CONTROL_ANSWER;
    rules[0].data = initial;
    rules[0].length = sizeof(initial);
    rules[1].direction = ADBHID_CONTROL_SET_REPORT;
    rules[1].action = ADBHID_CONTROL_ASK;
    rules[1].timeout_ms = 1000U;
    rules[1].when_late = ADBHID_CONTROL_ACTION_STALL;
    adbhid_node_placement placement = verify_placement(1U);
    placement.rule_count = 2U;
    placement.rules = rules;
    result = adbhid_node_open(device, spec, &placement, &timeouts, &node);
    adbhid_spec_release(spec);
    if (result != ADBHID_OK) {
        verify_fail("raw node open", result);
        goto done;
    }

    const uint8_t answer[3] = {1U, 0xABU, 0xCDU};
    result = adbhid_node_set_rule_data(node, 0U, answer, sizeof(answer), ADBHID_CONTROL_TIMEOUT_MS);
    if (result != ADBHID_OK) {
        verify_fail("set rule data", result);
        goto done;
    }
    printf("rule data set after open\n");

    show_events(device, node, 300); /* the phone's open of the device */
    int total = 0;
    for (int round = 1; round <= 2; ++round) {
        printf("pressing Caps Lock (%d of 2)\n", round);
        result = press(node, KEY_CAPS_LOCK);
        if (result != ADBHID_OK) {
            verify_fail("press", result);
            goto done;
        }
        const int outputs = show_events(device, node, 1500);
        if (outputs < 0)
            goto done;
        total += outputs;
    }
    printf("Output reports received: %d. Expected: 2 (LED on, then off; the second byte is the "
           "LED mask).\n",
           total);
    status = total >= 1 ? 0 : 2;

done:
    if (node != NULL)
        adbhid_node_close(node, &timeouts);
    adbhid_device_close(device, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
    adbhid_context_destroy(context, ADBHID_CONTROL_TIMEOUT_MS, ADBHID_DRAIN_TIMEOUT_MS);
    return status;
}
