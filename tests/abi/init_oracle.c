// SPDX-License-Identifier: MIT
// Copyright (c) 2026 libadbhid contributors
/* Prints, for every option structure, the bytes the static inline adbhid_*_init function leaves.
 * The foreign-binding tests compare their own initial values with these (pointer fields excepted).
 */
#include "adbhid.h"

#include <stdio.h>

#define DUMP(name)                                                                                 \
    do {                                                                                           \
        adbhid_##name value;                                                                       \
        const unsigned char* bytes = (const unsigned char*)&value;                                 \
        adbhid_##name##_init(&value);                                                              \
        printf("%s=", #name);                                                                      \
        for (size_t i = 0; i < sizeof(value); ++i)                                                 \
            printf("%02x", (unsigned)bytes[i]);                                                    \
        printf("\n");                                                                              \
    } while (0)

int main(void) {
    DUMP(context_options);
    DUMP(device_options);
    DUMP(node_placement);
    DUMP(commit_timeouts);
    DUMP(keyboard_options);
    DUMP(mouse_options);
    DUMP(toggle_options);
    DUMP(gamepad_options);
    DUMP(touchscreen_options);
    DUMP(touchpad_options);
    DUMP(pen_options);
    DUMP(digitizer_options);
    DUMP(raw_options);

    /* What the pointer fields of the gamepad and pen initializers point at. */
    {
        adbhid_gamepad_options gamepad;
        adbhid_pen_options pen;
        adbhid_gamepad_options_init(&gamepad);
        adbhid_pen_options_init(&pen);
        for (size_t i = 0; i < gamepad.axis_count; ++i) {
            const adbhid_gamepad_axis_option* axis = &gamepad.axes[i];
            printf("gamepad_axis%zu=%d,%u,%u,%d,%d,%u,%d,%s,%s\n", i, (int)axis->role,
                   (unsigned)axis->usage_page, (unsigned)axis->usage,
                   (int)axis->value.logical_minimum, (int)axis->value.logical_maximum,
                   (unsigned)axis->value.bit_width, (int)axis->neutral_value,
                   axis->expected_linux_code, axis->expected_android_axis);
        }
        printf("pen_barrel=%zu,%u\n", pen.barrel_usage_count, (unsigned)pen.barrel_usages[0]);
    }
    return 0;
}
