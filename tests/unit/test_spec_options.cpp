// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Every Spec factory refuses each invalid option on its own: one edit to a
 * valid option structure, one expected result and the field the error names.
 * Nothing is inferred, so a value the caller left out is never filled in. */
#include "adbhid.h"
#include "api/internal.hpp"
#include "test.hpp"

#include <array>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>

namespace {

constexpr adbhid_physical_properties kMillimetres{1U, 0, 100, -1, 0x11U};

bool field_is(const char* field) {
    const adbhid_error_detail* detail = adbhid_last_error();
    return field == nullptr || (detail->field != nullptr && std::strcmp(detail->field, field) == 0);
}

template <typename Options> struct Case {
    std::function<void(Options*)> edit;
    adbhid_result expected;
    const char* field;
};

// Applies every case to a fresh copy of base; a case that is accepted must make a Spec.
template <typename Options, typename Create>
void check_cases(const Options& base, Create create,
                 const std::initializer_list<Case<Options>> cases) {
    adbhid_spec* valid = nullptr;
    ADBHID_CHECK(create(&base, &valid) == ADBHID_OK && valid != nullptr);
    adbhid_spec_release(valid);
    std::size_t index = 0U;
    for (const Case<Options>& entry : cases) {
        Options options = base;
        entry.edit(&options);
        adbhid_spec* spec = reinterpret_cast<adbhid_spec*>(&options);
        const adbhid_result result = create(&options, &spec);
        const bool matched = result == entry.expected &&
                             adbhid_last_error()->code == entry.expected && field_is(entry.field) &&
                             (result == ADBHID_OK) == (spec != nullptr);
        if (!matched) {
            std::fprintf(stderr, "case %zu: %s (%s)\n", index, adbhid_result_name(result),
                         adbhid_last_error()->field == nullptr ? "-" : adbhid_last_error()->field);
        }
        ADBHID_CHECK(matched);
        adbhid_spec_release(spec);
        ++index;
    }
    // A null structure, a wrong struct_size and a null output are refused before anything else.
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(create(nullptr, &spec) == ADBHID_ERR_PARAM && spec == nullptr);
    Options wrong = base;
    wrong.struct_size = 0U;
    ADBHID_CHECK(create(&wrong, &spec) == ADBHID_ERR_PARAM && spec == nullptr);
    ADBHID_CHECK(create(&base, nullptr) == ADBHID_ERR_PARAM);
}

adbhid_battery_report battery(const std::uint8_t report_id) {
    adbhid_battery_report value{};
    value.report_id = adbhid_report_id_option{1U, report_id, {}};
    value.strength = adbhid_integer_field_make(0, 100, 8U);
    return value;
}

// The battery rules are shared by every generated profile; the mouse carries them here.
void test_mouse_options() {
    adbhid_mouse_options base;
    adbhid_mouse_options_init(&base);
    using O = adbhid_mouse_options;
    check_cases<O>(
        base, adbhid_spec_create_mouse,
        {
            {[](O* o) { o->reserved = 1U; }, ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) { o->report_id.enabled = 2U; }, ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) {
                 o->report_id = {1U, 0U, {}};
             },
             ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) {
                 o->report_id = {0U, 3U, {}};
             },
             ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) {
                 o->report_id = {1U, 3U, {1U, 0U, 0U}};
             },
             ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) { o->x.bit_width = 0U; }, ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) { o->x.bit_width = 33U; }, ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) { o->x = adbhid_integer_field_make(0, 127, 8U); }, ADBHID_ERR_PARAM,
             "mouse_options"},
            {[](O* o) { o->y = adbhid_integer_field_make(-127, 0, 8U); }, ADBHID_ERR_PARAM,
             "mouse_options"},
            {[](O* o) { o->x = adbhid_integer_field_make(-200, 200, 8U); }, ADBHID_ERR_PARAM,
             "mouse_options"},
            {[](O* o) { o->button_count = 0U; }, ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) { o->button_count = 65536U; }, ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) { o->enable_wheel = 2U; }, ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) { o->enable_pan = 2U; }, ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) { o->wheel.bit_width = 0U; }, ADBHID_ERR_UNSET_FIELD, "mouse.wheel"},
            {[](O* o) { o->pan.bit_width = 40U; }, ADBHID_ERR_PARAM, "mouse.pan"},
            {[](O* o) { o->enable_wheel = 0U; }, ADBHID_ERR_PARAM, "mouse.disabled_fields"},
            {[](O* o) { o->enable_pan = 0U; }, ADBHID_ERR_PARAM, "mouse.disabled_fields"},
            {[](O* o) {
                 o->enable_wheel = 0U;
                 o->wheel = {};
                 o->enable_pan = 0U;
                 o->pan = {};
             },
             ADBHID_OK, nullptr},
            {[](O* o) { o->wheel = adbhid_integer_field_make(0, 127, 8U); }, ADBHID_ERR_PARAM,
             "mouse.scroll_range"},
            {[](O* o) { o->pan = adbhid_integer_field_make(-127, 0, 8U); }, ADBHID_ERR_PARAM,
             "mouse.scroll_range"},
            // Physical properties: a flag of exactly zero or one, canonical zero when disabled,
            // and ordered extents with a defined unit when enabled.
            {[](O* o) { o->x.physical.enabled = 2U; }, ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) { o->x.physical.unit = 0x11U; }, ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) { o->x.physical = kMillimetres; }, ADBHID_OK, nullptr},
            {[](O* o) {
                 o->x.physical = kMillimetres;
                 o->x.physical.maximum = 0;
             },
             ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) {
                 o->x.physical = kMillimetres;
                 o->x.physical.unit_exponent = -9;
             },
             ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) {
                 o->x.physical = kMillimetres;
                 o->x.physical.unit_exponent = 8;
             },
             ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) {
                 o->x.physical = kMillimetres;
                 o->x.physical.unit = 0U;
             },
             ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) {
                 o->x.physical = kMillimetres;
                 o->x.physical.unit = 0x15U; // system nibble 5 is reserved
             },
             ADBHID_ERR_PARAM, "mouse_options"},
            {[](O* o) {
                 o->x.physical = kMillimetres;
                 o->x.physical.unit = 0x10000011U;
             },
             ADBHID_ERR_PARAM, "mouse_options"},
            // The battery: a flag, a zero block while disabled, two distinct Report IDs and an
            // ordered nonnegative Strength range.
            {[](O* o) { o->enable_battery = 2U; }, ADBHID_ERR_PARAM, "mouse.enable_battery"},
            {[](O* o) { o->battery.strength.bit_width = 8U; }, ADBHID_ERR_PARAM, "mouse.battery"},
            {[](O* o) { o->battery.report_id.reserved8[2] = 1U; }, ADBHID_ERR_PARAM,
             "mouse.battery"},
            {[](O* o) {
                 o->enable_battery = 1U;
                 o->report_id = {1U, 1U, {}};
                 o->battery = battery(2U);
             },
             ADBHID_OK, nullptr},
            {[](O* o) {
                 o->enable_battery = 1U;
                 o->battery = battery(2U);
             },
             ADBHID_ERR_PARAM, "mouse.battery.report_id"},
            {[](O* o) {
                 o->enable_battery = 1U;
                 o->report_id = {1U, 2U, {}};
                 o->battery = battery(2U);
             },
             ADBHID_ERR_PARAM, "mouse.battery.report_id"},
            {[](O* o) {
                 o->enable_battery = 1U;
                 o->report_id = {1U, 1U, {}};
                 o->battery = battery(2U);
                 o->battery.report_id.enabled = 0U;
             },
             ADBHID_ERR_PARAM, "mouse.battery.report_id"},
            {[](O* o) {
                 o->enable_battery = 1U;
                 o->report_id = {1U, 1U, {}};
                 o->battery = battery(0U);
             },
             ADBHID_ERR_PARAM, "mouse.battery.report_id"},
            {[](O* o) {
                 o->enable_battery = 1U;
                 o->report_id = {1U, 1U, {}};
                 o->battery = battery(2U);
                 o->battery.strength = adbhid_integer_field_make(-1, 100, 8U);
             },
             ADBHID_ERR_PARAM, "mouse.battery.strength"},
            {[](O* o) {
                 o->enable_battery = 1U;
                 o->report_id = {1U, 1U, {}};
                 o->battery = battery(2U);
                 o->battery.strength = adbhid_integer_field_make(5, 5, 8U);
             },
             ADBHID_ERR_PARAM, "mouse.battery.strength"},
            {[](O* o) {
                 o->enable_battery = 1U;
                 o->report_id = {1U, 1U, {}};
                 o->battery = battery(2U);
                 o->battery.strength.bit_width = 0U;
             },
             ADBHID_ERR_PARAM, "mouse.battery.strength"},
        });
}

