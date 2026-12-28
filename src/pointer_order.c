/* SPDX-License-Identifier: Apache-2.0
 * Callback traversal follows Zephyr 4.1 subsys/input/input.c
 * Copyright 2023 Google LLC
 *
 * On this central the four pointer devices are driven by system work items.
 * A separate, lower-priority input thread could dispatch MB1 up only after
 * the same macro had already released Ctrl, or both edges after Ctrl up.
 * Serialize these events with the keyboard at the source. Keep all normal
 * Zephyr and ZMK callbacks (including activity and the ball processor).
 * Never run a callback inline in interrupt context or on a small driver stack.
 */
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/iterable_sections.h>

int __real_input_report(const struct device *dev, uint8_t type, uint16_t code,
                        int32_t value, bool sync, k_timeout_t timeout);

int __wrap_input_report(const struct device *dev, uint8_t type, uint16_t code,
                        int32_t value, bool sync, k_timeout_t timeout) {
    if (k_is_in_isr() || k_current_get() != k_work_queue_thread_get(&k_sys_work_q) ||
        (dev != DEVICE_DT_GET(DT_NODELABEL(mkp)) && dev != DEVICE_DT_GET(DT_NODELABEL(msc)) &&
         dev != DEVICE_DT_GET(DT_NODELABEL(mmv)) && dev != DEVICE_DT_GET(DT_NODELABEL(trackball)))) {
        return __real_input_report(dev, type, code, value, sync, timeout);
    }
    struct input_event event = {
        .dev = dev, .sync = sync, .type = type, .code = code, .value = value,
    };
    STRUCT_SECTION_FOREACH(input_callback, cb) {
        if (!cb->dev || cb->dev == dev) {
            cb->callback(&event, cb->user_data);
        }
    }
    return 0;
}
