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
    ADBHID_CHECK(
        adb::hid::validate_raw(range_exceeds_size.data(), range_exceeds_size.size(), &report, 1U)
            .result == ADBHID_ERR_PARAM);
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

} // namespace profile_test