void test_keyboard_options() {
    adbhid_keyboard_options base;
    adbhid_keyboard_options_init(&base);
    using O = adbhid_keyboard_options;
    check_cases<O>(
        base, adbhid_spec_create_keyboard,
        {
            {[](O* o) { o->reserved = 1U; }, ADBHID_ERR_PARAM, "keyboard.reserved"},
            {[](O* o) {
                 o->report_id = {1U, 0U, {}};
             },
             ADBHID_ERR_PARAM, "keyboard.reserved"},
            {[](O* o) { o->usage_minimum = 0x03U; }, ADBHID_ERR_PARAM, "keyboard.usage_range"},
            {[](O* o) { o->usage_maximum = 0x03U; }, ADBHID_ERR_PARAM, "keyboard.usage_range"},
            {[](O* o) { o->usage_maximum = 0xE0U; }, ADBHID_ERR_PARAM, "keyboard.usage_range"},
            {[](O* o) {
                 o->usage_minimum = 0xE8U;
                 o->usage_maximum = 0xE9U;
             },
             ADBHID_OK, nullptr},
            {[](O* o) { o->enable_battery = 2U; }, ADBHID_ERR_PARAM, "keyboard.enable_battery"},
        });
}

constexpr std::array<std::uint16_t, 2U> kVolume{0xE9U, 0xEAU};
constexpr std::array<adbhid_usage_semantic, 2U> kRetrigger{ADBHID_USAGE_RETRIGGER,
                                                           ADBHID_USAGE_RETRIGGER};
constexpr std::array<const char*, 2U> kKeyEvents{"EV_KEY", "EV_KEY"};
constexpr std::array<const char*, 2U> kVolumeCodes{"KEY_VOLUMEUP", "KEY_VOLUMEDOWN"};

