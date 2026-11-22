// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/*
 * The raw profile (a report descriptor given by the caller): its Spec factory.
 */

#include "profiles/spec_support.hpp"

using namespace adb::spec_build;

extern "C" {

static adbhid_result adbhid_spec_create_raw_impl(const adbhid_raw_options* options,
                                                 adbhid_spec** out_spec) {
    adb::detail::clear_error();
    if (options == nullptr ||
        !adb::detail::valid_struct(options, options == nullptr ? 0U : options->struct_size,
                                   static_cast<std::uint32_t>(sizeof(*options)), "raw_options")) {
        return ADBHID_ERR_PARAM;
    }
    if (out_spec == nullptr) {
        set_error(ADBHID_ERR_PARAM, "out_spec", "The output pointer is null.");
        return ADBHID_ERR_PARAM;
    }
    *out_spec = nullptr;
    if (options->reserved != 0U || !adb::detail::valid_boolean(options->requires_output) ||
        !adb::detail::valid_boolean(options->requires_feature_response)) {
        set_error(ADBHID_ERR_PARAM, "raw.options",
                  "The reserved field must be zero and every flag exactly zero or one.");
        return ADBHID_ERR_PARAM;
    }
    if (options->acknowledges_no_android_support != 1U) {
        set_error(ADBHID_ERR_UNSUPPORTED, "raw.acknowledgements",
                  "Raw input requires explicit no-support acknowledgement.");
        return ADBHID_ERR_UNSUPPORTED;
    }
    // validate_raw permits exactly the 256 possible Report IDs. Bound every
    // count-derived allocation before using the caller's count so an invalid
    // raw table cannot turn a deterministic validation error into allocation
    // pressure or std::length_error.
    if (options->reports == nullptr && options->report_count != 0U) {
        set_error(ADBHID_ERR_UNSET_FIELD, "raw.reports",
                  "The accepted-report table is null but its count is not zero.");
        return ADBHID_ERR_UNSET_FIELD;
    }
    if (options->report_count > 256U) {
        set_error(ADBHID_ERR_OVERFLOW, "raw.reports",
                  "The accepted-report table exceeds the 256 possible Report IDs.");
        return ADBHID_ERR_OVERFLOW;
    }
    std::vector<std::uint8_t> trailing_valid_masks(options->report_count, std::uint8_t{0xFFU});
    adb::hid::DescriptorRequirements requirements{};
    const adb::hid::ValidationIssue validation = adb::hid::validate_raw(
        options->descriptor, options->descriptor_length, options->reports, options->report_count,
        trailing_valid_masks.data(), &requirements, options->requires_output == 1U,
        options->requires_feature_response == 1U);
    if (validation.result != ADBHID_OK) {
        set_error(validation.result, validation.field, validation.reason, 0, 0, 0, 0,
                  static_cast<std::uint32_t>(validation.offset), 0);
        return validation.result;
    }
    auto spec = std::make_unique<adbhid_spec>();
    spec->kind = ADBHID_PROFILE_RAW;
    spec->android_status = ADBHID_ANDROID_UNKNOWN;
    spec->requirements = requirements;
    spec->descriptor.assign(options->descriptor, options->descriptor + options->descriptor_length);
    adb::detail::RawConfig config{};
    if (options->report_count != 0U) {
        config.reports.assign(options->reports, options->reports + options->report_count);
    }
    config.trailing_valid_masks = std::move(trailing_valid_masks);
    for (const adbhid_raw_report& report : config.reports) {
        spec->report_capabilities.push_back(
            adbhid_report_capability{report.report_id, report.wire_length});
    }
    spec->config = std::move(config);
    *out_spec = spec.release();
    adb::detail::clear_error();
    return ADBHID_OK;
}

adbhid_result ADBHID_CALL adbhid_spec_create_raw(const adbhid_raw_options* options,
                                                 adbhid_spec** out_spec) {
    return abi_spec_factory(out_spec, "spec.create_raw",
                            [&] { return adbhid_spec_create_raw_impl(options, out_spec); });
}

} // extern "C"
