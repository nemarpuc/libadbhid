// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* The sim suites: the whole library through its public C ABI against the fake adb server. */
#include "sim/sim_support.hpp"

#include "adbhid_frames.h"

#include <atomic>
#include <cstring>
#include <vector>

using sim::Session;

namespace {

adbhid_node_placement placement_of(const std::uint32_t registration, const char* name,
                                   const std::uint32_t bus) {
    adbhid_node_placement placement{};
    placement.struct_size = sizeof(placement);
    placement.registration = registration;
    placement.identity.name = name;
    placement.identity.bus = bus;
    return placement;
}

void test_discover() {
    Session s;
    fake::PhoneConfig second;
    second.serial = "locked-phone";
    second.state = "unauthorized";
    s.server.add_phone(second);
    ADBHID_CHECK(s.open_context());
    adbhid_discovery* discovery = nullptr;
    ADBHID_CHECK(adbhid_discover(s.context, sim::kConnectTimeoutMs, &discovery) == ADBHID_OK);
    ADBHID_CHECK(adbhid_discovery_count(discovery) == 2U);
    const adbhid_device_info* first = adbhid_discovery_get(discovery, 0U);
    ADBHID_CHECK(first != nullptr && std::strcmp(first->serial, "fake-serial") == 0);
    ADBHID_CHECK(std::strcmp(first->state, "device") == 0);
    ADBHID_CHECK(std::strcmp(first->model, "Fake_Phone") == 0);
    ADBHID_CHECK(std::strcmp(first->transport_id, "1") == 0);
    const adbhid_device_info* locked = adbhid_discovery_get(discovery, 1U);
    ADBHID_CHECK(locked != nullptr && std::strcmp(locked->state, "unauthorized") == 0);
    ADBHID_CHECK(adbhid_discovery_get(discovery, 2U) == nullptr);
    ADBHID_CHECK(sim::last_error_is(ADBHID_ERR_PARAM));
    adbhid_discovery_destroy(discovery);
    ADBHID_CHECK(adbhid_discover(s.context, 0U, &discovery) == ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

void test_server_unreachable() {
    std::uint16_t port = 0U;
    {
        fake::Server gone;
        ADBHID_CHECK(gone.start());
        port = gone.port();
    }
    const adbhid_context_options options = sim::context_options(port);
    adbhid_context* context = nullptr;
    ADBHID_CHECK(adbhid_context_create(&options, &context) == ADBHID_OK);
    adbhid_discovery* discovery = nullptr;
    ADBHID_CHECK(adbhid_discover(context, 5000U, &discovery) == ADBHID_ERR_NO_SERVER);
    ADBHID_CHECK(discovery == nullptr);
    ADBHID_CHECK(adbhid_context_destroy_blocking(context, 100U, 100U, 100U) == ADBHID_OK);
}

void test_context_options() {
    adbhid_context* context = nullptr;
    adbhid_context_options options = sim::context_options(5037U);
    options.server_host = nullptr;
    ADBHID_CHECK(adbhid_context_create(&options, &context) == ADBHID_ERR_UNSET_FIELD);
    options = sim::context_options(0U);
    ADBHID_CHECK(adbhid_context_create(&options, &context) == ADBHID_ERR_UNSET_FIELD);
    options = sim::context_options(5037U);
    options.reserved32 = 1U;
    ADBHID_CHECK(adbhid_context_create(&options, &context) == ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(context == nullptr);
}

void test_open_pushes_agent_once() {
    Session s;
    ADBHID_CHECK(s.open_context());
    ADBHID_CHECK(s.open_device() == ADBHID_OK);
    ADBHID_CHECK(s.server.pushes() == 1U);
    const std::vector<std::string> paths = s.server.pushed_paths();
    ADBHID_CHECK(paths.size() == 1U);
    ADBHID_CHECK(paths[0].rfind("/data/local/tmp/adbhid_agent-", 0U) == 0U);
    ADBHID_CHECK(s.server.pushed_mode(0U) == 0100755U);
    ADBHID_CHECK(s.server.pushed_file(0U).size() > 0U);
    ADBHID_CHECK(s.server.agent_starts() == 1U);
    ADBHID_CHECK(s.server.shell_commands().front() == "getprop ro.product.cpu.abilist");
    ADBHID_CHECK(adbhid_device_close(s.device, sim::kControlTimeoutMs, sim::kDrainTimeoutMs) ==
                 ADBHID_OK);
    ADBHID_CHECK(s.server.wait_agent_exit(1U, 2000U));
    // The same device again: the file is there, so it is not sent again.
    s.device = nullptr;
    ADBHID_CHECK(s.open_device() == ADBHID_OK);
    ADBHID_CHECK(s.server.pushes() == 1U);
    ADBHID_CHECK(s.server.agent_starts() == 2U);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

void test_open_failures() {
    Session s;
    ADBHID_CHECK(s.open_context());
    fake::PhoneConfig config;

    config.serial = "fake-serial";
    config.state = "unauthorized";
    s.server.configure(s.phone, config);
    ADBHID_CHECK(s.open_device() == ADBHID_ERR_UNAUTHORIZED);
    ADBHID_CHECK(s.device == nullptr);

    config.state = "device";
    config.abilist = "mips,mips64";
    s.server.configure(s.phone, config);
    ADBHID_CHECK(s.open_device() == ADBHID_ERR_UNSUPPORTED);

    config.abilist = "arm64-v8a";
    config.agent_version = 9U;
    s.server.configure(s.phone, config);
    ADBHID_CHECK(s.open_device() == ADBHID_ERR_AGENT_VERSION);

    config.agent_version = static_cast<std::uint8_t>(ADBHID_FRAME_VERSION);
    config.uhid_errno = 13U;
    s.server.configure(s.phone, config);
    ADBHID_CHECK(s.open_device() == ADBHID_ERR_NO_UHID);
    const adbhid_error_detail* detail = adbhid_last_error();
    ADBHID_CHECK(detail != nullptr && detail->transport_status == 13);

    config.uhid_errno = 0U;
    config.exec_fails = true;
    s.server.configure(s.phone, config);
    ADBHID_CHECK(s.open_device() == ADBHID_ERR_AGENT_EXEC);

    config.exec_fails = false;
    s.server.configure(s.phone, config);
    ADBHID_CHECK(s.open_device("no-such-phone") == ADBHID_ERR_NO_DEVICE);
    ADBHID_CHECK(s.open_device() == ADBHID_OK);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

void test_device_options() {
    Session s;
    ADBHID_CHECK(s.open_context());
    const adbhid_device_info info = sim::info_of("fake-serial");
    adbhid_device* device = nullptr;
    adbhid_device_options options = sim::device_options();
    options.agent_directory = nullptr;
    ADBHID_CHECK(adbhid_device_open(s.context, &info, &options, &device) == ADBHID_ERR_UNSET_FIELD);
    for (const char* bad : {"relative/dir", "/with space", "/trailing/", "/semi;colon", "/"}) {
        options = sim::device_options();
        options.agent_directory = bad;
        ADBHID_CHECK(adbhid_device_open(s.context, &info, &options, &device) == ADBHID_ERR_PARAM);
    }
    options = sim::device_options();
    options.connect_timeout_ms = 0U;
    ADBHID_CHECK(adbhid_device_open(s.context, &info, &options, &device) == ADBHID_ERR_UNSET_FIELD);
    options = sim::device_options();
    options.maximum_report_bytes = 4097U;
    ADBHID_CHECK(adbhid_device_open(s.context, &info, &options, &device) == ADBHID_ERR_OVERFLOW);
    options = sim::device_options();
    options.validate_reports = 2U;
    ADBHID_CHECK(adbhid_device_open(s.context, &info, &options, &device) == ADBHID_ERR_UNSET_FIELD);
    const adbhid_device_info nameless{};
    options = sim::device_options();
    ADBHID_CHECK(adbhid_device_open(s.context, &nameless, &options, &device) ==
                 ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(s.server.agent_starts() == 0U);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

void test_keyboard_reports() {
    Session s;
    adbhid_spec* spec = sim::make_keyboard_spec();
    adbhid_node_placement placement = placement_of(1U, "Built-in Keyboard", 0x18U);
    placement.identity.phys = "i2c-0";
    placement.identity.uniq = "unique-1";
    placement.identity.vendor = 0x1234U;
    placement.identity.product = 5U;
    placement.identity.version = 7U;
    placement.identity.country = 33U;
    ADBHID_CHECK(s.open_context());
    ADBHID_CHECK(s.open_device() == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_open(s.device, spec, &placement,
                                  commit_timeouts_of(sim::kControlTimeoutMs, sim::kDrainTimeoutMs),
                                  &s.node) == ADBHID_OK);
    const std::vector<fake::Created> created = s.server.created();
    ADBHID_CHECK(created.size() == 1U);
    if (created.size() == 1U) {
        ADBHID_CHECK(created[0].bus == 0x18U);
        ADBHID_CHECK(created[0].name == "Built-in Keyboard");
        ADBHID_CHECK(created[0].phys == "i2c-0");
        ADBHID_CHECK(created[0].uniq == "unique-1");
        ADBHID_CHECK(created[0].vendor == 0x1234U && created[0].product == 5U);
        ADBHID_CHECK(created[0].version == 7U && created[0].country == 33U);
    }
    ADBHID_CHECK(adbhid_keyboard_key(s.node, 0x04U, 1U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_submit(s.node, sim::kSendTimeoutMs) == ADBHID_OK);
    ADBHID_CHECK(s.server.wait_inputs(1U, 2000U));
    ADBHID_CHECK(adbhid_keyboard_key(s.node, 0x04U, 0U) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_submit(s.node, sim::kSendTimeoutMs) == ADBHID_OK);
    ADBHID_CHECK(s.server.wait_inputs(2U, 2000U));
    const std::vector<fake::Input> inputs = s.server.inputs();
    ADBHID_CHECK(inputs.size() == 2U);
    if (inputs.size() == 2U && !created.empty()) {
        ADBHID_CHECK(inputs[0].node == created[0].node && inputs[1].node == created[0].node);
        ADBHID_CHECK(inputs[0].bytes.size() == inputs[1].bytes.size());
        bool pressed = false;
        for (const std::uint8_t byte : inputs[0].bytes)
            pressed = pressed || byte != 0U;
        ADBHID_CHECK(pressed);
        for (const std::uint8_t byte : inputs[1].bytes)
            ADBHID_CHECK(byte == 0U);
    }
    ADBHID_CHECK(s.close() == ADBHID_OK);
    ADBHID_CHECK(s.server.destroyed().size() == 1U);
    ADBHID_CHECK(s.server.wait_agent_exit(1U, 2000U));
    adbhid_spec_release(spec);
}

void test_identity_validation() {
    Session s;
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(s.open(nullptr));
    const adbhid_commit_timeouts* timeouts = commit_timeouts_of(sim::kControlTimeoutMs, 100U);
    adbhid_node* node = nullptr;
    adbhid_node_placement placement = placement_of(1U, "ok", 3U);
    placement.identity.name = nullptr;
    ADBHID_CHECK(adbhid_node_open(s.device, spec, &placement, timeouts, &node) ==
                 ADBHID_ERR_UNSET_FIELD);
    placement = placement_of(1U, "", 3U);
    ADBHID_CHECK(adbhid_node_open(s.device, spec, &placement, timeouts, &node) ==
                 ADBHID_ERR_UNSET_FIELD);
    placement = placement_of(1U, "ok", 0U);
    ADBHID_CHECK(adbhid_node_open(s.device, spec, &placement, timeouts, &node) ==
                 ADBHID_ERR_UNSET_FIELD);
    placement = placement_of(1U, "ok", 65536U);
    ADBHID_CHECK(adbhid_node_open(s.device, spec, &placement, timeouts, &node) ==
                 ADBHID_ERR_OVERFLOW);
    const std::string long_name(128U, 'n');
    placement = placement_of(1U, long_name.c_str(), 3U);
    ADBHID_CHECK(adbhid_node_open(s.device, spec, &placement, timeouts, &node) ==
                 ADBHID_ERR_OVERFLOW);
    placement = placement_of(0U, "ok", 3U);
    ADBHID_CHECK(adbhid_node_open(s.device, spec, &placement, timeouts, &node) ==
                 ADBHID_ERR_UNSET_FIELD);
    placement = placement_of(1U, "ok", 3U);
    placement.reserved = 1U;
    ADBHID_CHECK(adbhid_node_open(s.device, spec, &placement, timeouts, &node) ==
                 ADBHID_ERR_UNSET_FIELD);
    placement = placement_of(1U, "ok", 3U);
    placement.rule_count = 1U;
    ADBHID_CHECK(adbhid_node_open(s.device, spec, &placement, timeouts, &node) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(s.server.created().empty());
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

adbhid_control_rule answer_rule(const std::uint32_t report_id, const std::uint8_t* bytes,
                                const std::uint32_t length) {
    adbhid_control_rule rule{};
    rule.direction = ADBHID_CONTROL_GET_REPORT;
    rule.match_report_type = 1U;
    rule.report_type = ADBHID_REPORT_TYPE_FEATURE;
    rule.match_report_id = 1U;
    rule.report_id = report_id;
    rule.action = ADBHID_CONTROL_ANSWER;
    rule.data = bytes;
    rule.length = length;
    return rule;
}

adbhid_control_rule ask_rule(const adbhid_control_direction direction) {
    adbhid_control_rule rule{};
    rule.direction = direction;
    rule.action = ADBHID_CONTROL_ASK;
    rule.timeout_ms = 1000U;
    rule.when_late = ADBHID_CONTROL_ACTION_STALL;
    return rule;
}

void test_rules_reach_agent_first() {
    Session s;
    adbhid_spec* spec = sim::make_keyboard_spec();
    const std::uint8_t answer[3] = {0x05U, 0xAAU, 0xBBU};
    adbhid_control_rule rules[3] = {
        answer_rule(5U, answer, 3U), ask_rule(ADBHID_CONTROL_SET_REPORT), {}};
    rules[2].direction = ADBHID_CONTROL_SET_REPORT;
    rules[2].action = ADBHID_CONTROL_ACCEPT;
    adbhid_node_placement placement = placement_of(1U, "with rules", 3U);
    placement.rule_count = 3U;
    placement.rules = rules;
    ADBHID_CHECK(s.open(nullptr));
    const adbhid_result opened = adbhid_node_open(
        s.device, spec, &placement, commit_timeouts_of(sim::kControlTimeoutMs, 100U), &s.node);
    ADBHID_CHECK(opened == ADBHID_OK);
    const std::vector<fake::Rule> seen = s.server.rules();
    ADBHID_CHECK(seen.size() == 3U);
    if (seen.size() == 3U) {
        ADBHID_CHECK(seen[0].index == 0U && seen[0].direction == ADBHID_FRAME_DIR_GET);
        ADBHID_CHECK(seen[0].report_type == ADBHID_REPORT_TYPE_FEATURE &&
                     seen[0].match_report_id == 1U && seen[0].report_id == 5U);
        ADBHID_CHECK(seen[0].action == ADBHID_FRAME_RULE_ANSWER &&
                     seen[0].bytes == std::vector<std::uint8_t>(answer, answer + 3));
        // A rule that names no report type matches every type.
        ADBHID_CHECK(seen[1].index == 1U && seen[1].report_type == ADBHID_RULE_ANY_TYPE &&
                     seen[1].match_report_id == 0U && seen[1].action == ADBHID_FRAME_RULE_ASK &&
                     seen[1].timeout_ms == 1000U && seen[1].when_late == ADBHID_FRAME_LATE_STALL);
        ADBHID_CHECK(seen[2].index == 2U && seen[2].action == ADBHID_FRAME_RULE_ACCEPT);
    }
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

void test_rule_validation() {
    Session s;
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(s.open(nullptr));
    const adbhid_commit_timeouts* timeouts = commit_timeouts_of(sim::kControlTimeoutMs, 100U);
    const std::uint8_t bytes[2] = {1U, 2U};
    adbhid_control_rule rule{};
    auto outcome = [&](const adbhid_control_rule& candidate) {
        adbhid_node_placement placement = placement_of(1U, "rules", 3U);
        placement.rule_count = 1U;
        placement.rules = &candidate;
        adbhid_node* node = nullptr;
        return adbhid_node_open(s.device, spec, &placement, timeouts, &node);
    };
    ADBHID_CHECK(outcome(rule) == ADBHID_ERR_UNSET_FIELD); // no direction, no action
    rule = answer_rule(1U, bytes, 2U);
    rule.direction = ADBHID_CONTROL_SET_REPORT;
    ADBHID_CHECK(outcome(rule) == ADBHID_ERR_PARAM); // ANSWER answers a GET_REPORT only
    rule = ask_rule(ADBHID_CONTROL_GET_REPORT);
    rule.action = ADBHID_CONTROL_ACCEPT;
    ADBHID_CHECK(outcome(rule) == ADBHID_ERR_PARAM); // ACCEPT takes a SET_REPORT only
    rule = ask_rule(ADBHID_CONTROL_GET_REPORT);
    rule.timeout_ms = 0U;
    ADBHID_CHECK(outcome(rule) == ADBHID_ERR_UNSET_FIELD); // ASK has no default timeout
    rule = ask_rule(ADBHID_CONTROL_GET_REPORT);
    rule.when_late = 0;
    ADBHID_CHECK(outcome(rule) == ADBHID_ERR_UNSET_FIELD); // nor a default for lateness
    rule = ask_rule(ADBHID_CONTROL_GET_REPORT);
    rule.timeout_ms = ADBHID_CONTROL_MAX_TIMEOUT_MS + 1U;
    ADBHID_CHECK(outcome(rule) == ADBHID_ERR_PARAM); // the kernel gives up at 5 seconds
    rule = ask_rule(ADBHID_CONTROL_GET_REPORT);
    rule.report_id = 3U; // a value with no match flag
    ADBHID_CHECK(outcome(rule) == ADBHID_ERR_PARAM);
    rule = ask_rule(ADBHID_CONTROL_GET_REPORT);
    rule.data = bytes;
    rule.length = 2U; // data belongs to ANSWER only
    ADBHID_CHECK(outcome(rule) == ADBHID_ERR_PARAM);
    rule = answer_rule(256U, bytes, 2U);
    ADBHID_CHECK(outcome(rule) == ADBHID_ERR_PARAM);
    rule = answer_rule(1U, bytes, 4097U);
    ADBHID_CHECK(outcome(rule) == ADBHID_ERR_OVERFLOW);
    rule = answer_rule(1U, bytes, 2U);
    rule.report_type = -1;
    ADBHID_CHECK(outcome(rule) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(s.server.rules().empty()); // nothing was sent
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

void test_shared_registration() {
    Session s;
    adbhid_spec* keyboard = sim::make_keyboard_spec(true);
    adbhid_spec* mouse = sim::make_mouse_spec(2U);
    ADBHID_CHECK(s.open(nullptr));
    adbhid_node_placement placement = placement_of(7U, "combo", 3U);
    ADBHID_CHECK(adbhid_device_batch_begin(s.device) == ADBHID_OK);
    adbhid_node* first = nullptr;
    adbhid_node* second = nullptr;
    const adbhid_commit_timeouts* timeouts =
        commit_timeouts_of(sim::kControlTimeoutMs, sim::kDrainTimeoutMs);
    ADBHID_CHECK(adbhid_node_open(s.device, keyboard, &placement, timeouts, &first) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_open(s.device, mouse, &placement, timeouts, &second) == ADBHID_OK);
    ADBHID_CHECK(s.server.created().empty()); // staged: nothing sent inside a batch
    ADBHID_CHECK(adbhid_keyboard_key(first, 0x04U, 1U) == ADBHID_ERR_BUSY ||
                 adbhid_keyboard_key(first, 0x04U, 1U) == ADBHID_OK);
    // A staged Node has nowhere to send to: that is said at once, not after the timeout.
    const auto before = std::chrono::steady_clock::now();
    ADBHID_CHECK(adbhid_node_submit_blocking(first, 5000U) == ADBHID_ERR_BUSY);
    ADBHID_CHECK(std::chrono::steady_clock::now() - before < std::chrono::seconds(2));
    ADBHID_CHECK(adbhid_device_batch_end(s.device, timeouts) == ADBHID_OK);
    ADBHID_CHECK(s.server.created().size() == 1U);
    // A different identity in the same registration is refused.
    adbhid_node_placement other = placement_of(7U, "another name", 3U);
    adbhid_node* third = nullptr;
    adbhid_spec* extra = sim::make_mouse_spec(3U);
    ADBHID_CHECK(adbhid_node_open(s.device, extra, &other, timeouts, &third) == ADBHID_ERR_PARAM);
    adbhid_spec_release(extra);
    adbhid_spec_release(keyboard);
    adbhid_spec_release(mouse);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

void test_node_close_destroys_device() {
    Session s;
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(s.open(spec));
    ADBHID_CHECK(adbhid_node_close(s.node, commit_timeouts_of(sim::kControlTimeoutMs, 500U)) ==
                 ADBHID_OK);
    s.node = nullptr;
    ADBHID_CHECK(s.server.destroyed().size() == 1U);
    ADBHID_CHECK(s.server.agent_running());
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
    ADBHID_CHECK(s.server.wait_agent_exit(1U, 2000U));
}

void test_output_events() {
    Session s;
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(s.open(spec));
    const std::vector<fake::Created> created = s.server.created();
    ADBHID_CHECK(created.size() == 1U);
    if (created.empty()) {
        adbhid_spec_release(spec);
        return;
    }
    const std::uint8_t node = created[0].node;
    adbhid_event event{};
    event.struct_size = sizeof(event);
    std::uint8_t buffer[8] = {};
    ADBHID_CHECK(adbhid_node_poll_event(s.node, &event, buffer, sizeof(buffer)) ==
                 ADBHID_ERR_TIMEOUT);
    ADBHID_CHECK(s.server.push_output(node, ADBHID_FRAME_OUT_REPORT, 2U, 0U, {0x02U}));
    ADBHID_CHECK(s.pump_until([&] {
        return adbhid_node_poll_event(s.node, &event, buffer, sizeof(buffer)) == ADBHID_OK;
    }));
    ADBHID_CHECK(event.kind == ADBHID_EVENT_OUTPUT_REPORT && event.length == 1U &&
                 buffer[0] == 0x02U);
    ADBHID_CHECK(event.report_type == 2U);
    ADBHID_CHECK(s.server.push_output(node, ADBHID_FRAME_OUT_OPEN, 0U, 0U, {}));
    ADBHID_CHECK(s.pump_until([&] {
        return adbhid_node_poll_event(s.node, &event, buffer, sizeof(buffer)) == ADBHID_OK;
    }));
    ADBHID_CHECK(event.kind == ADBHID_EVENT_OPEN && event.length == 0U);
    // A buffer that is too small leaves the event queued and says how big it must be.
    ADBHID_CHECK(
        s.server.push_output(node, ADBHID_FRAME_OUT_REPORT, 2U, 0U, {1U, 2U, 3U, 4U, 5U, 6U}));
    adbhid_result got = ADBHID_ERR_TIMEOUT;
    ADBHID_CHECK(s.pump_until([&] {
        got = adbhid_node_poll_event(s.node, &event, buffer, 2U);
        return got != ADBHID_ERR_TIMEOUT;
    }));
    ADBHID_CHECK(got == ADBHID_ERR_OVERFLOW && event.length == 6U);
    ADBHID_CHECK(adbhid_node_poll_event(s.node, &event, buffer, sizeof(buffer)) == ADBHID_OK);
    ADBHID_CHECK(event.length == 6U && buffer[5] == 6U);
    ADBHID_CHECK(adbhid_node_poll_event(nullptr, &event, buffer, sizeof(buffer)) ==
                 ADBHID_ERR_PARAM);
    adbhid_event unsized{};
    ADBHID_CHECK(adbhid_node_poll_event(s.node, &unsized, buffer, sizeof(buffer)) ==
                 ADBHID_ERR_PARAM);
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

void test_output_queue_drops_oldest() {
    Session s;
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(s.open(spec));
    const std::uint8_t node = s.server.created().at(0U).node;
    for (std::uint8_t i = 0U; i < 70U; ++i) {
        ADBHID_CHECK(s.server.push_output(node, ADBHID_FRAME_OUT_REPORT, 2U, 0U, {i}));
    }
    adbhid_event event{};
    event.struct_size = sizeof(event);
    std::uint8_t buffer[4] = {};
    adbhid_result got = ADBHID_ERR_TIMEOUT;
    ADBHID_CHECK(s.pump_until([&] {
        got = adbhid_node_poll_event(s.node, &event, buffer, sizeof(buffer));
        return got != ADBHID_ERR_TIMEOUT;
    }));
    // Either the drop is reported first, or the events arrived in time and none were lost yet.
    if (got == ADBHID_ERR_OVERFLOW) {
        ADBHID_CHECK(event.length == 0U);
        ADBHID_CHECK(adbhid_node_poll_event(s.node, &event, buffer, sizeof(buffer)) == ADBHID_OK);
    }
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

void test_create_refused() {
    Session s;
    fake::PhoneConfig config;
    config.create_errno = 22U; // EINVAL
    s.server.configure(s.phone, config);
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(s.open_context());
    ADBHID_CHECK(s.open_device() == ADBHID_OK);
    adbhid_node* node = nullptr;
    const adbhid_result result =
        adbhid_node_open(s.device, spec, separate_placement(),
                         commit_timeouts_of(sim::kControlTimeoutMs, 100U), &node);
    ADBHID_CHECK(result == ADBHID_ERR_STALL);
    ADBHID_CHECK(node == nullptr);
    const adbhid_error_detail* detail = adbhid_last_error();
    ADBHID_CHECK(detail != nullptr && detail->transport_status == 22);
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

void test_phone_disappears() {
    Session s;
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(s.open(spec));
    s.server.drop_agent();
    adbhid_result last = ADBHID_OK;
    ADBHID_CHECK(s.pump_until([&] {
        static_cast<void>(adbhid_keyboard_key(s.node, 0x04U, 1U));
        last = adbhid_node_submit(s.node, sim::kSendTimeoutMs);
        static_cast<void>(adbhid_keyboard_key(s.node, 0x04U, 0U));
        return last == ADBHID_ERR_NO_DEVICE;
    }));
    ADBHID_CHECK(adbhid_device_latched_error(s.device) == ADBHID_ERR_NO_DEVICE);
    // The closed connection stays readable; poll must wait its time out instead of returning at
    // once.
    int polls = 0;
    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(200);
    while (std::chrono::steady_clock::now() < until) {
        static_cast<void>(adbhid_context_poll(s.context, 50U));
        ++polls;
    }
    ADBHID_CHECK(polls < 20);
    // Closing what is gone still works.
    ADBHID_CHECK(s.close() == ADBHID_OK);
    adbhid_spec_release(spec);
}

void test_garbage_from_agent() {
    Session s;
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(s.open(spec));
    // A shell stdout packet holding a frame with a length of zero: the stream is lost.
    ADBHID_CHECK(s.server.push_raw_stdout({0U, 0U}));
    ADBHID_CHECK(s.pump_until([&] { return adbhid_device_latched_error(s.device) != ADBHID_OK; }));
    // The cause was read by the wait above; the Device stays lost.
    ADBHID_CHECK(adbhid_device_latched_error(s.device) == ADBHID_ERR_NO_DEVICE);
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

void test_internal_thread_mode() {
    Session s;
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(s.open(spec, ADBHID_EVENT_INTERNAL_THREAD));
    const std::uint8_t node = s.server.created().at(0U).node;
    for (int i = 0; i < 20; ++i) {
        ADBHID_CHECK(adbhid_keyboard_key(s.node, 0x04U, 1U) == ADBHID_OK);
        ADBHID_CHECK(adbhid_node_submit_blocking(s.node, sim::kSendTimeoutMs) == ADBHID_OK);
        ADBHID_CHECK(adbhid_keyboard_key(s.node, 0x04U, 0U) == ADBHID_OK);
        ADBHID_CHECK(adbhid_node_submit_blocking(s.node, sim::kSendTimeoutMs) == ADBHID_OK);
    }
    ADBHID_CHECK(s.server.wait_inputs(40U, 3000U));
    ADBHID_CHECK(s.server.push_output(node, ADBHID_FRAME_OUT_REPORT, 2U, 0U, {0x01U}));
    adbhid_event event{};
    event.struct_size = sizeof(event);
    std::uint8_t buffer[4] = {};
    bool got = false;
    for (int i = 0; i < 400 && !got; ++i) {
        got = adbhid_node_poll_event(s.node, &event, buffer, sizeof(buffer)) == ADBHID_OK;
        if (!got)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }
    ADBHID_CHECK(got && event.length == 1U);
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

// A raw keyboard with Report ID 1: Input (modifier bits), Output (LEDs) and a vendor Feature.
adbhid_spec* make_raw_keyboard_with_leds() {
    static const std::uint8_t descriptor[] = {
        0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U, 0x85U, 0x01U, 0x05U, 0x07U, 0x19U,
        0xE0U, 0x29U, 0xE7U, 0x15U, 0x00U, 0x25U, 0x01U, 0x75U, 0x01U, 0x95U, 0x08U,
        0x81U, 0x02U, 0x05U, 0x08U, 0x19U, 0x01U, 0x29U, 0x03U, 0x95U, 0x03U, 0x75U,
        0x01U, 0x91U, 0x02U, 0x95U, 0x01U, 0x75U, 0x05U, 0x91U, 0x01U, 0x06U, 0x00U,
        0xFFU, 0x09U, 0x01U, 0x75U, 0x08U, 0x95U, 0x02U, 0xB1U, 0x02U, 0xC0U};
    static const adbhid_raw_report report{{1U, 1U, {}}, 2U};
    adbhid_raw_options options;
    adbhid_raw_options_init(&options);
    options.descriptor = descriptor;
    options.descriptor_length = sizeof(descriptor);
    options.reports = &report;
    options.report_count = 1U;
    options.acknowledges_no_android_support = 1U;
    options.requires_output = 1U;
    options.requires_feature_response = 1U;
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_raw(&options, &spec) == ADBHID_OK);
    return spec;
}

void test_raw_output_and_rule_data() {
    Session s;
    adbhid_spec* spec = make_raw_keyboard_with_leds();
    const std::uint8_t initial[2] = {0x01U, 0x00U};
    const adbhid_control_rule rule = answer_rule(1U, initial, 2U);
    adbhid_node_placement placement = placement_of(1U, "raw leds", 3U);
    placement.rule_count = 1U;
    placement.rules = &rule;
    ADBHID_CHECK(s.open(nullptr));
    ADBHID_CHECK(adbhid_node_open(s.device, spec, &placement,
                                  commit_timeouts_of(sim::kControlTimeoutMs, 100U),
                                  &s.node) == ADBHID_OK);
    const std::uint8_t node = s.server.created().at(0U).node;
    adbhid_event event{};
    event.struct_size = sizeof(event);
    std::uint8_t buffer[8] = {};
    // The agent reports the first byte as the ID; the descriptor has IDs, so it is one.
    ADBHID_CHECK(s.server.push_output(node, ADBHID_FRAME_OUT_REPORT, ADBHID_REPORT_TYPE_OUTPUT, 1U,
                                      {0x01U, 0x05U}));
    ADBHID_CHECK(s.pump_until([&] {
        return adbhid_node_poll_event(s.node, &event, buffer, sizeof(buffer)) == ADBHID_OK;
    }));
    ADBHID_CHECK(event.kind == ADBHID_EVENT_OUTPUT_REPORT &&
                 event.report_type == ADBHID_REPORT_TYPE_OUTPUT);
    ADBHID_CHECK(event.report_id == 1U && event.length == 2U && buffer[1] == 0x05U);

    // An answer's bytes can be changed after the Node is open, more than once.
    const std::uint8_t first[3] = {0x01U, 0xAAU, 0xBBU};
    const std::uint8_t second[3] = {0x01U, 0xCCU, 0xDDU};
    ADBHID_CHECK(adbhid_node_set_rule_data(s.node, 0U, first, 3U, sim::kControlTimeoutMs) ==
                 ADBHID_OK);
    ADBHID_CHECK(adbhid_node_set_rule_data(s.node, 0U, second, 3U, sim::kControlTimeoutMs) ==
                 ADBHID_OK);
    ADBHID_CHECK(adbhid_node_set_rule_data(s.node, 0U, nullptr, 0U, sim::kControlTimeoutMs) ==
                 ADBHID_OK);
    const std::vector<fake::Rule> seen = s.server.rules();
    ADBHID_CHECK(seen.size() == 4U); // the Node's one rule at open, then three changes
    if (seen.size() == 4U) {
        ADBHID_CHECK(seen[1].node == node && seen[1].index == 0U &&
                     seen[1].bytes == std::vector<std::uint8_t>(first, first + 3));
        ADBHID_CHECK(seen[2].bytes == std::vector<std::uint8_t>(second, second + 3));
        ADBHID_CHECK(seen[3].index == 0U && seen[3].bytes.empty());
    }
    // Bad arguments are refused before anything is sent.
    ADBHID_CHECK(adbhid_node_set_rule_data(nullptr, 0U, first, 3U, sim::kControlTimeoutMs) ==
                 ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_set_rule_data(s.node, 1U, first, 3U, sim::kControlTimeoutMs) ==
                 ADBHID_ERR_PARAM); // the Node has one rule
    ADBHID_CHECK(adbhid_node_set_rule_data(s.node, 0U, nullptr, 3U, sim::kControlTimeoutMs) ==
                 ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_set_rule_data(s.node, 0U, first, 4097U, sim::kControlTimeoutMs) ==
                 ADBHID_ERR_OVERFLOW);
    ADBHID_CHECK(adbhid_node_set_rule_data(s.node, 0U, first, 3U, 0U) == ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(s.server.rules().size() == 4U);
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

// An ASK rule: the phone's request reaches the program with a control_token, and the reply goes
// back to the agent under the agent's own token.
void test_ask_token_and_reply() {
    Session s;
    adbhid_spec* spec = make_raw_keyboard_with_leds();
    adbhid_control_rule rules[2] = {ask_rule(ADBHID_CONTROL_GET_REPORT),
                                    ask_rule(ADBHID_CONTROL_SET_REPORT)};
    adbhid_node_placement placement = placement_of(7U, "ask", 3U);
    placement.rule_count = 2U;
    placement.rules = rules;
    ADBHID_CHECK(s.open(nullptr));
    ADBHID_CHECK(adbhid_node_open(s.device, spec, &placement,
                                  commit_timeouts_of(sim::kControlTimeoutMs, 100U),
                                  &s.node) == ADBHID_OK);
    const std::uint8_t node = s.server.created().at(0U).node;
    adbhid_event event{};
    event.struct_size = sizeof(event);
    std::uint8_t buffer[8] = {};
    const auto next = [&] {
        return s.pump_until([&] {
            return adbhid_node_poll_event(s.node, &event, buffer, sizeof(buffer)) == ADBHID_OK;
        });
    };
    // A held GET_REPORT of Feature report 1: no data, a token.
    ADBHID_CHECK(s.server.push_output(node, ADBHID_FRAME_OUT_GET_REPORT, ADBHID_REPORT_TYPE_FEATURE,
                                      1U, {}, 42U));
    ADBHID_CHECK(next());
    ADBHID_CHECK(event.kind == ADBHID_EVENT_GET_REPORT && event.registration == 7U &&
                 event.report_type == ADBHID_REPORT_TYPE_FEATURE && event.report_id == 1U &&
                 event.data == nullptr && event.length == 0U);
    ADBHID_CHECK((event.control_token & 0xFFU) == 42U && (event.control_token >> 8U) != 0U);
    const std::uint32_t number = event.control_token >> 8U;
    const auto reply = [&](const std::uint32_t token, const adbhid_control_action action,
                           const std::uint8_t* data, const std::size_t length) {
        return adbhid_device_control_reply(s.device, token, action, data, length,
                                           sim::kSendTimeoutMs);
    };
    const std::uint8_t report[3] = {0x01U, 0x11U, 0x22U};
    ADBHID_CHECK(reply(event.control_token, ADBHID_CONTROL_ACTION_ANSWER, report, 3U) == ADBHID_OK);
    // A held SET_REPORT: the data and a token; the program accepts, then refuses another.
    ADBHID_CHECK(s.server.push_output(node, ADBHID_FRAME_OUT_SET_REPORT, ADBHID_REPORT_TYPE_FEATURE,
                                      1U, {0x01U, 0x07U}, 43U));
    ADBHID_CHECK(next());
    ADBHID_CHECK(event.kind == ADBHID_EVENT_SET_REPORT && event.data == buffer &&
                 event.length == 2U && buffer[1] == 0x07U);
    ADBHID_CHECK(reply(event.control_token, ADBHID_CONTROL_ACTION_ANSWER, nullptr, 0U) ==
                 ADBHID_OK);
    ADBHID_CHECK(reply((number << 8U) | 44U, ADBHID_CONTROL_ACTION_STALL, nullptr, 0U) ==
                 ADBHID_OK);
    ADBHID_CHECK(reply((number << 8U) | 45U, ADBHID_CONTROL_ACTION_DROP, nullptr, 0U) == ADBHID_OK);
    // A uhid device that does not exist: the reply is dropped, and nothing is sent.
    ADBHID_CHECK(reply(((number + 1U) << 8U) | 1U, ADBHID_CONTROL_ACTION_STALL, nullptr, 0U) ==
                 ADBHID_OK);
    ADBHID_CHECK(s.server.wait_replies(4U, 2000U));
    const std::vector<fake::Reply> replies = s.server.replies();
    ADBHID_CHECK(replies.size() == 4U);
    if (replies.size() == 4U) {
        ADBHID_CHECK(replies[0].node == node && replies[0].token == 42U &&
                     replies[0].action == ADBHID_FRAME_REPLY_ANSWER &&
                     replies[0].bytes == std::vector<std::uint8_t>(report, report + 3));
        ADBHID_CHECK(replies[1].token == 43U && replies[1].bytes.empty());
        ADBHID_CHECK(replies[2].token == 44U && replies[2].action == ADBHID_FRAME_REPLY_STALL);
        ADBHID_CHECK(replies[3].token == 45U && replies[3].action == ADBHID_FRAME_REPLY_DROP);
    }
    // START and STOP reach the program too; START carries the kernel's device flags.
    ADBHID_CHECK(s.server.push_output(node, ADBHID_FRAME_OUT_START, 3U, 0U, {}));
    ADBHID_CHECK(next());
    ADBHID_CHECK(event.kind == ADBHID_EVENT_START && event.value == 3U && event.report_type == 0 &&
                 event.control_token == 0U);
    ADBHID_CHECK(s.server.push_output(node, ADBHID_FRAME_OUT_STOP, 0U, 0U, {}));
    ADBHID_CHECK(next());
    ADBHID_CHECK(event.kind == ADBHID_EVENT_STOP);
    // Bad arguments are refused before anything is sent.
    const std::uint32_t good = (number << 8U) | 1U;
    ADBHID_CHECK(reply(0U, ADBHID_CONTROL_ACTION_STALL, nullptr, 0U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(reply(1U, ADBHID_CONTROL_ACTION_STALL, nullptr, 0U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(reply(number << 8U, ADBHID_CONTROL_ACTION_STALL, nullptr, 0U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(reply(0x01000001U, ADBHID_CONTROL_ACTION_STALL, nullptr, 0U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(reply(good, 1, nullptr, 0U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(reply(good, ADBHID_CONTROL_ACTION_STALL, report, 3U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(reply(good, ADBHID_CONTROL_ACTION_ANSWER, report, 4097U) == ADBHID_ERR_OVERFLOW);
    ADBHID_CHECK(adbhid_device_control_reply(s.device, good, ADBHID_CONTROL_ACTION_STALL, nullptr,
                                             0U, 0U) == ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(adbhid_device_control_reply(nullptr, good, ADBHID_CONTROL_ACTION_STALL, nullptr,
                                             0U, sim::kSendTimeoutMs) == ADBHID_ERR_PARAM);
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

// What an event sink saw; it answers every held request from the thread that calls it.
struct SinkRecord {
    std::atomic<adbhid_device*> device{nullptr};
    std::atomic<std::uint32_t> events{0U};
    std::atomic<std::uint32_t> replied{0U};
    std::atomic<std::uint32_t> wrong{0U};
};

void ADBHID_CALL record_event(void* user, const adbhid_event* event) {
    auto* record = static_cast<SinkRecord*>(user);
    if (event->struct_size != sizeof(*event) || event->registration != 1U ||
        (event->kind == ADBHID_EVENT_SET_REPORT &&
         (event->length != 2U || event->data == nullptr || event->data[1] != 0x07U))) {
        ++record->wrong;
    }
    if (event->control_token != 0U) {
        const std::uint8_t report[2] = {0x01U, 0x2AU};
        const bool get = event->kind == ADBHID_EVENT_GET_REPORT;
        if (adbhid_device_control_reply(record->device.load(), event->control_token,
                                        ADBHID_CONTROL_ACTION_ANSWER, get ? report : nullptr,
                                        get ? 2U : 0U, sim::kSendTimeoutMs) == ADBHID_OK) {
            ++record->replied;
        }
    }
    ++record->events;
}

// With a sink the events are not queued; it replies while the caller's thread sends reports.
void test_event_sink(const adbhid_event_mode mode) {
    Session s;
    SinkRecord record;
    adbhid_spec* spec = make_raw_keyboard_with_leds();
    adbhid_control_rule rules[2] = {ask_rule(ADBHID_CONTROL_GET_REPORT),
                                    ask_rule(ADBHID_CONTROL_SET_REPORT)};
    adbhid_node_placement placement = placement_of(1U, "sink", 3U);
    placement.rule_count = 2U;
    placement.rules = rules;
    ADBHID_CHECK(s.open_context(mode));
    adbhid_device_options options = sim::device_options();
    options.event_sink = record_event;
    options.event_user = &record;
    const adbhid_device_info info = sim::info_of("fake-serial");
    ADBHID_CHECK(adbhid_device_open(s.context, &info, &options, &s.device) == ADBHID_OK);
    record.device = s.device;
    ADBHID_CHECK(adbhid_node_open(s.device, spec, &placement,
                                  commit_timeouts_of(sim::kControlTimeoutMs, 100U),
                                  &s.node) == ADBHID_OK);
    const std::uint8_t node = s.server.created().at(0U).node;
    adbhid_event event{};
    event.struct_size = sizeof(event);
    ADBHID_CHECK(adbhid_node_poll_event(s.node, &event, nullptr, 0U) == ADBHID_ERR_UNSUPPORTED);
    constexpr std::uint32_t kRounds = 20U;
    const std::uint8_t report[2] = {0x01U, 0x00U};
    for (std::uint32_t i = 0U; i < kRounds; ++i) {
        const auto token = static_cast<std::uint8_t>(i + 1U);
        const bool get = (i % 2U) == 0U;
        const auto kind = static_cast<std::uint8_t>(get ? ADBHID_FRAME_OUT_GET_REPORT
                                                        : ADBHID_FRAME_OUT_SET_REPORT);
        ADBHID_CHECK(s.server.push_output(
            node, kind, ADBHID_REPORT_TYPE_FEATURE, 1U,
            get ? std::vector<std::uint8_t>{} : std::vector<std::uint8_t>{0x01U, 0x07U}, token));
        ADBHID_CHECK(adbhid_raw_submit(s.node, report, 2U, sim::kSendTimeoutMs) == ADBHID_OK);
    }
    const auto done = [&] { return record.events.load() == kRounds; };
    if (mode == ADBHID_EVENT_CALLER_POLL) {
        ADBHID_CHECK(s.pump_until(done));
    } else {
        for (int i = 0; i < 400 && !done(); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        ADBHID_CHECK(done());
    }
    ADBHID_CHECK(record.replied.load() == kRounds && record.wrong.load() == 0U);
    ADBHID_CHECK(s.server.wait_replies(kRounds, 2000U));
    ADBHID_CHECK(s.server.wait_inputs(kRounds, 2000U));
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

void test_output_report_id_follows_the_descriptor() {
    Session s;
    adbhid_spec* spec = sim::make_keyboard_spec(); // no Report ID
    ADBHID_CHECK(s.open(spec));
    const std::uint8_t node = s.server.created().at(0U).node;
    adbhid_event event{};
    event.struct_size = sizeof(event);
    std::uint8_t buffer[4] = {};
    // With no Report IDs the first byte is data (here an LED mask of 2), not an ID.
    ADBHID_CHECK(s.server.push_output(node, ADBHID_FRAME_OUT_REPORT, ADBHID_REPORT_TYPE_OUTPUT, 2U,
                                      {0x02U}));
    ADBHID_CHECK(s.pump_until([&] {
        return adbhid_node_poll_event(s.node, &event, buffer, sizeof(buffer)) == ADBHID_OK;
    }));
    ADBHID_CHECK(event.report_id == 0U && event.length == 1U && buffer[0] == 0x02U);
    adbhid_spec_release(spec);
    ADBHID_CHECK(s.close() == ADBHID_OK);
}

} // namespace

void test_sim_adb() {
    test_discover();
    test_server_unreachable();
    test_context_options();
    test_open_pushes_agent_once();
    test_open_failures();
    test_device_options();
    test_keyboard_reports();
    test_identity_validation();
    test_rules_reach_agent_first();
    test_rule_validation();
    test_shared_registration();
    test_node_close_destroys_device();
    test_output_events();
    test_output_queue_drops_oldest();
    test_raw_output_and_rule_data();
    test_ask_token_and_reply();
    test_event_sink(ADBHID_EVENT_CALLER_POLL);
    test_event_sink(ADBHID_EVENT_INTERNAL_THREAD);
    test_output_report_id_follows_the_descriptor();
    test_create_refused();
    test_phone_disappears();
    test_garbage_from_agent();
    test_internal_thread_mode();
}