void test_toggle_options() {
    adbhid_toggle_options base;
    adbhid_toggle_options_init(&base);
    base.allowed_usages = kVolume.data();
    base.allowed_usage_count = kVolume.size();
    base.usage_semantics = kRetrigger.data();
    base.expected_linux_event_types = kKeyEvents.data();
    base.expected_linux_codes = kVolumeCodes.data();
    using O = adbhid_toggle_options;
    static constexpr std::array<std::uint16_t, 2U> duplicate{0xE9U, 0xE9U};
    static constexpr std::array<std::uint16_t, 2U> with_zero{0xE9U, 0U};
    static constexpr std::array<std::uint16_t, 2U> with_application{0xE9U, 0x01U};
    static constexpr std::array<const char*, 2U> empty_code{"KEY_VOLUMEUP", ""};
    static constexpr std::array<const char*, 2U> null_code{"KEY_VOLUMEUP", nullptr};
    static constexpr std::array<adbhid_usage_semantic, 2U> linear{ADBHID_USAGE_RETRIGGER,
                                                                  ADBHID_USAGE_LINEAR};
    static constexpr std::array<adbhid_usage_semantic, 2U> undefined{
        ADBHID_USAGE_RETRIGGER, static_cast<adbhid_usage_semantic>(99)};
    static constexpr std::array<std::uint16_t, 2U> camera{0x20U, 0x21U};
    static constexpr std::array<std::uint16_t, 2U> camera_other{0x20U, 0x22U};
    static constexpr std::array<adbhid_usage_semantic, 2U> one_shot{ADBHID_USAGE_ONE_SHOT,
                                                                    ADBHID_USAGE_ONE_SHOT};
    check_cases<O>(
        base, adbhid_spec_create_toggle,
        {
            {[](O* o) { o->reserved = 1U; }, ADBHID_ERR_PARAM, "toggle.reserved"},
            {[](O* o) { o->reserved16 = 1U; }, ADBHID_ERR_PARAM, "toggle.reserved"},
            {[](O* o) {
                 o->report_id = {1U, 0U, {}};
             },
             ADBHID_ERR_PARAM, "toggle.reserved"},
            {[](O* o) { o->application_page = 0U; }, ADBHID_ERR_UNSET_FIELD, "toggle.application"},
            {[](O* o) { o->application_usage = 0U; }, ADBHID_ERR_UNSET_FIELD, "toggle.application"},
            {[](O* o) { o->field_page = 0U; }, ADBHID_ERR_UNSET_FIELD, "toggle.application"},
            {[](O* o) { o->allowed_usages = nullptr; }, ADBHID_ERR_UNSET_FIELD,
             "toggle.allowed_usages"},
            {[](O* o) { o->allowed_usage_count = 0U; }, ADBHID_ERR_UNSET_FIELD,
             "toggle.allowed_usages"},
            {[](O* o) { o->usage_semantics = nullptr; }, ADBHID_ERR_UNSET_FIELD,
             "toggle.usage_semantics"},
            {[](O* o) { o->expected_linux_event_types = nullptr; }, ADBHID_ERR_UNSET_FIELD,
             "toggle.expected_linux_events"},
            {[](O* o) { o->expected_linux_codes = nullptr; }, ADBHID_ERR_UNSET_FIELD,
             "toggle.expected_linux_events"},
            {[](O* o) { o->allowed_usage_count = 65536U; }, ADBHID_ERR_OVERFLOW,
             "toggle.allowed_usage_count"},
            {[](O* o) { o->allowed_usages = with_zero.data(); }, ADBHID_ERR_PARAM,
             "toggle.allowed_usages"},
            {[](O* o) { o->expected_linux_codes = empty_code.data(); }, ADBHID_ERR_PARAM,
             "toggle.allowed_usages"},
            {[](O* o) { o->expected_linux_codes = null_code.data(); }, ADBHID_ERR_PARAM,
             "toggle.allowed_usages"},
            {[](O* o) { o->expected_linux_event_types = empty_code.data(); }, ADBHID_ERR_PARAM,
             "toggle.allowed_usages"},
            {[](O* o) { o->allowed_usages = duplicate.data(); }, ADBHID_ERR_PARAM,
             "toggle.allowed_usages"},
            {[](O* o) { o->allowed_usages = with_application.data(); }, ADBHID_ERR_PARAM,
             "toggle.allowed_usages"},
            {[](O* o) { o->usage_semantics = linear.data(); }, ADBHID_ERR_UNSUPPORTED,
             "toggle.usage_semantics"},
            {[](O* o) { o->usage_semantics = undefined.data(); }, ADBHID_ERR_PARAM,
             "toggle.usage_semantics"},
            // Camera Control has two Usages, both One Shot.
            {[](O* o) {
                 o->field_page = 0x90U;
                 o->allowed_usages = camera.data();
                 o->usage_semantics = one_shot.data();
             },
             ADBHID_OK, nullptr},
            {[](O* o) {
                 o->field_page = 0x90U;
                 o->allowed_usages = camera_other.data();
                 o->usage_semantics = one_shot.data();
             },
             ADBHID_ERR_PARAM, "toggle.allowed_usages"},
            {[](O* o) {
                 o->field_page = 0x90U;
                 o->allowed_usages = camera.data();
             },
             ADBHID_ERR_UNSUPPORTED, "toggle.usage_semantics"},
            {[](O* o) { o->enable_battery = 1U; }, ADBHID_ERR_PARAM, "toggle.battery.report_id"},
        });
}

// Axes the gamepad tests edit in place; each case starts from a copy.
struct Axes {
    std::array<adbhid_gamepad_axis_option, 4U> values{{
        {ADBHID_AXIS_X, 0x01U, 0x30U, {-127, 127, 8U, {}}, 0, "ABS_X", "AXIS_X"},
        {ADBHID_AXIS_Y, 0x01U, 0x31U, {-127, 127, 8U, {}}, 0, "ABS_Y", "AXIS_Y"},
        {ADBHID_AXIS_Z, 0x01U, 0x32U, {-127, 127, 8U, {}}, 0, "ABS_Z", "AXIS_Z"},
        {ADBHID_AXIS_RZ, 0x01U, 0x35U, {-127, 127, 8U, {}}, 0, "ABS_RZ", "AXIS_RZ"},
    }};
};

Axes g_axes{};

