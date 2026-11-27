// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Fails the library's allocations one at a time, in order, through a whole session (Context,
 * discovery, Device, Specs, Nodes, reports, events and the teardown) in both event modes. Every
 * call that meets the failure must return an error with a matching adbhid_last_error(), never
 * throw or abort, and the session must still close completely afterwards. The fake adb server's
 * own threads are never failed. */
#include "sim/sim_support.hpp"

#include <array>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <new>

int g_failures = 0;
std::size_t g_checks = 0U;

namespace {

// The countdown is armed for one allocation; zero means disarmed.
std::atomic<long> g_countdown{0};
std::atomic<bool> g_failed{false};

bool fail_this_allocation() noexcept {
    if (g_countdown.load(std::memory_order_relaxed) == 0 || fake::on_server_thread())
        return false;
    if (g_countdown.fetch_sub(1, std::memory_order_relaxed) == 1) {
        g_failed.store(true, std::memory_order_relaxed);
        return true;
    }
    return false;
}

void* allocate(const std::size_t size) {
    if (fail_this_allocation())
        throw std::bad_alloc();
    void* storage = std::malloc(size == 0U ? 1U : size);
    if (storage == nullptr)
        throw std::bad_alloc();
    return storage;
}

void* allocate_nothrow(const std::size_t size) noexcept {
    if (fail_this_allocation())
        return nullptr;
    return std::malloc(size == 0U ? 1U : size);
}

} // namespace

void* operator new(const std::size_t size) { return allocate(size); }
void* operator new[](const std::size_t size) { return allocate(size); }
void* operator new(const std::size_t size, const std::nothrow_t&) noexcept {
    return allocate_nothrow(size);
}
void* operator new[](const std::size_t size, const std::nothrow_t&) noexcept {
    return allocate_nothrow(size);
}
void operator delete(void* storage) noexcept { std::free(storage); }
void operator delete[](void* storage) noexcept { std::free(storage); }
void operator delete(void* storage, std::size_t) noexcept { std::free(storage); }
void operator delete[](void* storage, std::size_t) noexcept { std::free(storage); }
void operator delete(void* storage, const std::nothrow_t&) noexcept { std::free(storage); }
void operator delete[](void* storage, const std::nothrow_t&) noexcept { std::free(storage); }

namespace {

// Failure deadlines: a run that meets no failure never waits for them.
constexpr std::uint32_t kWaitMs = 500U;

// Where the current run stands, printed when a step fails unexpectedly.
long g_run_allocation = 0;
bool g_run_internal_thread = false;

void arm(const long allocation) {
    g_run_allocation = allocation;
    g_failed.store(false, std::memory_order_relaxed);
    g_countdown.store(allocation, std::memory_order_relaxed);
}

void disarm() { g_countdown.store(0, std::memory_order_relaxed); }

// The test's own calls into the fake server allocate on this thread; they are not what is under
// test.
class Paused final {
  public:
    Paused() noexcept : saved_(g_countdown.exchange(0, std::memory_order_relaxed)) {}
    ~Paused() { g_countdown.store(saved_, std::memory_order_relaxed); }
    Paused(const Paused&) = delete;
    Paused& operator=(const Paused&) = delete;

