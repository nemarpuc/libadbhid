// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Every public entry point refuses a null handle, a null output, a zero timeout, a malformed
 * option structure and a handle in the wrong state with the documented result, says which
 * argument in adbhid_last_error(), and changes nothing on the phone. Also the result names, the
 * version and the log sink. */
#include "sim/sim_support.hpp"

#include <array>
#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using sim::kControlTimeoutMs;
using sim::kDrainTimeoutMs;
using sim::kSendTimeoutMs;
using sim::last_error_is;

bool field_is(const char* field) {
    const adbhid_error_detail* detail = adbhid_last_error();
    return detail->field != nullptr && std::strcmp(detail->field, field) == 0;
}

const adbhid_commit_timeouts* timeouts() {
    return commit_timeouts_of(kControlTimeoutMs, kDrainTimeoutMs);
}

void test_result_names_and_version() {
    static constexpr std::array<adbhid_result, 18U> kResults{ADBHID_OK,
                                                             ADBHID_ERR_PARAM,
                                                             ADBHID_ERR_UNSET_FIELD,
                                                             ADBHID_ERR_UNSUPPORTED,
                                                             ADBHID_ERR_NO_SERVER,
                                                             ADBHID_ERR_UNAUTHORIZED,
                                                             ADBHID_ERR_NO_UHID,
                                                             ADBHID_ERR_AGENT_EXEC,
                                                             ADBHID_ERR_AGENT_VERSION,
                                                             ADBHID_ERR_PROTOCOL,
                                                             ADBHID_ERR_BUSY,
                                                             ADBHID_ERR_NO_DEVICE,
                                                             ADBHID_ERR_STALL,
                                                             ADBHID_ERR_TIMEOUT,
                                                             ADBHID_ERR_IO,
                                                             ADBHID_ERR_OVERFLOW,
                                                             ADBHID_CLOSE_PENDING,
                                                             ADBHID_ERR_INTERNAL};
    std::vector<std::string> names;
    for (const adbhid_result result : kResults) {
        const std::string name = adbhid_result_name(result);
        ADBHID_CHECK(name.rfind("ADBHID_", 0U) == 0U && name != "ADBHID_RESULT_UNKNOWN");
        for (const std::string& seen : names)
            ADBHID_CHECK(seen != name);
        names.push_back(name);
    }
    ADBHID_CHECK(std::strcmp(adbhid_result_name(1234), "ADBHID_RESULT_UNKNOWN") == 0 &&
                 last_error_is(ADBHID_ERR_PARAM) && field_is("result"));
    ADBHID_CHECK(adbhid_version() == ((ADBHID_VERSION_MAJOR << 24U) |
                                      (ADBHID_VERSION_MINOR << 16U) | ADBHID_VERSION_PATCH));
    ADBHID_CHECK(last_error_is(ADBHID_OK));
}

