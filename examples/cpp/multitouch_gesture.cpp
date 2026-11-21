// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
// The first phone the adb server lists presents a two-finger touchscreen and spreads two fingers
// apart. The adb server is at ADB_SERVER_HOST:ADB_SERVER_PORT, else 127.0.0.1:5037.
#include <adbhid.hpp>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>

namespace {
constexpr std::uint32_t k_control_timeout_ms = 2000;
constexpr std::uint32_t k_drain_timeout_ms = 1000;
} // namespace

int main() {
    const char* host = std::getenv("ADB_SERVER_HOST");
    const char* port = std::getenv("ADB_SERVER_PORT");
    auto context_config = adbhid::context_options();
    context_config.event_mode = ADBHID_EVENT_CALLER_POLL;
    context_config.server_host = host != nullptr ? host : "127.0.0.1";
    context_config.server_port =
        port != nullptr ? static_cast<std::uint16_t>(std::atoi(port)) : 5037;
    adbhid_context* context = nullptr;
    if (adbhid::context_create(&context_config, &context) != ADBHID_OK) {
        std::fprintf(stderr, "context_create: %s\n", adbhid::last_error()->reason);
        return 1;
    }

    adbhid_discovery* found_raw = nullptr;
    if (adbhid::discover(context, k_control_timeout_ms, &found_raw) != ADBHID_OK) {
        std::fprintf(stderr, "discover: %s\n", adbhid::last_error()->reason);
        (void)adbhid::context_destroy(context, k_control_timeout_ms, k_drain_timeout_ms);
        return 1;
    }
    const adbhid::DiscoveryPtr found{found_raw};
    const adbhid_device_info* phone =
        adbhid::discovery_count(found.get()) == 0 ? nullptr : adbhid::discovery_get(found.get(), 0);
    if (phone == nullptr || std::strcmp(phone->state, "device") != 0) {
        std::fprintf(stderr, "No ready device. Is USB debugging on and the key accepted?\n");
        (void)adbhid::context_destroy(context, k_control_timeout_ms, k_drain_timeout_ms);
        return 1;
    }

    auto device_config = adbhid::device_options();
    device_config.agent_directory = "/data/local/tmp";
    device_config.connect_timeout_ms = 5000;
    device_config.maximum_report_bytes = 256;
    device_config.validate_reports = 1;
    device_config.linux_hid = {4096, 256, 4, 256, 12288, 65528};
    adbhid_device* device = nullptr;
    if (const adbhid_result opened = adbhid::device_open(context, phone, &device_config, &device);
        opened != ADBHID_OK) {
        std::fprintf(stderr, "device_open: %s (%s)\n", adbhid::result_name(opened),
                     adbhid::last_error()->reason);
        (void)adbhid::context_destroy(context, k_control_timeout_ms, k_drain_timeout_ms);
        return 1;
    }

    // The coordinates of a 1080 x 2400 screen, two contacts.
    auto touch = adbhid::touchscreen_options();
    touch.maximum_contacts = 2;
    touch.contacts_per_report = 2;
    touch.x = adbhid_integer_field_make(0, 1080, 16);
    touch.y = adbhid_integer_field_make(0, 2400, 16);
    touch.contact_count = adbhid_integer_field_make(0, 2, 2);
    adbhid_spec* spec_raw = nullptr;
    const adbhid_result created = adbhid::spec_create_touchscreen(&touch, &spec_raw);
    const adbhid::SpecPtr spec{spec_raw};

    // Bus 3 is BUS_USB: Android treats the device as an external touchscreen.
    auto placement = adbhid::node_placement();
    placement.registration = 1U;
    placement.identity.name = "libadbhid touchscreen";
    placement.identity.bus = 3U;
    auto timeouts = adbhid::commit_timeouts();
    timeouts.control_timeout_ms = k_control_timeout_ms;
    timeouts.drain_timeout_ms = k_drain_timeout_ms;
    adbhid_node* node = nullptr;
    if (created != ADBHID_OK ||
        adbhid::node_open(device, spec.get(), &placement, &timeouts, &node) != ADBHID_OK) {
        std::fprintf(stderr, "setup failed: %s\n", adbhid::last_error()->reason);
        (void)adbhid::device_close(device, k_control_timeout_ms, k_drain_timeout_ms);
        (void)adbhid::context_destroy(context, k_control_timeout_ms, k_drain_timeout_ms);
        return 1;
    }

    for (int step = 0; step <= 20; ++step) {
        const std::int32_t spread = step * 15;
        (void)adbhid::touchscreen_contact(node, 0, 1, 540 - spread, 1200, nullptr);
        (void)adbhid::touchscreen_contact(node, 1, 1, 540 + spread, 1200, nullptr);
        (void)adbhid::node_submit_blocking(node, 100);
        std::this_thread::sleep_for(std::chrono::milliseconds(8));
    }
    (void)adbhid::touchscreen_contact(node, 0, 0, 240, 1200, nullptr);
    (void)adbhid::touchscreen_contact(node, 1, 0, 840, 1200, nullptr);
    (void)adbhid::node_submit_blocking(node, 100);

    // Closing the Device closes the Node too.
    const adbhid_result closed =
        adbhid::device_close(device, k_control_timeout_ms, k_drain_timeout_ms);
    const adbhid_result destroyed =
        adbhid::context_destroy(context, k_control_timeout_ms, k_drain_timeout_ms);
    return closed == ADBHID_OK && destroyed == ADBHID_OK ? 0 : 1;
}
