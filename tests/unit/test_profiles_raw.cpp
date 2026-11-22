// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Raw Specs: Report ID order in the descriptor, the accepted-report table rules, and
 * factory bounds checked before allocation. */
#include "unit/profile_support.hpp"

namespace profile_test {

void test_raw_report_id_order() {
    const std::array<std::uint8_t, 21> accepted{0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U, 0x85U,
                                                0x01U, 0x15U, 0x00U, 0x25U, 0x01U, 0x75U, 0x01U,
                                                0x95U, 0x01U, 0x09U, 0x01U, 0x81U, 0x02U, 0xC0U};
    const adbhid_raw_report report{{1U, 1U, {}}, 2U};
    ADBHID_CHECK(adb::hid::validate_raw(accepted.data(), accepted.size(), &report, 1U).result ==
                 ADBHID_OK);
    const std::array<std::uint8_t, 19> rejected{0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U, 0x15U,
                                                0x00U, 0x25U, 0x01U, 0x75U, 0x01U, 0x95U, 0x01U,
                                                0x81U, 0x02U, 0x85U, 0x01U, 0xC0U};
    ADBHID_CHECK(adb::hid::validate_raw(rejected.data(), rejected.size(), &report, 1U).result !=
                 ADBHID_OK);

    const adbhid_raw_report no_id_report{{0U, 0U, {}}, 1U};
    const std::array<std::uint8_t, 17> output_item{0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U,
                                                   0x15U, 0x00U, 0x25U, 0x01U, 0x75U, 0x01U,
                                                   0x95U, 0x01U, 0x91U, 0x02U, 0xC0U};
    ADBHID_CHECK(
        adb::hid::validate_raw(output_item.data(), output_item.size(), &no_id_report, 1U).result ==
        ADBHID_ERR_UNSUPPORTED);

    const std::array<std::uint8_t, 19> restored_id_zero{
        0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U, 0xA4U, 0x85U, 0x01U, 0x75U,
        0x01U, 0x95U, 0x01U, 0x81U, 0x02U, 0xB4U, 0x81U, 0x02U, 0xC0U};
    ADBHID_CHECK(
        adb::hid::validate_raw(restored_id_zero.data(), restored_id_zero.size(), &report, 1U)
            .result == ADBHID_ERR_PARAM);

    const std::array<std::uint8_t, 16> excessive_count{0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U,
                                                       0x75U, 0x01U, 0x97U, 0xFFU, 0xFFU, 0xFFU,
                                                       0xFFU, 0x81U, 0x02U, 0xC0U};
    ADBHID_CHECK(
        adb::hid::validate_raw(excessive_count.data(), excessive_count.size(), &no_id_report, 1U)
            .result == ADBHID_ERR_PARAM);

    const std::array<std::uint8_t, 19> range_exceeds_size{
        0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U, 0x85U, 0x01U, 0x15U, 0x00U,
        0x25U, 0x03U, 0x75U, 0x01U, 0x95U, 0x01U, 0x81U, 0x02U, 0xC0U};
    // A Logical Maximum that does not fit the Report Size does not change the report length.
    ADBHID_CHECK(
        adb::hid::validate_raw(range_exceeds_size.data(), range_exceeds_size.size(), &report, 1U)
            .result == ADBHID_OK);
}

void test_raw_report_table_report_id_rules() {
    const std::array<std::uint8_t, 21> descriptor{0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U, 0x85U,
                                                  0x01U, 0x15U, 0x00U, 0x25U, 0x01U, 0x75U, 0x01U,
                                                  0x95U, 0x01U, 0x09U, 0x01U, 0x81U, 0x02U, 0xC0U};
    const auto result_for = [&](const adbhid_raw_report& report) {
        return adb::hid::validate_raw(descriptor.data(), descriptor.size(), &report, 1U).result;
    };
    ADBHID_CHECK(result_for({{1U, 1U, {}}, 2U}) == ADBHID_OK);
    // The flag is exactly zero or one.
    ADBHID_CHECK(result_for({{2U, 1U, {}}, 2U}) == ADBHID_ERR_PARAM);
    // A declared ID is 1 through 255, and a disabled ID is zero.
    ADBHID_CHECK(result_for({{1U, 0U, {}}, 2U}) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(result_for({{0U, 1U, {}}, 2U}) == ADBHID_ERR_PARAM);
    // The reserved bytes are zero.
    ADBHID_CHECK(result_for({{1U, 1U, {1U, 0U, 0U}}, 2U}) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(result_for({{1U, 1U, {0U, 0U, 1U}}, 2U}) == ADBHID_ERR_PARAM);
    // The wire length is not zero.
    ADBHID_CHECK(result_for({{1U, 1U, {}}, 0U}) == ADBHID_ERR_PARAM);

    // The same ID twice is one report identity listed twice.
    const std::array<adbhid_raw_report, 2> duplicate{adbhid_raw_report{{1U, 1U, {}}, 2U},
                                                     adbhid_raw_report{{1U, 1U, {}}, 2U}};
    ADBHID_CHECK(adb::hid::validate_raw(descriptor.data(), descriptor.size(), duplicate.data(),
                                        duplicate.size())
                     .result == ADBHID_ERR_PARAM);

    // The raw spec reports the table back through the manifest unchanged.
    const adbhid_raw_report report{{1U, 1U, {}}, 2U};
    const adbhid_raw_options options{sizeof(adbhid_raw_options),
                                     0U,
                                     descriptor.data(),
                                     descriptor.size(),
                                     &report,
                                     1U,
                                     1U,
                                     0U,
                                     0U};
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_raw(&options, &spec) == ADBHID_OK);
    if (spec != nullptr) {
        adbhid_capability_manifest manifest{};
        manifest.struct_size = static_cast<std::uint32_t>(sizeof(manifest));
        ADBHID_CHECK(adbhid_spec_manifest(spec, &manifest) == ADBHID_OK);
        ADBHID_CHECK(manifest.report_count == 1U);
        if (manifest.report_count == 1U) {
            ADBHID_CHECK(manifest.reports[0].report_id.enabled == 1U);
            ADBHID_CHECK(manifest.reports[0].report_id.value == 1U);
            ADBHID_CHECK(manifest.reports[0].wire_length == 2U);
        }
        adbhid_spec_release(spec);
    }
}

void test_raw_factory_bounds_before_allocation() {
    const std::array<std::uint8_t, 1U> descriptor{0xC0U};
    const adbhid_raw_report report{};
    adbhid_raw_options options{};
    options.struct_size = static_cast<std::uint32_t>(sizeof(options));
    options.descriptor = descriptor.data();
    options.descriptor_length = descriptor.size();
    options.reports = &report;
    options.report_count = std::numeric_limits<std::size_t>::max();
    options.acknowledges_no_android_support = 1U;
    adbhid_spec* spec = reinterpret_cast<adbhid_spec*>(std::uintptr_t{1U});
    ADBHID_CHECK(adbhid_spec_create_raw(&options, &spec) == ADBHID_ERR_OVERFLOW);
    ADBHID_CHECK(spec == nullptr);

    options.reports = nullptr;
    ADBHID_CHECK(adbhid_spec_create_raw(&options, &spec) == ADBHID_ERR_UNSET_FIELD);
    ADBHID_CHECK(spec == nullptr);
}

// A keyboard with Report ID 1: Input (modifier bits), Output (LEDs) and a vendor Feature report.
static const std::array<std::uint8_t, 54> kKeyboardWithLeds{
    0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U, 0x85U, 0x01U, // collection, Report ID 1
    0x05U, 0x07U, 0x19U, 0xE0U, 0x29U, 0xE7U, 0x15U, 0x00U, 0x25U, 0x01U, 0x75U, 0x01U,
    0x95U, 0x08U, 0x81U, 0x02U, // Input: 8 modifier bits
    0x05U, 0x08U, 0x19U, 0x01U, 0x29U, 0x03U, 0x95U, 0x03U, 0x75U, 0x01U, 0x91U, 0x02U, // LEDs
    0x95U, 0x01U, 0x75U, 0x05U, 0x91U, 0x01U,                                           // padding
    0x06U, 0x00U, 0xFFU, 0x09U, 0x01U, 0x75U, 0x08U, 0x95U, 0x02U, 0xB1U, 0x02U,        // Feature
    0xC0U};

void test_raw_output_and_feature() {
    const adbhid_raw_report input{{1U, 1U, {}}, 2U};
    const auto check = [&](const std::uint8_t* bytes, std::size_t length, bool output,
                           bool feature) {
        return adb::hid::validate_raw(bytes, length, &input, 1U, nullptr, nullptr, output, feature)
            .result;
    };
    const std::uint8_t* d = kKeyboardWithLeds.data();
    const std::size_t n = kKeyboardWithLeds.size();
    ADBHID_CHECK(check(d, n, true, true) == ADBHID_OK);
    // Each kind has to be asked for, or the descriptor is refused.
    ADBHID_CHECK(check(d, n, false, true) == ADBHID_ERR_UNSUPPORTED);
    ADBHID_CHECK(check(d, n, true, false) == ADBHID_ERR_UNSUPPORTED);
    ADBHID_CHECK(check(d, n, false, false) == ADBHID_ERR_UNSUPPORTED);
    // A kind that is asked for but absent is refused too.
    const std::array<std::uint8_t, 21> input_only{0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U, 0x85U,
                                                  0x01U, 0x15U, 0x00U, 0x25U, 0x01U, 0x75U, 0x01U,
                                                  0x95U, 0x01U, 0x09U, 0x01U, 0x81U, 0x02U, 0xC0U};
    ADBHID_CHECK(check(input_only.data(), input_only.size(), false, false) == ADBHID_OK);
    ADBHID_CHECK(check(input_only.data(), input_only.size(), true, false) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(check(input_only.data(), input_only.size(), false, true) == ADBHID_ERR_PARAM);

    // Output and Feature items are counted like Input items; the flag bits are the target's.
    auto volatile_output = kKeyboardWithLeds;
    volatile_output[35] = 0x82U; // the LED item: Data, Variable, Absolute, Volatile
    ADBHID_CHECK(check(volatile_output.data(), volatile_output.size(), true, true) == ADBHID_OK);
    auto volatile_input = kKeyboardWithLeds;
    volatile_input[23] = 0x82U; // the same bit on an Input item is reserved
    ADBHID_CHECK(check(volatile_input.data(), volatile_input.size(), true, true) == ADBHID_OK);
    // A data Output item with no Usage is the target's padding.
    auto no_usage = kKeyboardWithLeds;
    no_usage[26] = 0x35U; // Usage Minimum becomes Physical Minimum
    no_usage[28] = 0x45U; // Usage Maximum becomes Physical Maximum
    ADBHID_CHECK(check(no_usage.data(), no_usage.size(), true, true) == ADBHID_OK);

    // An Output or Feature report has to fit one uhid event (4096 bytes).
    std::vector<std::uint8_t> oversized(kKeyboardWithLeds.begin(), kKeyboardWithLeds.end() - 1U);
    // Usage 1, Report Count 4100 (Report Size is 8), Feature (Data, Variable): over 4100 bytes.
    oversized.insert(oversized.end(), {0x09U, 0x01U, 0x96U, 0x04U, 0x10U, 0xB1U, 0x02U, 0xC0U});
    ADBHID_CHECK(check(oversized.data(), oversized.size(), true, true) == ADBHID_ERR_OVERFLOW);
}

} // namespace profile_test