void test_context_arguments() {
    sim::Session s;
    adbhid_context_options options = sim::context_options(s.server.port());
    ADBHID_CHECK(adbhid_context_create(&options, nullptr) == ADBHID_ERR_PARAM &&
                 field_is("out_context"));
    adbhid_context* context = reinterpret_cast<adbhid_context*>(&options);
    ADBHID_CHECK(adbhid_context_create(nullptr, &context) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(context == nullptr);
    options.struct_size = 1U;
    ADBHID_CHECK(adbhid_context_create(&options, &context) == ADBHID_ERR_PARAM &&
                 field_is("context_options"));

    // Each invalid choice on its own.
    const auto refused = [](const adbhid_context_options& value, const adbhid_result expected) {
        adbhid_context* out = nullptr;
        return adbhid_context_create(&value, &out) == expected && out == nullptr &&
               last_error_is(expected);
    };
    using Edit = void (*)(adbhid_context_options*);
    static constexpr std::array<Edit, 11U> unset{
        [](adbhid_context_options* o) { o->reserved = 1U; },
        [](adbhid_context_options* o) { o->event_mode = 0; },
        [](adbhid_context_options* o) { o->event_mode = 3; },
        [](adbhid_context_options* o) { o->log_level = 0; },
        [](adbhid_context_options* o) { o->log_level = 5; },
        [](adbhid_context_options* o) { o->log_level = ADBHID_LOG_ERROR; },
        [](adbhid_context_options* o) { o->reserved16 = 1U; },
        [](adbhid_context_options* o) { o->reserved32 = 1U; },
        [](adbhid_context_options* o) { o->server_host = nullptr; },
        [](adbhid_context_options* o) { o->server_host = ""; },
        [](adbhid_context_options* o) { o->server_port = 0U; }};
    for (const Edit edit : unset) {
        options = sim::context_options(s.server.port());
        edit(&options);
        ADBHID_CHECK(refused(options, ADBHID_ERR_UNSET_FIELD));
    }
    const std::string long_host(256U, 'h');
    options = sim::context_options(s.server.port());
    options.server_host = long_host.c_str();
    ADBHID_CHECK(refused(options, ADBHID_ERR_OVERFLOW));

    ADBHID_CHECK(adbhid_context_poll(nullptr, 1U) == ADBHID_ERR_PARAM && field_is("context"));
    ADBHID_CHECK(adbhid_context_destroy(nullptr, 1U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_context_destroy_blocking(nullptr, 1U, 1U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(s.open_context());
    ADBHID_CHECK(adbhid_context_destroy(s.context, 0U, 1U) == ADBHID_ERR_UNSET_FIELD &&
                 field_is("control_timeout_ms"));
    ADBHID_CHECK(adbhid_context_destroy(s.context, 1U, 0U) == ADBHID_ERR_UNSET_FIELD &&
                 field_is("drain_timeout_ms"));
    ADBHID_CHECK(adbhid_context_destroy_blocking(s.context, 0U, 1U, 1U) == ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(adbhid_context_destroy_blocking(s.context, 1U, 0U, 1U) == ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(adbhid_context_destroy_blocking(s.context, 1U, 1U, 0U) == ADBHID_ERR_UNSET_FIELD &&
                 field_is("timeout_ms"));
    ADBHID_CHECK(s.close() == ADBHID_OK);
    // An internal-thread Context reads the connections itself.
    ADBHID_CHECK(s.open_context(ADBHID_EVENT_INTERNAL_THREAD));
    ADBHID_CHECK(adbhid_context_poll(s.context, 1U) == ADBHID_ERR_UNSUPPORTED &&
                 field_is("context.event_mode"));
    ADBHID_CHECK(adbhid_context_destroy(s.context, kControlTimeoutMs, kDrainTimeoutMs) ==
                 ADBHID_OK);
    s.context = nullptr;
}

void test_discovery_and_device_arguments() {
    sim::Session s;
    ADBHID_CHECK(s.open_context());
    adbhid_discovery* discovery = nullptr;
    ADBHID_CHECK(adbhid_discover(nullptr, 100U, &discovery) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_discover(s.context, 100U, nullptr) == ADBHID_ERR_PARAM &&
                 field_is("discover"));
    ADBHID_CHECK(adbhid_discover(s.context, 0U, &discovery) == ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(adbhid_discovery_count(nullptr) == 0U && field_is("discovery"));
    ADBHID_CHECK(adbhid_discovery_get(nullptr, 0U) == nullptr && field_is("discovery"));
    adbhid_discovery_destroy(nullptr);
    ADBHID_CHECK(last_error_is(ADBHID_ERR_PARAM));
    ADBHID_CHECK(adbhid_discover(s.context, 2000U, &discovery) == ADBHID_OK);
    ADBHID_CHECK(adbhid_discovery_get(discovery, 1U) == nullptr && field_is("discovery.index") &&
                 adbhid_last_error()->offset == 1U && adbhid_last_error()->length == 1U);
    adbhid_discovery_destroy(discovery);

    const adbhid_device_info info = sim::info_of("fake-serial");
    adbhid_device_options options = sim::device_options();
    adbhid_device* device = nullptr;
    ADBHID_CHECK(adbhid_device_open(nullptr, &info, &options, &device) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_device_open(s.context, nullptr, &options, &device) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_device_open(s.context, &info, &options, nullptr) == ADBHID_ERR_PARAM &&
                 field_is("device.open"));
    ADBHID_CHECK(adbhid_device_open(s.context, &info, nullptr, &device) == ADBHID_ERR_PARAM &&
                 field_is("device_options"));
    const adbhid_device_info unnamed = sim::info_of("");
    ADBHID_CHECK(adbhid_device_open(s.context, &unnamed, &options, &device) ==
                     ADBHID_ERR_UNSET_FIELD &&
                 field_is("device.serial"));
    for (const char* directory : {"relative", "/", "/data/local/tmp/", "/data/a b", "/data/$x"}) {
        options = sim::device_options();
        options.agent_directory = directory;
        ADBHID_CHECK(adbhid_device_open(s.context, &info, &options, &device) == ADBHID_ERR_PARAM &&
                     field_is("device_options.agent_directory"));
    }
    options = sim::device_options();
    options.maximum_report_bytes = 4097U;
    ADBHID_CHECK(adbhid_device_open(s.context, &info, &options, &device) == ADBHID_ERR_OVERFLOW);
    ADBHID_CHECK(device == nullptr && s.server.transport_requests() == 0U);

    ADBHID_CHECK(adbhid_device_close(nullptr, 1U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_device_batch_begin(nullptr) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_device_batch_end(nullptr, timeouts()) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_device_commit(nullptr, timeouts()) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_device_latched_error(nullptr) == ADBHID_ERR_PARAM &&
                 field_is("device.latched_error"));
    ADBHID_CHECK(s.open_device() == ADBHID_OK);
    ADBHID_CHECK(adbhid_device_close(s.device, 0U, 1U) == ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(adbhid_device_close(s.device, 1U, 0U) == ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(adbhid_device_batch_end(s.device, timeouts()) == ADBHID_ERR_BUSY &&
                 field_is("device.batch_end"));
    ADBHID_CHECK(adbhid_device_batch_begin(s.device) == ADBHID_OK);
    ADBHID_CHECK(adbhid_device_batch_begin(s.device) == ADBHID_ERR_BUSY);
    ADBHID_CHECK(adbhid_device_batch_end(s.device, nullptr) == ADBHID_ERR_PARAM &&
                 field_is("commit_timeouts"));
    ADBHID_CHECK(adbhid_device_commit(s.device, commit_timeouts_of(0U, 1U)) ==
                 ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(adbhid_device_commit(s.device, commit_timeouts_of(1U, 0U)) ==
                 ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(adbhid_device_batch_end(s.device, timeouts()) == ADBHID_OK);
    ADBHID_CHECK(adbhid_device_latched_error(s.device) == ADBHID_OK);
    ADBHID_CHECK(adbhid_device_close(s.device, kControlTimeoutMs, kDrainTimeoutMs) == ADBHID_OK);
    s.device = nullptr;
}

void test_spec_arguments() {
    adbhid_spec_retain(nullptr);
    ADBHID_CHECK(last_error_is(ADBHID_ERR_PARAM));
    const std::uint8_t* bytes = nullptr;
    std::size_t length = 0U;
    adbhid_capability_manifest manifest;
    adbhid_capability_manifest_init(&manifest);
    ADBHID_CHECK(adbhid_spec_descriptor(nullptr, &bytes, &length) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_spec_manifest(nullptr, &manifest) == ADBHID_ERR_PARAM);
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(adbhid_spec_descriptor(spec, nullptr, &length) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_spec_descriptor(spec, &bytes, nullptr) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_spec_manifest(spec, nullptr) == ADBHID_ERR_PARAM);
    manifest.struct_size = 1U;
    ADBHID_CHECK(adbhid_spec_manifest(spec, &manifest) == ADBHID_ERR_PARAM);
    adbhid_capability_manifest_init(&manifest);
    manifest.reserved = 1U;
    ADBHID_CHECK(adbhid_spec_manifest(spec, &manifest) == ADBHID_ERR_PARAM);
    adbhid_capability_manifest_init(&manifest);
    ADBHID_CHECK(adbhid_spec_manifest(spec, &manifest) == ADBHID_OK &&
                 manifest.profile_kind == ADBHID_PROFILE_KEYBOARD);
    ADBHID_CHECK(adbhid_spec_descriptor(spec, &bytes, &length) == ADBHID_OK && length != 0U);
    adbhid_spec_retain(spec);
    ADBHID_CHECK(last_error_is(ADBHID_OK));
    adbhid_spec_release(spec);
    adbhid_spec_release(spec);
}

void test_node_arguments() {
    sim::Session s;
    adbhid_spec* spec = sim::make_keyboard_spec();
    ADBHID_CHECK(s.open_context() && s.open_device() == ADBHID_OK);
    adbhid_node* node = nullptr;
    ADBHID_CHECK(adbhid_node_open(s.device, spec, separate_placement(), timeouts(), nullptr) ==
                     ADBHID_ERR_PARAM &&
                 field_is("out_node"));
    ADBHID_CHECK(adbhid_node_open(nullptr, spec, separate_placement(), timeouts(), &node) ==
                 ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_open(s.device, nullptr, separate_placement(), timeouts(), &node) ==
                 ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_open(s.device, spec, separate_placement(), nullptr, &node) ==
                 ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_open(s.device, spec, nullptr, timeouts(), &node) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(node == nullptr && s.server.created().empty());

    ADBHID_CHECK(adbhid_node_id(nullptr) == 0U && field_is("node"));
    adbhid_capability_manifest manifest;
    adbhid_capability_manifest_init(&manifest);
    ADBHID_CHECK(adbhid_node_manifest(nullptr, &manifest) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_close(nullptr, timeouts()) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_submit(nullptr, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_submit_blocking(nullptr, 1U) == ADBHID_ERR_PARAM);
    const std::array<std::uint8_t, 8U> report{};
    ADBHID_CHECK(adbhid_raw_submit(nullptr, report.data(), report.size(), 1U) == ADBHID_ERR_PARAM);

    ADBHID_CHECK(adbhid_node_open(s.device, spec, separate_placement(), timeouts(), &node) ==
                 ADBHID_OK);
    ADBHID_CHECK(adbhid_node_manifest(node, nullptr) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_manifest(node, &manifest) == ADBHID_OK);
    ADBHID_CHECK(adbhid_node_close(node, nullptr) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_submit(node, 0U) == ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(adbhid_node_submit_blocking(node, 0U) == ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(adbhid_raw_submit(node, report.data(), report.size(), 1U) == ADBHID_ERR_PARAM &&
                 field_is("raw.submit"));
    ADBHID_CHECK(adbhid_raw_submit(node, report.data(), report.size(), 0U) ==
                 ADBHID_ERR_UNSET_FIELD);

    adbhid_event event{};
    event.struct_size = sizeof(event);
    std::array<std::uint8_t, 8U> buffer{};
    ADBHID_CHECK(adbhid_node_poll_event(nullptr, &event, buffer.data(), buffer.size()) ==
                 ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_poll_event(node, nullptr, buffer.data(), buffer.size()) ==
                 ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_poll_event(node, &event, nullptr, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_poll_event(node, &event, nullptr, 0U) == ADBHID_ERR_TIMEOUT);
    // The Node has no rule to change.
    ADBHID_CHECK(adbhid_node_set_rule_data(nullptr, 0U, nullptr, 0U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_node_set_rule_data(node, 0U, nullptr, 0U, 1U) == ADBHID_ERR_PARAM &&
                 field_is("node.rule"));
    ADBHID_CHECK(adbhid_node_set_rule_data(node, 0U, nullptr, 0U, 0U) == ADBHID_ERR_UNSET_FIELD);

    const std::uint32_t token = (1U << 8U) | 1U;
    ADBHID_CHECK(adbhid_device_control_reply(nullptr, token, ADBHID_CONTROL_ACTION_STALL, nullptr,
                                             0U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_device_control_reply(s.device, token, ADBHID_CONTROL_ACTION_STALL, nullptr,
                                             0U, 0U) == ADBHID_ERR_UNSET_FIELD);
    for (const std::uint32_t bad : {0U, 1U, 1U << 8U, (0x10000U << 8U) | 1U}) {
        ADBHID_CHECK(adbhid_device_control_reply(s.device, bad, ADBHID_CONTROL_ACTION_STALL,
                                                 nullptr, 0U, 1U) == ADBHID_ERR_PARAM);
    }
    ADBHID_CHECK(adbhid_device_control_reply(s.device, token, 1, nullptr, 0U, 1U) ==
                 ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_device_control_reply(s.device, token, ADBHID_CONTROL_ACTION_ANSWER, nullptr,
                                             1U, 1U) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_device_control_reply(s.device, token, ADBHID_CONTROL_ACTION_DROP,
                                             report.data(), 1U, 1U) == ADBHID_ERR_PARAM);
    const std::vector<std::uint8_t> large(4097U);
    ADBHID_CHECK(adbhid_device_control_reply(s.device, token, ADBHID_CONTROL_ACTION_ANSWER,
                                             large.data(), large.size(),
                                             1U) == ADBHID_ERR_OVERFLOW);
    ADBHID_CHECK(s.server.replies().empty());
    ADBHID_CHECK(adbhid_node_close(node, timeouts()) == ADBHID_OK);

    // The Device's limits refuse a Spec before anything is sent.
    ADBHID_CHECK(adbhid_device_close(s.device, kControlTimeoutMs, kDrainTimeoutMs) == ADBHID_OK);
    s.device = nullptr;
    using Narrow = void (*)(adbhid_device_options*);
    static constexpr std::array<Narrow, 7U> narrow{
        [](adbhid_device_options* o) { o->maximum_report_bytes = 1U; },
        [](adbhid_device_options* o) { o->linux_hid.descriptor_bytes = 1U; },
        [](adbhid_device_options* o) { o->linux_hid.fields_per_report = 1U; },
        [](adbhid_device_options* o) { o->linux_hid.report_size_bits = 1U; },
        [](adbhid_device_options* o) { o->linux_hid.usages = 1U; },
        [](adbhid_device_options* o) { o->linux_hid.report_data_bits = 1U; },
        [](adbhid_device_options* o) { o->linux_hid.global_stack_depth = 1U; }};
    for (std::size_t i = 0U; i + 1U < narrow.size(); ++i) {
        adbhid_device_options options = sim::device_options();
        narrow[i](&options);
        const adbhid_device_info info = sim::info_of("fake-serial");
        ADBHID_CHECK(adbhid_device_open(s.context, &info, &options, &s.device) == ADBHID_OK);
        const std::size_t before = s.server.created().size();
        ADBHID_CHECK(adbhid_node_open(s.device, spec, separate_placement(), timeouts(), &node) ==
                     ADBHID_ERR_OVERFLOW);
        ADBHID_CHECK(node == nullptr && s.server.created().size() == before);
        ADBHID_CHECK(adbhid_device_close(s.device, kControlTimeoutMs, kDrainTimeoutMs) ==
                     ADBHID_OK);
        s.device = nullptr;
    }
    adbhid_spec_release(spec);
}

struct Log {
    std::mutex mutex;
    std::vector<std::string> lines;
    bool throws{false};

    bool contains(const char* text) {
        const std::lock_guard<std::mutex> lock(mutex);
        for (const std::string& line : lines) {
            if (line.find(text) != std::string::npos)
                return true;
        }
        return false;
    }
};

void ADBHID_CALL record_log(void* user, adbhid_log_level, const char* message) {
    auto* log = static_cast<Log*>(user);
    {
        const std::lock_guard<std::mutex> lock(log->mutex);
        log->lines.emplace_back(message);
    }
    if (log->throws)
        throw std::runtime_error("a sink that fails");
}

// A log line names events and numbers, never what a report carried; a sink that throws is ignored.
void test_logging() {
    for (const bool throws : {false, true}) {
        sim::Session s;
        Log log;
        log.throws = throws;
        adbhid_context_options options = sim::context_options(s.server.port());
        options.log_level = ADBHID_LOG_TRACE;
        options.log_sink = record_log;
        options.log_user = &log;
        ADBHID_CHECK(adbhid_context_create(&options, &s.context) == ADBHID_OK);
        ADBHID_CHECK(s.open_device() == ADBHID_OK);
        adbhid_spec* spec = sim::make_keyboard_spec(true);
        ADBHID_CHECK(adbhid_node_open(s.device, spec, separate_placement(), timeouts(), &s.node) ==
                     ADBHID_OK);
        adbhid_spec_release(spec);
        ADBHID_CHECK(adbhid_keyboard_key(s.node, 0x04U, 1U) == ADBHID_OK);
        ADBHID_CHECK(adbhid_node_submit_blocking(s.node, kSendTimeoutMs) == ADBHID_OK);
        ADBHID_CHECK(adbhid_node_close(s.node, timeouts()) == ADBHID_OK);
        ADBHID_CHECK(s.close() == ADBHID_OK);
        ADBHID_CHECK(log.contains("event=context_create"));
        ADBHID_CHECK(log.contains("event=device_open"));
        ADBHID_CHECK(log.contains("event=context_destroy"));
        ADBHID_CHECK(!log.contains("fake-serial"));
    }
}

} // namespace

void test_api_arguments() {
    test_result_names_and_version();
    test_context_arguments();
    test_discovery_and_device_arguments();
    test_spec_arguments();
    test_node_arguments();
    test_logging();
}
