// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* The rules for joining the descriptors of Nodes that share a registration: Report IDs, one
 * battery, clean globals, and the limits of the joined descriptor. No USB transport is involved. */
#include "api/internal.hpp"
#include "profiles/hid_layer.hpp"
#include "test.hpp"

#include <string_view>
#include <vector>

namespace {

using adb::detail::JoinedDescriptor;
using adb::detail::JoinRefusal;

adbhid_spec* keyboard_with_id(const std::uint8_t id, const bool battery = false,
                              const std::uint8_t battery_id = 0U) {
    adbhid_keyboard_options options;
    adbhid_keyboard_options_init(&options);
    options.usage_minimum = 0x04U;
    options.usage_maximum = 0x65U;
    if (id != 0U) {
        options.report_id = adbhid_report_id_option{1U, id, {}};
    }
    if (battery) {
        options.enable_battery = 1U;
        options.battery.report_id = adbhid_report_id_option{1U, battery_id, {}};
        options.battery.strength = adbhid_integer_field{0, 100, 8U, {}};
    }
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_keyboard(&options, &spec) == ADBHID_OK);
    return spec;
}

adbhid_spec* mouse_with_id(const std::uint8_t id) {
    adbhid_mouse_options options;
    adbhid_mouse_options_init(&options);
    if (id != 0U) {
        options.report_id = adbhid_report_id_option{1U, id, {}};
    }
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_mouse(&options, &spec) == ADBHID_OK);
    return spec;
}

adbhid_result join(const std::vector<adbhid_spec*>& specs, JoinedDescriptor* joined,
                   JoinRefusal* refusal) {
    return adb::detail::join_descriptors(
        std::vector<const adbhid_spec*>(specs.begin(), specs.end()), joined, refusal);
}

void release_all(const std::vector<adbhid_spec*>& specs) {
    for (adbhid_spec* spec : specs) {
        adbhid_spec_release(spec);
    }
}

bool field_is(const JoinRefusal& refusal, const char* field) {
    return refusal.field != nullptr && std::string_view(refusal.field) == field;
}

void test_one_spec_is_joined_as_it_is() {
    adbhid_spec* keyboard = keyboard_with_id(0U);
    JoinedDescriptor joined;
    JoinRefusal refusal;
    // A single Spec needs no Report ID, as before registrations could be shared.
    ADBHID_CHECK(join({keyboard}, &joined, &refusal) == ADBHID_OK);
    ADBHID_CHECK(joined.bytes == keyboard->descriptor);
    release_all({keyboard});
}

void test_two_specs_are_concatenated_in_order() {
    adbhid_spec* keyboard = keyboard_with_id(1U);
    adbhid_spec* mouse = mouse_with_id(2U);
    JoinedDescriptor joined;
    JoinRefusal refusal;
    ADBHID_CHECK(join({keyboard, mouse}, &joined, &refusal) == ADBHID_OK);
    std::vector<std::uint8_t> expected = keyboard->descriptor;
    expected.insert(expected.end(), mouse->descriptor.begin(), mouse->descriptor.end());
    ADBHID_CHECK(joined.bytes == expected);
    // The requirements are the largest of the members, not their sum.
    ADBHID_CHECK(joined.requirements.maximum_usages >= keyboard->requirements.maximum_usages);
    ADBHID_CHECK(joined.requirements.maximum_usages >= mouse->requirements.maximum_usages);
    release_all({keyboard, mouse});
}

void test_missing_and_duplicate_report_ids_are_refused() {
    adbhid_spec* without = keyboard_with_id(0U);
    adbhid_spec* mouse = mouse_with_id(2U);
    JoinedDescriptor joined;
    JoinRefusal refusal;
    ADBHID_CHECK(join({without, mouse}, &joined, &refusal) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(field_is(refusal, "node.report_id"));
    ADBHID_CHECK(joined.bytes.empty());
    release_all({without, mouse});

    adbhid_spec* first = keyboard_with_id(2U);
    adbhid_spec* second = mouse_with_id(2U);
    ADBHID_CHECK(join({first, second}, &joined, &refusal) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(field_is(refusal, "node.report_id") && refusal.report_id == 2U);
    release_all({first, second});
}

void test_a_battery_report_id_counts_as_taken() {
    adbhid_spec* first = keyboard_with_id(1U, true, 2U);
    adbhid_spec* second = mouse_with_id(2U);
    JoinedDescriptor joined;
    JoinRefusal refusal;
    ADBHID_CHECK(join({first, second}, &joined, &refusal) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(refusal.report_id == 2U);
    release_all({first, second});
}

void test_two_batteries_are_refused() {
    adbhid_spec* first = keyboard_with_id(1U, true, 2U);
    adbhid_spec* second = keyboard_with_id(3U, true, 4U);
    JoinedDescriptor joined;
    JoinRefusal refusal;
    ADBHID_CHECK(join({first, second}, &joined, &refusal) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(field_is(refusal, "node.battery"));
    release_all({first, second});
}

void test_unclean_globals_before_another_member_are_refused() {
    // Usage Page, Usage, Collection, Unit Exponent 1, End Collection: leaves Unit Exponent set.
    const std::vector<std::uint8_t> dirty{0x05U, 0x01U, 0x09U, 0x06U, 0xA1U,
                                          0x01U, 0x55U, 0x01U, 0xC0U};
    ADBHID_CHECK(!adb::detail::ends_with_clean_globals(dirty));
    const std::vector<std::uint8_t> reset{0x05U, 0x01U, 0x55U, 0x01U, 0x55U, 0x00U};
    ADBHID_CHECK(adb::detail::ends_with_clean_globals(reset));
    // A Push without its Pop leaves the stack open.
    const std::vector<std::uint8_t> pushed{0xA4U};
    ADBHID_CHECK(!adb::detail::ends_with_clean_globals(pushed));
    // A Physical Maximum that is set and not reset.
    const std::vector<std::uint8_t> physical{0x46U, 0xE8U, 0x03U};
    ADBHID_CHECK(!adb::detail::ends_with_clean_globals(physical));
    ADBHID_CHECK(adb::detail::ends_with_clean_globals({}));
}

void test_every_generated_profile_ends_with_clean_globals() {
    // Any profile may be followed by another in a registration.
    adbhid_spec* keyboard = keyboard_with_id(1U);
    adbhid_spec* mouse = mouse_with_id(2U);
    ADBHID_CHECK(adb::detail::ends_with_clean_globals(keyboard->descriptor));
    ADBHID_CHECK(adb::detail::ends_with_clean_globals(mouse->descriptor));
    release_all({keyboard, mouse});
}

} // namespace

void test_hid_layer() {
    test_one_spec_is_joined_as_it_is();
    test_two_specs_are_concatenated_in_order();
    test_missing_and_duplicate_report_ids_are_refused();
    test_a_battery_report_id_counts_as_taken();
    test_two_batteries_are_refused();
    test_unclean_globals_before_another_member_are_refused();
    test_every_generated_profile_ends_with_clean_globals();
}