void test_gamepad_options() {
    adbhid_gamepad_options base;
    adbhid_gamepad_options_init(&base);
    base.axes = g_axes.values.data();
    using O = adbhid_gamepad_options;
    const auto with_axis = [](const std::size_t index,
                              const std::function<void(adbhid_gamepad_axis_option*)>& edit) {
        return [index, edit](O* o) {
            g_axes = Axes{};
            edit(&g_axes.values[index]);
            o->axes = g_axes.values.data();
        };
    };
    const auto role = [](const adbhid_axis_role value, const std::uint16_t page,
                         const std::uint16_t usage) {
        return [=](adbhid_gamepad_axis_option* axis) {
            axis->role = value;
            axis->usage_page = page;
            axis->usage = usage;
        };
    };
    check_cases<O>(
        base,
        [](const O* options, adbhid_spec** out) {
            const adbhid_result result = adbhid_spec_create_gamepad(options, out);
            g_axes = Axes{};
            return result;
        },
        {
            {[](O* o) { o->reserved = 1U; }, ADBHID_ERR_PARAM, "gamepad"},
            {[](O* o) { o->axes = nullptr; }, ADBHID_ERR_PARAM, "gamepad"},
            {[](O* o) { o->axis_count = 1U; }, ADBHID_ERR_PARAM, "gamepad"},
            {[](O* o) { o->button_count = 0U; }, ADBHID_ERR_PARAM, "gamepad"},
            {[](O* o) { o->button_count = 65536U; }, ADBHID_ERR_PARAM, "gamepad"},
            {[](O* o) { o->button_usage_minimum = 0U; }, ADBHID_ERR_PARAM, "gamepad"},
            {[](O* o) { o->dpad_representation = static_cast<adbhid_dpad_representation>(0); },
             ADBHID_ERR_PARAM, "gamepad"},
            {[](O* o) { o->axis_count = 65536U; }, ADBHID_ERR_OVERFLOW, "gamepad.axis_count"},
            {[](O* o) { o->button_usage_minimum = 65535U; }, ADBHID_ERR_OVERFLOW,
             "gamepad.button_usage_minimum"},
            {[](O* o) {
                 o->dpad_representation = ADBHID_DPAD_BUTTONS;
                 o->hat_logical_maximum = 0;
                 o->hat_bit_width = 0U;
                 o->button_count = 65533U;
             },
             ADBHID_ERR_OVERFLOW, "gamepad.button_count"},
            {with_axis(2U, role(static_cast<adbhid_axis_role>(0), 0x01U, 0x32U)), ADBHID_ERR_PARAM,
             "gamepad.axes.role"},
            {with_axis(2U, [](adbhid_gamepad_axis_option* axis) { axis->usage = 0x33U; }),
             ADBHID_ERR_PARAM, "gamepad.axes.role"},
            {with_axis(2U, role(ADBHID_AXIS_X, 0x01U, 0x30U)), ADBHID_ERR_PARAM,
             "gamepad.axes.role"},
            {with_axis(2U, role(ADBHID_AXIS_RX, 0x01U, 0x33U)), ADBHID_OK, nullptr},
            {with_axis(2U, role(ADBHID_AXIS_RY, 0x01U, 0x34U)), ADBHID_OK, nullptr},
            {with_axis(2U, role(ADBHID_AXIS_SLIDER, 0x01U, 0x36U)), ADBHID_OK, nullptr},
            {with_axis(2U, role(ADBHID_AXIS_DIAL, 0x01U, 0x37U)), ADBHID_OK, nullptr},
            {with_axis(2U, role(ADBHID_AXIS_WHEEL, 0x01U, 0x38U)), ADBHID_OK, nullptr},
            {with_axis(2U, role(ADBHID_AXIS_SIMULATION_STEERING, 0x02U, 0xC8U)), ADBHID_OK,
             nullptr},
            {with_axis(2U, role(ADBHID_AXIS_SIMULATION_RUDDER, 0x02U, 0xBAU)), ADBHID_OK, nullptr},
            {with_axis(2U,
                       [](adbhid_gamepad_axis_option* axis) {
                           axis->role = ADBHID_AXIS_SIMULATION_ACCELERATOR;
                           axis->usage_page = 0x02U;
                           axis->usage = 0xC4U;
                           axis->value = {0, 255, 8U, {}};
                       }),
             ADBHID_OK, nullptr},
            {with_axis(2U,
                       [](adbhid_gamepad_axis_option* axis) {
                           axis->role = ADBHID_AXIS_SIMULATION_BRAKE;
                           axis->usage_page = 0x02U;
                           axis->usage = 0xC5U;
                           axis->value = {0, 255, 8U, {}};
                       }),
             ADBHID_OK, nullptr},
            {with_axis(2U,
                       [](adbhid_gamepad_axis_option* axis) {
                           axis->role = ADBHID_AXIS_SIMULATION_THROTTLE;
                           axis->usage_page = 0x02U;
                           axis->usage = 0xBBU;
                       }),
             ADBHID_ERR_PARAM, "gamepad.axes.value"},
            {with_axis(2U,
                       [](adbhid_gamepad_axis_option* axis) {
                           axis->role = ADBHID_AXIS_SIMULATION_STEERING;
                           axis->usage_page = 0x02U;
                           axis->usage = 0xC8U;
                           axis->value = {0, 255, 8U, {}};
                       }),
             ADBHID_ERR_PARAM, "gamepad.axes.value"},
            {with_axis(2U, [](adbhid_gamepad_axis_option* axis) { axis->value.bit_width = 0U; }),
             ADBHID_ERR_UNSET_FIELD, "gamepad.axes"},
            {with_axis(2U, [](adbhid_gamepad_axis_option* axis) { axis->neutral_value = 200; }),
             ADBHID_ERR_UNSET_FIELD, "gamepad.axes"},
            {with_axis(2U, [](adbhid_gamepad_axis_option* axis) { axis->neutral_value = -200; }),
             ADBHID_ERR_UNSET_FIELD, "gamepad.axes"},
            {with_axis(2U,
                       [](adbhid_gamepad_axis_option* axis) { axis->expected_linux_code = ""; }),
             ADBHID_ERR_UNSET_FIELD, "gamepad.axes"},
            {with_axis(
                 2U,
                 [](adbhid_gamepad_axis_option* axis) { axis->expected_android_axis = nullptr; }),
             ADBHID_ERR_UNSET_FIELD, "gamepad.axes"},
            {with_axis(
                 2U, [](adbhid_gamepad_axis_option* axis) { axis->expected_linux_code = nullptr; }),
             ADBHID_ERR_UNSET_FIELD, "gamepad.axes"},
            {with_axis(2U,
                       [](adbhid_gamepad_axis_option* axis) { axis->expected_android_axis = ""; }),
             ADBHID_ERR_UNSET_FIELD, "gamepad.axes"},
            // X and Y must both be declared.
            {with_axis(0U, role(ADBHID_AXIS_RX, 0x01U, 0x33U)), ADBHID_ERR_PARAM, "gamepad.axes"},
            {with_axis(1U, role(ADBHID_AXIS_RY, 0x01U, 0x34U)), ADBHID_ERR_PARAM, "gamepad.axes"},
            {[](O* o) { o->hat_logical_maximum = 6; }, ADBHID_ERR_PARAM, "gamepad.hat"},
            {[](O* o) { o->hat_logical_minimum = 1; }, ADBHID_ERR_PARAM, "gamepad.hat"},
            {[](O* o) { o->hat_bit_width = 3U; }, ADBHID_ERR_PARAM, "gamepad.hat"},
            {[](O* o) { o->dpad_representation = ADBHID_DPAD_NONE; }, ADBHID_ERR_PARAM,
             "gamepad.hat"},
            {[](O* o) {
                 o->dpad_representation = ADBHID_DPAD_NONE;
                 o->hat_logical_maximum = 0;
                 o->hat_bit_width = 0U;
             },
             ADBHID_OK, nullptr},
            {[](O* o) {
                 o->dpad_representation = ADBHID_DPAD_BUTTONS;
                 o->hat_logical_maximum = 0;
                 o->hat_bit_width = 4U;
             },
             ADBHID_ERR_PARAM, "gamepad.hat"},
            {[](O* o) {
                 o->dpad_representation = ADBHID_DPAD_BUTTONS;
                 o->hat_logical_minimum = -1;
                 o->hat_logical_maximum = 0;
                 o->hat_bit_width = 0U;
             },
             ADBHID_ERR_PARAM, "gamepad.hat"},
            {[](O* o) { o->enable_battery = 1U; }, ADBHID_ERR_PARAM, "gamepad.battery.report_id"},
        });
    // Fewer than five buttons from Button 1 is not the Android A/B/X/Y layout.
    adbhid_gamepad_options few = base;
    few.button_count = 4U;
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_gamepad(&few, &spec) == ADBHID_OK);
    adbhid_capability_manifest manifest;
    adbhid_capability_manifest_init(&manifest);
    ADBHID_CHECK(adbhid_spec_manifest(spec, &manifest) == ADBHID_OK &&
                 manifest.android_status == ADBHID_ANDROID_CONDITIONAL);
    adbhid_spec_release(spec);
}