  private:
    long saved_;
};

// What the session made so far, so it can be closed whatever step failed.
struct Made {
    adbhid_context* context{};
    adbhid_device* device{};
    adbhid_discovery* discovery{};
    adbhid_spec* keyboard{};
    adbhid_spec* mouse{};
};

void close_made(Made* made) {
    if (made->discovery != nullptr)
        adbhid_discovery_destroy(made->discovery);
    if (made->context != nullptr) {
        const adbhid_result closed =
            adbhid_context_destroy_blocking(made->context, kWaitMs, kWaitMs, 2000U);
        ADBHID_CHECK(closed != ADBHID_CLOSE_PENDING);
    }
    adbhid_spec_release(made->keyboard);
    adbhid_spec_release(made->mouse);
    *made = Made{};
}

// A failure on the reading side loses the connection: the call in progress says NO_DEVICE, and the
// Device's latched error says why, once.
bool lost_to_the_failure(adbhid_device* device) {
    const Paused paused{};
    return device != nullptr && adbhid_device_latched_error(device) == ADBHID_ERR_INTERNAL &&
           adbhid_device_latched_error(device) == ADBHID_ERR_NO_DEVICE;
}

// A step either succeeds or meets the injected failure; it may fail no other way.
bool step(const adbhid_result result, const char* name, adbhid_device* device = nullptr) {
    if (result == ADBHID_OK)
        return true;
    const bool injected = g_failed.load(std::memory_order_relaxed);
    const bool expected = injected && sim::last_error_is(result) &&
                          (result == ADBHID_ERR_INTERNAL ||
                           (result == ADBHID_ERR_NO_DEVICE && lost_to_the_failure(device)));
    if (!expected) {
        const Paused paused{};
        std::fprintf(stderr,
                     "%s returned %s (%s: %s) after an allocation failure (mode %s, failed "
                     "allocation %ld, injected %d)\n",
                     name, adbhid_result_name(result), adbhid_last_error()->field,
                     adbhid_last_error()->reason,
                     g_run_internal_thread ? "internal thread" : "caller poll", g_run_allocation,
                     g_failed.load(std::memory_order_relaxed) ? 1 : 0);
    }
    ADBHID_CHECK(expected);
    return false;
}

// Runs the session once; the armed allocation fails wherever it falls.
void run_session(fake::Server& server, const adbhid_event_mode mode, const long allocation) {
    Made made{};
    g_run_internal_thread = mode == ADBHID_EVENT_INTERNAL_THREAD;
    const adbhid_context_options context_options = sim::context_options(server.port(), mode);
    const std::size_t created_before = server.created().size();
    arm(allocation);
    const auto finish = [&made]() {
        disarm();
        close_made(&made);
    };
    if (!step(adbhid_context_create(&context_options, &made.context), "context_create"))
        return finish();
    if (!step(adbhid_discover(made.context, 2000U, &made.discovery), "discover"))
        return finish();
    adbhid_discovery_destroy(made.discovery);
    made.discovery = nullptr;

    adbhid_keyboard_options keyboard_options;
    adbhid_keyboard_options_init(&keyboard_options);
    keyboard_options.report_id = adbhid_report_id_option{1U, 1U, {}};
    if (!step(adbhid_spec_create_keyboard(&keyboard_options, &made.keyboard), "keyboard spec"))
        return finish();
    adbhid_mouse_options mouse_options;
    adbhid_mouse_options_init(&mouse_options);
    mouse_options.report_id = adbhid_report_id_option{1U, 2U, {}};
    mouse_options.enable_battery = 1U;
    mouse_options.battery.report_id = adbhid_report_id_option{1U, 3U, {}};
    mouse_options.battery.strength = adbhid_integer_field_make(0, 100, 8U);
    if (!step(adbhid_spec_create_mouse(&mouse_options, &made.mouse), "mouse spec"))
        return finish();

    const adbhid_device_options device_options = sim::device_options();
    const adbhid_device_info info = sim::info_of("fake-serial");
    if (!step(adbhid_device_open(made.context, &info, &device_options, &made.device),
              "device_open"))
        return finish();
    adbhid_device* const device = made.device;
    static const std::uint8_t answer[2] = {1U, 0U};
    const adbhid_control_rule rule{ADBHID_CONTROL_GET_REPORT, 0U,     0,  0U, 0U,
                                   ADBHID_CONTROL_ANSWER,     answer, 2U, 0U, 0};
    adbhid_node_placement placement = *separate_placement();
    placement.rules = &rule;
    placement.rule_count = 1U;
    const adbhid_commit_timeouts* timeouts = commit_timeouts_of(kWaitMs, kWaitMs);
    adbhid_node* keyboard = nullptr;
    if (!step(adbhid_node_open(device, made.keyboard, &placement, timeouts, &keyboard),
              "keyboard node_open", device))
        return finish();
    adbhid_node* mouse = nullptr;
    if (!step(adbhid_node_open(device, made.mouse, &placement, timeouts, &mouse),
              "shared node_open", device))
        return finish();
    if (!step(adbhid_node_set_rule_data(keyboard, 0U, answer, 2U, kWaitMs), "set_rule_data",
              device))
        return finish();
    if (!step(adbhid_keyboard_key(keyboard, 0x04U, 1U), "keyboard_key", device) ||
        !step(adbhid_node_submit_blocking(keyboard, kWaitMs), "keyboard submit", device) ||
        !step(adbhid_mouse_move(mouse, 1, 1), "mouse_move", device) ||
        !step(adbhid_battery_update(mouse, 50), "battery_update", device) ||
        !step(adbhid_node_submit_blocking(mouse, kWaitMs), "mouse submit", device))
        return finish();

    // An Output report from the phone, queued by whichever thread reads it.
    {
        std::uint8_t agent_node = 0U;
        bool pushed = false;
        {
            const Paused paused{};
            if (server.created().size() > created_before) {
                agent_node = server.created().back().node;
                pushed = server.push_output(agent_node, ADBHID_FRAME_OUT_REPORT,
                                            ADBHID_REPORT_TYPE_OUTPUT, 1U, {1U, 2U});
            }
        }
        ADBHID_CHECK(pushed);
        adbhid_event event{};
        event.struct_size = sizeof(event);
        std::array<std::uint8_t, 8U> buffer{};
        adbhid_result polled = ADBHID_ERR_TIMEOUT;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kWaitMs);
        while (polled == ADBHID_ERR_TIMEOUT && std::chrono::steady_clock::now() < deadline) {
            if (mode == ADBHID_EVENT_CALLER_POLL &&
                !step(adbhid_context_poll(made.context, 1U), "context_poll", device))
                return finish();
            polled = adbhid_node_poll_event(keyboard, &event, buffer.data(), buffer.size());
        }
        // An event that could not be stored is reported like one the queue dropped.
        if (polled != ADBHID_OK) {
            ADBHID_CHECK(g_failed.load(std::memory_order_relaxed));
            return finish();
        }
    }
    if (!step(adbhid_node_close(mouse, timeouts), "node_close", device))
        return finish();
    if (!step(adbhid_device_close(device, kWaitMs, kWaitMs), "device_close"))
        return finish();
    const adbhid_result destroyed = adbhid_context_destroy(made.context, kWaitMs, kWaitMs);
    if (destroyed == ADBHID_OK || destroyed == ADBHID_ERR_INTERNAL)
        made.context = nullptr;
    static_cast<void>(step(destroyed, "context_destroy"));
    finish();
}

// Fails the 1st, 2nd, ... allocation until one run of the session meets none.
void sweep(const adbhid_event_mode mode) {
    std::size_t injected = 0U;
    for (long allocation = 1; allocation < 5000; ++allocation) {
        fake::Server server;
        ADBHID_CHECK(server.start());
        server.add_phone(fake::PhoneConfig{});
        run_session(server, mode, allocation);
        disarm();
        if (!g_failed.load(std::memory_order_relaxed)) {
            // Every allocation the session makes has now failed once.
            ADBHID_CHECK(injected > 20U);
            std::printf("%s: %zu allocation failures injected\n",
                        mode == ADBHID_EVENT_CALLER_POLL ? "caller-poll" : "internal-thread",
                        injected);
            return;
        }
        ++injected;
    }
    std::fputs("the session never ran without meeting an allocation failure\n", stderr);
    ++g_failures;
}

} // namespace

int main() {
    sweep(ADBHID_EVENT_CALLER_POLL);
    sweep(ADBHID_EVENT_INTERNAL_THREAD);
    std::printf("%zu checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
