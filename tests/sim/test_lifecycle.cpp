// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* What happens around the report path: teardown with Devices and Nodes still open, the phone
 * going away in the middle of a call, batches and shared registrations that fail half way, the
 * battery report, touch frames in several reports and raw reports. */
#include "sim/sim_support.hpp"

#include <array>
#include <cstring>
#include <vector>

namespace {

using sim::kControlTimeoutMs;
using sim::kDrainTimeoutMs;
using sim::kSendTimeoutMs;

bool field_is(const char* field) {
    const adbhid_error_detail* detail = adbhid_last_error();
    return detail->field != nullptr && std::strcmp(detail->field, field) == 0;
}

const adbhid_commit_timeouts* timeouts() {
    return commit_timeouts_of(kControlTimeoutMs, kDrainTimeoutMs);
}

adbhid_node* open_node(adbhid_device* device, adbhid_spec* spec) {
    adbhid_node* node = nullptr;
    ADBHID_CHECK(adbhid_node_open(device, spec, separate_placement(), timeouts(), &node) ==
                 ADBHID_OK);
    return node;
}

// Waits until the library has seen that the agent is gone.
bool lose_phone(sim::Session& s) {
    s.server.drop_agent();
    return s.pump_until(
        [&s] { return adbhid_device_latched_error(s.device) == ADBHID_ERR_NO_DEVICE; });
}

// A Context takes its Devices and their Nodes with it, releasing what they hold first.
void test_destroy_with_everything_open(const adbhid_event_mode mode, const bool blocking) {
    sim::Session s;
    ADBHID_CHECK(s.open_context(mode) && s.open_device() == ADBHID_OK);
    adbhid_spec* keyboard = sim::make_keyboard_spec();
    adbhid_spec* mouse = sim::make_mouse_spec();
    adbhid_node* first = open_node(s.device, keyboard);
    adbhid_node* second = open_node(s.device, mouse);
    adbhid_spec_release(keyboard);
    adbhid_spec_release(mouse);
    ADBHID_CHECK(adbhid_keyboard_key(first, 0x04U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_submit(first, kSendTimeoutMs) == ADBHID_OK);
    ADBHID_CHECK(adbhid_mouse_button(second, 1U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_submit(second, kSendTimeoutMs) == ADBHID_OK);
    const adbhid_result result =
        blocking ? adbhid_context_destroy_blocking(s.context, kControlTimeoutMs, kDrainTimeoutMs,
                                                   kDrainTimeoutMs)
                 : adbhid_context_destroy(s.context, kControlTimeoutMs, kDrainTimeoutMs);
    ADBHID_CHECK(result == ADBHID_OK);
    s.context = nullptr;
    s.device = nullptr;
    ADBHID_CHECK(s.server.wait_agent_exit(1U, 2000U));
    // Two presses and two releases.
    ADBHID_CHECK(s.server.inputs().size() == 4U);
    ADBHID_CHECK(s.server.destroyed().size() == 2U);
}

// Every call on a phone that is gone reports it, and every close still consumes its handle.
void test_close_after_the_phone_left(const adbhid_event_mode mode) {
    sim::Session s;
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(s.open(spec, mode));
    adbhid_node* second = open_node(s.device, spec);
    ADBHID_CHECK(adbhid_keyboard_key(s.node, 0x04U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_submit_blocking(s.node, kSendTimeoutMs) == ADBHID_OK);
    s.server.drop_agent();
    // The library is polled before the server is waited for: with Winsock, the fake agent's blocked
    // read returns only after this end of the connection is closed.
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (adbhid_device_latched_error(s.device) != ADBHID_ERR_NO_DEVICE &&
           std::chrono::steady_clock::now() < deadline) {
        if (mode == ADBHID_EVENT_CALLER_POLL)
            static_cast<void>(adbhid_context_poll(s.context, 5U));
    }
    ADBHID_CHECK(adbhid_device_latched_error(s.device) == ADBHID_ERR_NO_DEVICE);
    adbhid_node* third = nullptr;
    ADBHID_CHECK(adbhid_node_open(s.device, spec, separate_placement(), timeouts(), &third) ==
                 ADBHID_ERR_NO_DEVICE);
    ADBHID_CHECK(third == nullptr);
    ADBHID_CHECK(adbhid_device_commit(s.device, timeouts()) != ADBHID_CLOSE_PENDING);
    const adbhid_result closed = adbhid_node_close(second, timeouts());
    ADBHID_CHECK(closed == ADBHID_OK || closed == ADBHID_ERR_NO_DEVICE);
    const adbhid_result device = adbhid_device_close(s.device, kControlTimeoutMs, kDrainTimeoutMs);
    ADBHID_CHECK(device == ADBHID_OK || device == ADBHID_ERR_NO_DEVICE);
    s.device = nullptr;
    s.node = nullptr;
    ADBHID_CHECK(s.close() == ADBHID_OK);
    adbhid_spec_release(spec);
}

// A Node staged before the phone left says it is gone, not that a commit would help.
void test_staged_node_on_a_lost_phone() {
    sim::Session s;
    ADBHID_CHECK(s.open(nullptr));
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(adbhid_device_batch_begin(s.device) == ADBHID_OK);
    adbhid_node* node = open_node(s.device, spec);
    adbhid_spec_release(spec);
    ADBHID_CHECK(lose_phone(s));
    ADBHID_CHECK(adbhid_node_submit(node, kSendTimeoutMs) == ADBHID_ERR_NO_DEVICE &&
                 field_is("node.registration"));
    ADBHID_CHECK(adbhid_device_batch_end(s.device, timeouts()) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_close(node, timeouts()) == ADBHID_OK);
    ADBHID_CHECK(s.close() != ADBHID_CLOSE_PENDING);
}

// The agent ends after the second report: the next ones fail and say so.
void test_agent_dies_between_reports() {
    sim::Session s;
    fake::PhoneConfig config;
    config.die_after_inputs = 2U;
    s.server.configure(s.phone, config);
    adbhid_spec* spec = sim::make_mouse_spec();
    ADBHID_CHECK(s.open(spec));
    adbhid_spec_release(spec);
    adbhid_result result = ADBHID_OK;
    for (int i = 0; i < 2000 && result == ADBHID_OK; ++i) {
        result = adbhid_mouse_move(s.node, 1, 1);
        if (result == ADBHID_OK)
            result = adbhid_node_submit_blocking(s.node, kSendTimeoutMs);
        static_cast<void>(adbhid_context_poll(s.context, 1U));
    }
    ADBHID_CHECK(result == ADBHID_ERR_NO_DEVICE || result == ADBHID_ERR_IO);
    ADBHID_CHECK(s.close() != ADBHID_CLOSE_PENDING);
}

// A Node closed inside a batch is gone at once; the phone hears of it when the batch ends.
void test_batches() {
    sim::Session s;
    ADBHID_CHECK(s.open(nullptr));
    adbhid_spec* keyboard = sim::make_keyboard_spec(false);
    ADBHID_CHECK(adbhid_device_batch_begin(s.device) == ADBHID_OK);
    adbhid_node* staged = open_node(s.device, keyboard);
    ADBHID_CHECK(adbhid_node_submit(staged, kSendTimeoutMs) == ADBHID_ERR_BUSY &&
                 field_is("node.registration"));
    // Closing a staged Node leaves nothing to send.
    ADBHID_CHECK(adbhid_node_close(staged, timeouts()) == ADBHID_OK);
    ADBHID_CHECK(adbhid_device_batch_end(s.device, timeouts()) == ADBHID_OK);
    ADBHID_CHECK(s.server.created().empty() && s.server.destroyed().empty());

    adbhid_node* live = open_node(s.device, keyboard);
    ADBHID_CHECK(adbhid_device_batch_begin(s.device) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_close(live, timeouts()) == ADBHID_OK);
    ADBHID_CHECK(s.server.destroyed().empty());
    // commit ends the batch too.
    ADBHID_CHECK(adbhid_device_commit(s.device, timeouts()) == ADBHID_OK);
    ADBHID_CHECK(s.server.destroyed().size() == 1U);
    ADBHID_CHECK(adbhid_device_batch_end(s.device, timeouts()) == ADBHID_ERR_BUSY);

    // A Device closed with a batch open drops what was staged.
    ADBHID_CHECK(adbhid_device_batch_begin(s.device) == ADBHID_OK);
    static_cast<void>(open_node(s.device, keyboard));
    ADBHID_CHECK(adbhid_device_close(s.device, kControlTimeoutMs, kDrainTimeoutMs) == ADBHID_OK);
    s.device = nullptr;
    adbhid_spec_release(keyboard);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

// A CREATE the phone refuses inside a batch is reported by batch_end; the Node stays staged and
// can be closed.
void test_batch_create_refused() {
    sim::Session s;
    fake::PhoneConfig config;
    config.create_errno = 22U;
    s.server.configure(s.phone, config);
    ADBHID_CHECK(s.open(nullptr));
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(adbhid_device_batch_begin(s.device) == ADBHID_OK);
    adbhid_node* node = open_node(s.device, spec);
    ADBHID_CHECK(adbhid_device_batch_end(s.device, timeouts()) == ADBHID_ERR_STALL);
    ADBHID_CHECK(adbhid_keyboard_key(node, 0x04U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_submit_blocking(node, kSendTimeoutMs) == ADBHID_ERR_BUSY);
    ADBHID_CHECK(adbhid_device_commit(s.device, timeouts()) == ADBHID_ERR_STALL);
    ADBHID_CHECK(adbhid_node_close(node, timeouts()) == ADBHID_OK);
    ADBHID_CHECK(adbhid_device_commit(s.device, timeouts()) == ADBHID_OK);
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

// Input goes first; the battery level follows in a report of its own, once.
void test_battery() {
    sim::Session s;
    adbhid_mouse_options options;
    adbhid_mouse_options_init(&options);
    options.report_id = adbhid_report_id_option{1U, 1U, {}};
    options.enable_battery = 1U;
    options.battery.report_id = adbhid_report_id_option{1U, 2U, {}};
    options.battery.strength = adbhid_integer_field_make(0, 100, 8U);
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_mouse(&options, &spec) == ADBHID_OK);
    ADBHID_CHECK(s.open(spec));
    adbhid_spec_release(spec);
    ADBHID_CHECK(adbhid_battery_update(s.node, 101) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_battery_update(s.node, 55) == ADBHID_OK);
    ADBHID_CHECK(adbhid_mouse_move(s.node, 3, 4) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_submit_blocking(s.node, kSendTimeoutMs) == ADBHID_OK);
    ADBHID_CHECK(s.server.wait_inputs(2U, 2000U));
    std::vector<fake::Input> inputs = s.server.inputs();
    ADBHID_CHECK(inputs.size() == 2U && inputs[0].bytes.at(0U) == 1U &&
                 inputs[1].bytes == (std::vector<std::uint8_t>{2U, 55U}));
    // The level stays what it is: nothing more to send.
    ADBHID_CHECK(adbhid_node_submit_blocking(s.node, kSendTimeoutMs) == ADBHID_OK);
    // An unsent level is dropped by close, which sends only the neutral report.
    ADBHID_CHECK(adbhid_mouse_button(s.node, 1U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_submit_blocking(s.node, kSendTimeoutMs) == ADBHID_OK);
    ADBHID_CHECK(adbhid_battery_update(s.node, 54) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_close(s.node, timeouts()) == ADBHID_OK);
    s.node = nullptr;
    inputs = s.server.inputs();
    ADBHID_CHECK(inputs.size() == 4U && inputs.back().bytes.at(0U) == 1U);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

// Three contacts in a report of one: submit_blocking sends the whole frame, and the scan time
// grows from frame to frame.
void test_touch_frames() {
    sim::Session s;
    adbhid_touchscreen_options options;
    adbhid_touchscreen_options_init(&options);
    options.maximum_contacts = 3U;
    options.contacts_per_report = 1U;
    options.contact_count = adbhid_integer_field_make(0, 3, 2U);
    options.enable_multi_packet_frames = 1U;
    options.enable_scan_time = 1U;
    options.scan_time = adbhid_integer_field_make(0, 65535, 16U);
    options.scan_time_unit_100us = 1U;
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_touchscreen(&options, &spec) == ADBHID_OK);
    ADBHID_CHECK(s.open(spec));
    adbhid_spec_release(spec);
    for (std::uint32_t id = 1U; id <= 3U; ++id) {
        ADBHID_CHECK(adbhid_touchscreen_contact(s.node, id, 1U, 10, 10, nullptr) == ADBHID_OK);
    }
    ADBHID_CHECK(adbhid_node_submit(s.node, kSendTimeoutMs) == ADBHID_OK);
    // The frame has started: its contacts cannot change until it is out.
    ADBHID_CHECK(adbhid_touchscreen_contact(s.node, 1U, 1U, 20, 20, nullptr) == ADBHID_ERR_BUSY);
    ADBHID_CHECK(adbhid_node_submit_blocking(s.node, kSendTimeoutMs) == ADBHID_OK);
    ADBHID_CHECK(s.server.wait_inputs(3U, 2000U));
    std::this_thread::sleep_for(std::chrono::milliseconds(2));
    ADBHID_CHECK(adbhid_touchscreen_contact(s.node, 1U, 1U, 20, 20, nullptr) == ADBHID_OK);
    // Left half sent on purpose: close finishes the frame, then lifts everything.
    ADBHID_CHECK(adbhid_node_submit(s.node, kSendTimeoutMs) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_close(s.node, timeouts()) == ADBHID_OK);
    s.node = nullptr;
    const std::vector<fake::Input> inputs = s.server.inputs();
    ADBHID_CHECK(inputs.size() >= 9U);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

// A raw report goes out as given when its length and ID are in the table and its unused bits are
// zero.
void test_raw_reports() {
    static const std::uint8_t descriptor[] = {
        0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U, 0x85U, 0x01U, 0x05U, 0x07U, 0x19U, 0xE0U, 0x29U,
        0xE3U, 0x15U, 0x00U, 0x25U, 0x01U, 0x75U, 0x01U, 0x95U, 0x04U, 0x81U, 0x02U, 0xC0U};
    static const adbhid_raw_report report{{1U, 1U, {}}, 2U};
    adbhid_raw_options options;
    adbhid_raw_options_init(&options);
    options.descriptor = descriptor;
    options.descriptor_length = sizeof(descriptor);
    options.reports = &report;
    options.report_count = 1U;
    options.acknowledges_no_android_support = 1U;
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_raw(&options, &spec) == ADBHID_OK);
    sim::Session s;
    ADBHID_CHECK(s.open(spec));
    adbhid_spec_release(spec);
    const std::array<std::uint8_t, 3U> good{1U, 0x05U, 0U};
    ADBHID_CHECK(adbhid_node_submit(s.node, kSendTimeoutMs) == ADBHID_ERR_UNSUPPORTED);
    ADBHID_CHECK(adbhid_raw_submit(s.node, nullptr, 2U, kSendTimeoutMs) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_raw_submit(s.node, good.data(), 3U, kSendTimeoutMs) == ADBHID_ERR_PARAM &&
                 field_is("raw.report"));
    const std::array<std::uint8_t, 2U> wrong_id{2U, 0x05U};
    ADBHID_CHECK(adbhid_raw_submit(s.node, wrong_id.data(), 2U, kSendTimeoutMs) ==
                 ADBHID_ERR_PARAM);
    const std::array<std::uint8_t, 2U> padding{1U, 0x15U};
    ADBHID_CHECK(adbhid_raw_submit(s.node, padding.data(), 2U, kSendTimeoutMs) ==
                     ADBHID_ERR_PARAM &&
                 field_is("raw.report.trailing_padding"));
    ADBHID_CHECK(adbhid_raw_submit(s.node, good.data(), 2U, kSendTimeoutMs) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_submit_blocking(s.node, kSendTimeoutMs) == ADBHID_OK);
    ADBHID_CHECK(s.server.wait_inputs(1U, 2000U));
    ADBHID_CHECK(s.server.inputs().at(0U).bytes == (std::vector<std::uint8_t>{1U, 0x05U}));
    ADBHID_CHECK(lose_phone(s));
    ADBHID_CHECK(adbhid_raw_submit(s.node, good.data(), 2U, kSendTimeoutMs) ==
                 ADBHID_ERR_NO_DEVICE);
    ADBHID_CHECK(s.close() != ADBHID_CLOSE_PENDING);
}

} // namespace

void test_lifecycle() {
    for (const adbhid_event_mode mode :
         {static_cast<adbhid_event_mode>(ADBHID_EVENT_CALLER_POLL),
          static_cast<adbhid_event_mode>(ADBHID_EVENT_INTERNAL_THREAD)}) {
        test_destroy_with_everything_open(mode, false);
        test_destroy_with_everything_open(mode, true);
        test_close_after_the_phone_left(mode);
    }
    test_staged_node_on_a_lost_phone();
    test_agent_dies_between_reports();
    test_batches();
    test_batch_create_refused();
    test_battery();
    test_touch_frames();
    test_raw_reports();
}