template <typename O> std::initializer_list<Case<O>> touch_cases(const char* prefix);

void test_touch_options() {
    adbhid_touchscreen_options base;
    adbhid_touchscreen_options_init(&base);
    using O = adbhid_touchscreen_options;
    const adbhid_integer_field pressure = adbhid_integer_field_make(0, 255, 8U);
    const adbhid_integer_field geometry = adbhid_integer_field_make(0, 4095, 12U);
    check_cases<O>(
        base, adbhid_spec_create_touchscreen,
        {
            {[](O* o) { o->reserved = 1U; }, ADBHID_ERR_PARAM, "touchscreen_options"},
            {[](O* o) {
                 o->report_id = {1U, 0U, {}};
             },
             ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->x = adbhid_integer_field_make(1, 100, 8U); }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->y = adbhid_integer_field_make(-100, -1, 8U); }, ADBHID_ERR_PARAM,
             nullptr},
            {[](O* o) { o->maximum_contacts = 0U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->maximum_contacts = 17U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->contacts_per_report = 0U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->contacts_per_report = 11U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->enable_pressure = 2U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->enable_width = 2U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->enable_height = 2U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->enable_azimuth = 2U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->enable_scan_time = 2U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->scan_time_unit_100us = 2U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->enable_contact_count_maximum_feature_declaration = 2U; },
             ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->enable_multi_packet_frames = 2U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->contact_id.bit_width = 0U; }, ADBHID_ERR_PARAM,
             "touchscreen.contact_fields"},
            {[](O* o) { o->contact_count.bit_width = 0U; }, ADBHID_ERR_PARAM,
             "touchscreen.contact_fields"},
            {[](O* o) { o->contact_count = adbhid_integer_field_make(1, 10, 4U); },
             ADBHID_ERR_PARAM, "touchscreen.contact_count"},
            {[](O* o) { o->contact_count = adbhid_integer_field_make(0, 9, 4U); }, ADBHID_ERR_PARAM,
             "touchscreen.contact_count"},
            {[](O* o) { o->contact_id = adbhid_integer_field_make(1, 15, 4U); }, ADBHID_ERR_PARAM,
             "touchscreen.contact_id"},
            {[](O* o) { o->contact_id = adbhid_integer_field_make(-8, -1, 4U); }, ADBHID_ERR_PARAM,
             "touchscreen.contact_id"},
            {[](O* o) { o->contact_id = adbhid_integer_field_make(0, 8, 4U); }, ADBHID_ERR_PARAM,
             "touchscreen.contact_id"},
            {[](O* o) { o->contacts_per_report = 5U; }, ADBHID_ERR_PARAM,
             "touchscreen.contacts_per_report"},
            {[](O* o) {
                 o->contacts_per_report = 5U;
                 o->enable_multi_packet_frames = 1U;
             },
             ADBHID_OK, nullptr},
            {[&](O* o) {
                 o->enable_pressure = 1U;
                 o->pressure = pressure;
             },
             ADBHID_OK, nullptr},
            {[](O* o) {
                 o->enable_pressure = 1U;
                 o->pressure = adbhid_integer_field_make(1, 255, 8U);
             },
             ADBHID_ERR_PARAM, "touchscreen.pressure"},
            {[](O* o) {
                 o->enable_pressure = 1U;
                 o->pressure = adbhid_integer_field_make(0, 0, 8U);
             },
             ADBHID_ERR_PARAM, "touchscreen.pressure"},
            {[](O* o) {
                 o->enable_pressure = 1U;
                 o->pressure = adbhid_integer_field_make(0, 255, 0U);
             },
             ADBHID_ERR_PARAM, "touchscreen.pressure"},
            {[&](O* o) { o->pressure = pressure; }, ADBHID_ERR_PARAM,
             "touchscreen.disabled_fields"},
            {[&](O* o) { o->width = geometry; }, ADBHID_ERR_PARAM, "touchscreen.disabled_fields"},
            {[&](O* o) { o->height = geometry; }, ADBHID_ERR_PARAM, "touchscreen.disabled_fields"},
            {[&](O* o) { o->azimuth = geometry; }, ADBHID_ERR_PARAM, "touchscreen.disabled_fields"},
            {[&](O* o) { o->scan_time = geometry; }, ADBHID_ERR_PARAM,
             "touchscreen.disabled_fields"},
            {[](O* o) { o->scan_time_unit_100us = 1U; }, ADBHID_ERR_PARAM,
             "touchscreen.disabled_fields"},
            {[&](O* o) {
                 o->enable_azimuth = 1U;
                 o->azimuth = geometry;
             },
             ADBHID_OK, nullptr},
            {[](O* o) {
                 o->enable_azimuth = 1U;
                 o->azimuth = adbhid_integer_field_make(-1, 359, 16U);
             },
             ADBHID_ERR_PARAM, "touchscreen.azimuth"},
            {[](O* o) {
                 o->enable_azimuth = 1U;
                 o->azimuth = adbhid_integer_field_make(0, 0, 16U);
             },
             ADBHID_ERR_PARAM, "touchscreen.azimuth"},
            {[](O* o) {
                 o->enable_azimuth = 1U;
                 o->azimuth = adbhid_integer_field_make(0, 359, 0U);
             },
             ADBHID_ERR_PARAM, "touchscreen.azimuth"},
            {[&](O* o) {
                 o->enable_width = 1U;
                 o->width = geometry;
                 o->enable_height = 1U;
                 o->height = geometry;
             },
             ADBHID_OK, nullptr},
            {[](O* o) {
                 o->enable_width = 1U;
                 o->width = adbhid_integer_field_make(0, 4095, 0U);
             },
             ADBHID_ERR_UNSET_FIELD, "touchscreen.width"},
            {[](O* o) {
                 o->enable_height = 1U;
                 o->height = adbhid_integer_field_make(0, 4095, 0U);
             },
             ADBHID_ERR_UNSET_FIELD, "touchscreen.height"},
            {[](O* o) {
                 o->enable_width = 1U;
                 o->width = adbhid_integer_field_make(1, 4095, 12U);
             },
             ADBHID_ERR_PARAM, "touchscreen.inactive_geometry"},
            {[](O* o) {
                 o->enable_height = 1U;
                 o->height = adbhid_integer_field_make(-10, -1, 8U);
             },
             ADBHID_ERR_PARAM, "touchscreen.inactive_geometry"},
            {[&](O* o) {
                 o->enable_width = 1U;
                 o->width = geometry;
                 o->width.physical = kMillimetres;
             },
             ADBHID_ERR_PARAM, "touchscreen.geometry_units"},
            {[&](O* o) {
                 o->enable_height = 1U;
                 o->height = geometry;
                 o->height.physical = kMillimetres;
             },
             ADBHID_ERR_PARAM, "touchscreen.geometry_units"},
            {[&](O* o) {
                 o->x.physical = kMillimetres;
                 o->enable_width = 1U;
                 o->width = geometry;
                 o->width.physical = kMillimetres;
                 o->width.physical.unit = 0x13U;
             },
             ADBHID_ERR_PARAM, "touchscreen.geometry_units"},
            {[](O* o) {
                 o->enable_scan_time = 1U;
                 o->scan_time = adbhid_integer_field_make(0, 65535, 16U);
                 o->scan_time_unit_100us = 1U;
             },
             ADBHID_OK, nullptr},
            {[](O* o) {
                 o->enable_scan_time = 1U;
                 o->scan_time = adbhid_integer_field_make(0, 65535, 16U);
             },
             ADBHID_ERR_PARAM, "touchscreen.scan_time"},
            {[](O* o) {
                 o->enable_scan_time = 1U;
                 o->scan_time = adbhid_integer_field_make(1, 65535, 16U);
                 o->scan_time_unit_100us = 1U;
             },
             ADBHID_ERR_PARAM, "touchscreen.scan_time"},
            {[](O* o) {
                 o->enable_scan_time = 1U;
                 o->scan_time = adbhid_integer_field_make(0, 0, 16U);
                 o->scan_time_unit_100us = 1U;
             },
             ADBHID_ERR_PARAM, "touchscreen.scan_time"},
            {[](O* o) {
                 o->enable_scan_time = 1U;
                 o->scan_time = adbhid_integer_field_make(0, 65535, 16U);
                 o->scan_time.physical = kMillimetres;
                 o->scan_time_unit_100us = 1U;
             },
             ADBHID_ERR_PARAM, "touchscreen.scan_time"},
            {[](O* o) {
                 o->enable_scan_time = 1U;
                 o->scan_time = adbhid_integer_field_make(0, 65535, 0U);
                 o->scan_time_unit_100us = 1U;
             },
             ADBHID_ERR_PARAM, "touchscreen.scan_time"},
            {[](O* o) { o->enable_contact_count_maximum_feature_declaration = 1U; }, ADBHID_OK,
             nullptr},
            {[](O* o) { o->enable_battery = 1U; }, ADBHID_ERR_PARAM,
             "touchscreen.battery.report_id"},
        });

    adbhid_touchpad_options pad;
    adbhid_touchpad_options_init(&pad);
    using P = adbhid_touchpad_options;
    check_cases<P>(
        pad, adbhid_spec_create_touchpad,
        {
            {[](P* o) { o->reserved = 1U; }, ADBHID_ERR_PARAM, "touchpad_options"},
            {[](P* o) { o->button_count = 65536U; }, ADBHID_ERR_OVERFLOW, "touchpad.button_count"},
            {[](P* o) { o->button_count = 0U; }, ADBHID_OK, nullptr},
            {[](P* o) { o->button_count = 3U; }, ADBHID_OK, nullptr},
            {[](P* o) { o->contact_count.bit_width = 0U; }, ADBHID_ERR_PARAM,
             "touchpad.contact_fields"},
            {[](P* o) { o->enable_battery = 1U; }, ADBHID_ERR_PARAM, "touchpad.battery.report_id"},
        });
}

