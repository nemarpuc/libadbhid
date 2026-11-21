// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Helpers the sim tests share: a fake adb server with phones, the options a public session opens
 * with, and the Specs the tests send through. Everything goes through the public C ABI and a
 * loopback socket; nothing here talks to a real device. */
#pragma once

#include "adbhid.h"
#include "fake_adbd/fake_adbd.hpp"
#include "test.hpp"

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <string>
#include <thread>

namespace sim {

// Every wait is an argument of the call and has no default; these are the tests' own choices.
inline constexpr std::uint32_t kConnectTimeoutMs = 2000U;
inline constexpr std::uint32_t kControlTimeoutMs = 2000U;
inline constexpr std::uint32_t kSendTimeoutMs = 2000U;
inline constexpr std::uint32_t kDrainTimeoutMs = 2000U;

inline adbhid_context_options
context_options(const std::uint16_t port, const adbhid_event_mode mode = ADBHID_EVENT_CALLER_POLL) {
    adbhid_context_options options{};
    options.struct_size = sizeof(options);
    options.event_mode = mode;
    options.log_level = ADBHID_LOG_DISABLED;
    options.server_host = "127.0.0.1";
    options.server_port = port;
    return options;
}

inline adbhid_device_options device_options() {
    adbhid_device_options options{};
    options.struct_size = sizeof(options);
    options.agent_directory = "/data/local/tmp";
    options.connect_timeout_ms = kConnectTimeoutMs;
    options.maximum_report_bytes = 64U;
    options.validate_reports = 1U;
    options.linux_hid.descriptor_bytes = 1024U;
    options.linux_hid.fields_per_report = 256U;
    options.linux_hid.global_stack_depth = 4U;
    options.linux_hid.usages = 12288U;
    options.linux_hid.report_data_bits = 65528U;
    options.linux_hid.report_size_bits = 256U;
    return options;
}

inline adbhid_device_info info_of(const char* serial) {
    adbhid_device_info info{};
    info.serial = serial;
    return info;
}

inline adbhid_spec* make_keyboard_spec(const bool report_id = false) {
    adbhid_keyboard_options options;
    adbhid_keyboard_options_init(&options);
    if (report_id) {
        options.report_id.enabled = 1U;
        options.report_id.value = 1U;
    }
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_keyboard(&options, &spec) == ADBHID_OK);
    return spec;
}

inline adbhid_spec* make_mouse_spec(const std::uint8_t report_id = 0U) {
    adbhid_mouse_options options;
    adbhid_mouse_options_init(&options);
    if (report_id != 0U) {
        options.report_id.enabled = 1U;
        options.report_id.value = report_id;
    }
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_mouse(&options, &spec) == ADBHID_OK);
    return spec;
}

// A fake adb server with one phone, a Context on it, and when a Spec is given a Device and a Node.
struct Session {
    fake::Server server;
    std::size_t phone{};
    adbhid_context* context{};
    adbhid_device* device{};
    adbhid_node* node{};

    Session() {
        ADBHID_CHECK(server.start());
        phone = server.add_phone(fake::PhoneConfig{});
    }
    ~Session() { close(); }
    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    bool open_context(const adbhid_event_mode mode = ADBHID_EVENT_CALLER_POLL) {
        const adbhid_context_options options = context_options(server.port(), mode);
        return adbhid_context_create(&options, &context) == ADBHID_OK;
    }

    adbhid_result open_device(const char* serial = "fake-serial") {
        const adbhid_device_options options = device_options();
        const adbhid_device_info info = info_of(serial);
        return adbhid_device_open(context, &info, &options, &device);
    }

    bool open(adbhid_spec* spec, const adbhid_event_mode mode = ADBHID_EVENT_CALLER_POLL) {
        if (!open_context(mode) || open_device() != ADBHID_OK)
            return false;
        if (spec == nullptr)
            return true;
        return adbhid_node_open(device, spec, separate_placement(),
                                commit_timeouts_of(kControlTimeoutMs, kDrainTimeoutMs),
                                &node) == ADBHID_OK;
    }

    // Closes what open() made; the Context's destroy consumes any Device and Node left.
    adbhid_result close() {
        if (context == nullptr)
            return ADBHID_OK;
        const adbhid_result result = adbhid_context_destroy_blocking(
            context, kControlTimeoutMs, kDrainTimeoutMs, kDrainTimeoutMs);
        context = nullptr;
        device = nullptr;
        node = nullptr;
        return result;
    }

    // Reads from the connections until `done` or the time is up (caller-poll mode needs it).
    template <typename Done> bool pump_until(Done done, const std::uint32_t timeout_ms = 2000U) {
        const auto deadline =
            std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
        while (!done()) {
            if (std::chrono::steady_clock::now() >= deadline)
                return false;
            static_cast<void>(adbhid_context_poll(context, 5U));
        }
        return true;
    }
};

// True when the last error names the result the call returned.
inline bool last_error_is(const adbhid_result result) {
    const adbhid_error_detail* detail = adbhid_last_error();
    return detail != nullptr && detail->code == result && detail->reason != nullptr;
}

} // namespace sim
