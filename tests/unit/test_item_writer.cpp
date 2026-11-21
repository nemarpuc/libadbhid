// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* The "item_writer" suite: HID short-item encoding, value ranges, and collection balance
 * in the generated-descriptor builder; the raw-validator tests of test_raw_validator.cpp
 * also run from here. No USB transport is involved. */
#include "hid/descriptor_builder.hpp"
#include "hid/item_writer.hpp"
#include "hid/validator.hpp"
#include "test.hpp"

#include <array>
#include <cstdint>

void test_raw_validator();

namespace {

void test_generated_collection_balance() {
    {
        adb::hid::DescriptorBuilder builder(nullptr, 64U, nullptr);
        ADBHID_CHECK(!builder.begin_logical(0x01U, 0x01U));
        ADBHID_CHECK(!builder.good());
    }
    {
        adb::hid::DescriptorBuilder builder(nullptr, 64U, nullptr);
        ADBHID_CHECK(!builder.end_collection());
        ADBHID_CHECK(!builder.good());
    }
    {
        adb::hid::DescriptorBuilder builder(nullptr, 64U, nullptr);
        ADBHID_CHECK(builder.begin_application(0x01U, 0x06U));
        builder.finish();
        ADBHID_CHECK(!builder.good());
    }
    {
        adb::hid::DescriptorBuilder builder(nullptr, 64U, nullptr);
        ADBHID_CHECK(builder.begin_application(0x01U, 0x06U));
        ADBHID_CHECK(builder.end_collection());
        builder.finish();
        ADBHID_CHECK(builder.good());
    }
    {
        adb::hid::DescriptorBuilder builder(nullptr, 64U, nullptr);
        ADBHID_CHECK(builder.begin_application(0x01U, 0x06U));
        ADBHID_CHECK(builder.set_report_id(true, 1U));
        ADBHID_CHECK(!builder.set_report_id(false, 0U));
        ADBHID_CHECK(!builder.good());
    }
    {
        adb::hid::DescriptorBuilder builder(nullptr, 64U, nullptr);
        ADBHID_CHECK(builder.begin_application(0x01U, 0x06U));
        ADBHID_CHECK(builder.set_report_id(true, 1U));
        ADBHID_CHECK(!builder.set_report_id(true, 2U));
        ADBHID_CHECK(!builder.good());
    }
    {
        adb::hid::DescriptorBuilder builder(nullptr, 64U, nullptr);
        ADBHID_CHECK(builder.begin_application(0x01U, 0x06U));
        ADBHID_CHECK(!builder.constant_padding(8U));
        ADBHID_CHECK(!builder.good());
    }
    {
        std::array<std::uint8_t, 64U> descriptor{};
        adb::hid::ReportLayout layout{};
        adb::hid::DescriptorBuilder builder(descriptor.data(), descriptor.size(), &layout);
        ADBHID_CHECK(builder.begin_application(0x01U, 0x06U));
        ADBHID_CHECK(builder.set_report_id(true, 1U));
        ADBHID_CHECK(builder.constant_padding(8U));
        ADBHID_CHECK(builder.end_collection());
        builder.finish();
        ADBHID_CHECK(builder.good());
        ADBHID_CHECK(
            adb::hid::validate_generated(descriptor.data(), builder.descriptor_size(), layout)
                .result == ADBHID_OK);
        descriptor[7U] = 2U;
        ADBHID_CHECK(
            adb::hid::validate_generated(descriptor.data(), builder.descriptor_size(), layout)
                .result == ADBHID_ERR_INTERNAL);
    }
    {
        std::array<std::uint8_t, 128U> descriptor{};
        adb::hid::ReportLayout layout{};
        adb::hid::DescriptorBuilder builder(descriptor.data(), descriptor.size(), &layout);
        ADBHID_CHECK(builder.begin_application(0x01U, 0x06U));
        ADBHID_CHECK(builder.set_report_id(false, 0U));
        ADBHID_CHECK(builder.feature_static_value(0x01U, 0x01U, 0, 1, 1U));
        ADBHID_CHECK(builder.feature_static_value(0x01U, 0x02U, 0, 1, 32U));
        ADBHID_CHECK(builder.end_collection());
        builder.finish();
        ADBHID_CHECK(builder.good());
        // The 32-bit Feature begins at bit one and therefore spans five
        // bytes, which HID 1.11 section 8.4 forbids just as it does for Input.
        ADBHID_CHECK(
            adb::hid::validate_generated(descriptor.data(), builder.descriptor_size(), layout)
                .result == ADBHID_ERR_INTERNAL);
    }
}

} // namespace

void test_item_writer() {
    {
        std::array<std::uint8_t, 8> bytes{};
        adb::hid::ItemWriter writer(bytes.data(), bytes.size());
        ADBHID_CHECK(writer.logical_minimum(128));
        ADBHID_CHECK(writer.size() == 3U);
        ADBHID_CHECK(bytes[0] == 0x16U && bytes[1] == 0x80U && bytes[2] == 0x00U);
    }
    {
        std::array<std::uint8_t, 8> bytes{};
        adb::hid::ItemWriter writer(bytes.data(), bytes.size());
        ADBHID_CHECK(writer.logical_minimum(0));
        ADBHID_CHECK(writer.logical_maximum(65535, 0));
        ADBHID_CHECK(writer.size() == 5U);
        ADBHID_CHECK(bytes[0] == 0x15U && bytes[1] == 0x00U);
        ADBHID_CHECK(bytes[2] == 0x26U && bytes[3] == 0xFFU && bytes[4] == 0xFFU);
    }
    {
        std::array<std::uint8_t, 4> bytes{};
        adb::hid::ItemWriter writer(bytes.data(), bytes.size());
        ADBHID_CHECK(writer.unit_exponent(-4));
        ADBHID_CHECK(writer.size() == 2U);
        ADBHID_CHECK(bytes[0] == 0x55U && bytes[1] == 0x0CU);
    }
    {
        std::array<std::uint8_t, 1U> bytes{0xA5U};
        adb::hid::ItemWriter writer(bytes.data(), bytes.size());
        ADBHID_CHECK(!writer.usage(0x100U));
        ADBHID_CHECK(writer.size() == 0U);
        ADBHID_CHECK(bytes[0] == 0xA5U);
        ADBHID_CHECK(!writer.push());
        ADBHID_CHECK(writer.size() == 0U);
        ADBHID_CHECK(bytes[0] == 0xA5U);
    }
    ADBHID_CHECK(adb::hid::value_fits(0, 7, 4U));
    ADBHID_CHECK(!adb::hid::value_fits(-9, 7, 4U));
    // The generated-profile API carries signed int32 extrema; raw HID item
    // signedness is tested separately through validate_raw().
    ADBHID_CHECK(!adb::hid::value_fits(0, -1, 32U));
    test_raw_validator();
    test_generated_collection_balance();
}