void test_stylus_options() {
    adbhid_pen_options base;
    adbhid_pen_options_init(&base);
    using O = adbhid_pen_options;
    static constexpr std::array<std::uint16_t, 2U> both{0x44U, 0x5AU};
    static constexpr std::array<std::uint16_t, 2U> repeated{0x44U, 0x44U};
    static constexpr std::array<std::uint16_t, 1U> eraser{0x45U};
    const adbhid_integer_field tilt = adbhid_integer_field_make(-90, 90, 8U);
    check_cases<O>(
        base, adbhid_spec_create_pen,
        {
            {[](O* o) { o->reserved = 1U; }, ADBHID_ERR_PARAM, "pen_options"},
            {[](O* o) {
                 o->report_id = {1U, 0U, {}};
             },
             ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->x = adbhid_integer_field_make(1, 100, 8U); }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->y = adbhid_integer_field_make(-100, -1, 8U); }, ADBHID_ERR_PARAM,
             nullptr},
            {[](O* o) { o->enable_pressure = 2U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->enable_tilt = 2U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->enable_twist_target_specific = 2U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->enable_eraser = 2U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->enable_hover = 2U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->barrel_usage_count = 33U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->barrel_usages = nullptr; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->pressure = adbhid_integer_field_make(1, 4095, 12U); }, ADBHID_ERR_PARAM,
             nullptr},
            {[](O* o) { o->pressure = adbhid_integer_field_make(0, 0, 12U); }, ADBHID_ERR_PARAM,
             nullptr},
            {[](O* o) { o->pressure.bit_width = 0U; }, ADBHID_ERR_PARAM, nullptr},
            {[&](O* o) {
                 o->enable_tilt = 1U;
                 o->tilt_x = tilt;
                 o->tilt_y = tilt;
             },
             ADBHID_OK, nullptr},
            {[&](O* o) {
                 o->enable_tilt = 1U;
                 o->tilt_x = tilt;
             },
             ADBHID_ERR_PARAM, nullptr},
            {[&](O* o) {
                 o->enable_tilt = 1U;
                 o->tilt_y = tilt;
             },
             ADBHID_ERR_PARAM, nullptr},
            {[&](O* o) {
                 o->enable_twist_target_specific = 1U;
                 o->twist = adbhid_integer_field_make(0, 359, 16U);
             },
             ADBHID_OK, nullptr},
            {[](O* o) { o->enable_twist_target_specific = 1U; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) {
                 o->enable_pressure = 0U;
                 o->pressure = {};
                 o->enable_eraser = 1U;
                 o->barrel_usage_count = 0U;
                 o->barrel_usages = nullptr;
             },
             ADBHID_OK, nullptr},
            {[](O* o) { o->enable_pressure = 0U; }, ADBHID_ERR_PARAM, "pen.disabled_fields"},
            {[&](O* o) { o->tilt_x = tilt; }, ADBHID_ERR_PARAM, "pen.disabled_fields"},
            {[&](O* o) { o->tilt_y = tilt; }, ADBHID_ERR_PARAM, "pen.disabled_fields"},
            {[&](O* o) { o->twist = tilt; }, ADBHID_ERR_PARAM, "pen.disabled_fields"},
            {[](O* o) { o->barrel_usage_count = 0U; }, ADBHID_ERR_PARAM, "pen.disabled_fields"},
            {[](O* o) {
                 o->enable_tilt = 1U;
                 o->tilt_x = adbhid_integer_field_make(1, 90, 8U);
                 o->tilt_y = adbhid_integer_field_make(-90, 90, 8U);
             },
             ADBHID_ERR_PARAM, "pen.neutral_fields"},
            {[](O* o) {
                 o->enable_tilt = 1U;
                 o->tilt_x = adbhid_integer_field_make(-90, 90, 8U);
                 o->tilt_y = adbhid_integer_field_make(-90, -1, 8U);
             },
             ADBHID_ERR_PARAM, "pen.neutral_fields"},
            {[](O* o) {
                 o->enable_twist_target_specific = 1U;
                 o->twist = adbhid_integer_field_make(1, 359, 16U);
             },
             ADBHID_ERR_PARAM, "pen.neutral_fields"},
            {[](O* o) {
                 o->barrel_usages = both.data();
                 o->barrel_usage_count = both.size();
             },
             ADBHID_OK, nullptr},
            {[](O* o) {
                 o->barrel_usages = repeated.data();
                 o->barrel_usage_count = repeated.size();
             },
             ADBHID_ERR_PARAM, "pen.barrel_usages"},
            {[](O* o) { o->barrel_usages = eraser.data(); }, ADBHID_ERR_PARAM, "pen.barrel_usages"},
            {[](O* o) { o->enable_battery = 1U; }, ADBHID_ERR_PARAM, "pen.battery.report_id"},
        });

    adbhid_digitizer_options digitizer;
    adbhid_digitizer_options_init(&digitizer);
    using D = adbhid_digitizer_options;
    check_cases<D>(
        digitizer, adbhid_spec_create_digitizer,
        {
            {[](D* o) { o->reserved = 1U; }, ADBHID_ERR_PARAM, "digitizer_options"},
            {[](D* o) { o->enable_pressure = 0U; }, ADBHID_ERR_PARAM, "digitizer.disabled_fields"},
            {[](D* o) { o->barrel_usages = eraser.data(); }, ADBHID_ERR_PARAM,
             "digitizer.barrel_usages"},
            {[](D* o) { o->enable_battery = 1U; }, ADBHID_ERR_PARAM, "digitizer.battery.report_id"},
        });
    adbhid_capability_manifest manifest;
    adbhid_capability_manifest_init(&manifest);
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_digitizer(&digitizer, &spec) == ADBHID_OK &&
                 adbhid_spec_manifest(spec, &manifest) == ADBHID_OK &&
                 manifest.profile_kind == ADBHID_PROFILE_DIGITIZER &&
                 manifest.android_status == ADBHID_ANDROID_CONDITIONAL);
    adbhid_spec_release(spec);
}

