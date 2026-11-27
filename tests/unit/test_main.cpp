// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Runs the named suites: the HID/profile unit suites and the sim suites that
 * drive the whole library against the fake adb server. */
#include "test.hpp"

#include <cstring>

int g_failures = 0;
std::size_t g_checks = 0U;

namespace {
struct Suite {
    const char* name;
    void (*run)();
};

constexpr Suite kSuites[] = {
    {"item_writer", test_item_writer},     {"profiles", test_profiles},
    {"spec_options", test_spec_options},   {"raw_descriptor", test_raw_descriptor},
    {"hid_layer", test_hid_layer},         {"sim_adb", test_sim_adb},
    {"report_state", test_report_state},   {"neutral_close", test_neutral_close},
    {"api_arguments", test_api_arguments}, {"lifecycle", test_lifecycle}};
} // namespace

// With no arguments every suite runs; otherwise only the named ones.
int main(const int argc, char** argv) {
    for (int index = 1; index < argc; ++index) {
        bool known = false;
        for (const Suite& suite : kSuites) {
            known = known || std::strcmp(argv[index], suite.name) == 0;
        }
        if (!known) {
            std::fprintf(stderr, "unknown suite: %s\n", argv[index]);
            return 2;
        }
    }
    for (const Suite& suite : kSuites) {
        bool selected = argc < 2;
        for (int index = 1; index < argc; ++index) {
            selected = selected || std::strcmp(argv[index], suite.name) == 0;
        }
        if (selected) {
            suite.run();
        }
    }
    std::printf("%zu checks, %d failed\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