void test_raw_options() {
    static constexpr std::array<std::uint8_t, 21U> descriptor{
        0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U, 0x85U, 0x01U, 0x15U, 0x00U, 0x25U,
        0x01U, 0x75U, 0x01U, 0x95U, 0x01U, 0x09U, 0x01U, 0x81U, 0x02U, 0xC0U};
    static constexpr adbhid_raw_report report{{1U, 1U, {}}, 2U};
    adbhid_raw_options base;
    adbhid_raw_options_init(&base);
    base.descriptor = descriptor.data();
    base.descriptor_length = descriptor.size();
    base.reports = &report;
    base.report_count = 1U;
    base.acknowledges_no_android_support = 1U;
    using O = adbhid_raw_options;
    static constexpr adbhid_raw_report wrong_length{{1U, 1U, {}}, 3U};
    // Eight LEDs and nothing else: no Input report, so no accepted-report table.
    static constexpr std::array<std::uint8_t, 19U> output_only{
        0x05U, 0x01U, 0x09U, 0x06U, 0xA1U, 0x01U, 0x15U, 0x00U, 0x25U, 0x01U,
        0x75U, 0x01U, 0x95U, 0x08U, 0x09U, 0x01U, 0x91U, 0x02U, 0xC0U};
    check_cases<O>(
        base, adbhid_spec_create_raw,
        {
            {[](O* o) { o->reserved = 1U; }, ADBHID_ERR_PARAM, "raw.options"},
            {[](O* o) { o->acknowledges_no_android_support = 0U; }, ADBHID_ERR_UNSUPPORTED,
             "raw.acknowledgements"},
            {[](O* o) { o->requires_output = 2U; }, ADBHID_ERR_PARAM, "raw.options"},
            {[](O* o) { o->requires_feature_response = 2U; }, ADBHID_ERR_PARAM, "raw.options"},
            // A flag the descriptor does not use is refused: each one says what the device needs.
            {[](O* o) { o->requires_output = 1U; }, ADBHID_ERR_PARAM, "raw.descriptor"},
            {[](O* o) { o->requires_feature_response = 1U; }, ADBHID_ERR_PARAM, "raw.descriptor"},
            {[](O* o) { o->reports = nullptr; }, ADBHID_ERR_UNSET_FIELD, "raw.reports"},
            {[](O* o) { o->report_count = 0U; }, ADBHID_ERR_PARAM, "raw.reports"},
            {[](O* o) { o->report_count = 257U; }, ADBHID_ERR_OVERFLOW, "raw.reports"},
            {[](O* o) { o->reports = &wrong_length; }, ADBHID_ERR_PARAM, nullptr},
            {[](O* o) { o->descriptor = nullptr; }, ADBHID_ERR_UNSET_FIELD, "raw.descriptor"},
            {[](O* o) {
                 o->descriptor = output_only.data();
                 o->descriptor_length = output_only.size();
                 o->reports = nullptr;
                 o->report_count = 0U;
                 o->requires_output = 1U;
             },
             ADBHID_OK, nullptr},
        });
}

void test_spec_handles() {
    adbhid_keyboard_options options;
    adbhid_keyboard_options_init(&options);
    adbhid_spec* spec = nullptr;
    ADBHID_CHECK(adbhid_spec_create_keyboard(&options, &spec) == ADBHID_OK);
    const std::uint8_t* bytes = reinterpret_cast<const std::uint8_t*>(&options);
    std::size_t length = 99U;
    ADBHID_CHECK(adbhid_spec_descriptor(nullptr, &bytes, &length) == ADBHID_ERR_PARAM &&
                 bytes == nullptr && length == 0U && field_is("spec"));
    ADBHID_CHECK(adbhid_spec_descriptor(spec, nullptr, &length) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_spec_descriptor(spec, &bytes, nullptr) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_spec_descriptor(spec, &bytes, &length) == ADBHID_OK && bytes != nullptr &&
                 length != 0U);
    adbhid_capability_manifest manifest;
    adbhid_capability_manifest_init(&manifest);
    ADBHID_CHECK(adbhid_spec_manifest(nullptr, &manifest) == ADBHID_ERR_PARAM);
    ADBHID_CHECK(adbhid_spec_manifest(spec, nullptr) == ADBHID_ERR_PARAM && field_is("manifest"));
    manifest.reserved = 1U;
    ADBHID_CHECK(adbhid_spec_manifest(spec, &manifest) == ADBHID_ERR_PARAM);
    manifest.reserved = 0U;
    manifest.struct_size = 4U;
    ADBHID_CHECK(adbhid_spec_manifest(spec, &manifest) == ADBHID_ERR_PARAM);

    // Reference counting: a null handle and a count that cannot grow are refused.
    adbhid_spec_retain(nullptr);
    ADBHID_CHECK(adbhid_last_error()->code == ADBHID_ERR_PARAM && field_is("spec.retain"));
    adbhid_spec_release(nullptr);
    ADBHID_CHECK(adbhid_last_error()->code == ADBHID_ERR_PARAM && field_is("spec.release"));
    adbhid_spec_retain(spec);
    ADBHID_CHECK(adbhid_last_error()->code == ADBHID_OK && spec->references.load() == 2U);
    adbhid_spec_release(spec);
    ADBHID_CHECK(spec->references.load() == 1U);
    spec->references.store(std::numeric_limits<std::uint32_t>::max());
    adbhid_spec_retain(spec);
    ADBHID_CHECK(adbhid_last_error()->code == ADBHID_ERR_OVERFLOW && field_is("spec.retain"));
    spec->references.store(1U);
    adbhid_spec_release(spec);
    ADBHID_CHECK(adbhid_last_error()->code == ADBHID_OK);
}

} // namespace

void test_spec_options() {
    test_mouse_options();
    test_keyboard_options();
    test_toggle_options();
    test_gamepad_options();
    test_touch_options();
    test_stylus_options();
    test_raw_options();
    test_spec_handles();
}
