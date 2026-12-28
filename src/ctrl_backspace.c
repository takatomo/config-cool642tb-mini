/* SPDX-License-Identifier: MIT */
#define DT_DRV_COMPAT takatomo_plain_backspace
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <dt-bindings/zmk/keys.h>
#include <dt-bindings/zmk/modifiers.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/hid.h>
#include "tap_order.h"

/* Only the Windows Ctrl+H branch uses this action. H may repeat normally,
 * but as soon as another key is pressed, end the unmodified Backspace
 * before handling that key. Never turn a held Backspace into Ctrl+Backspace.
 * Only the central key-processing workqueue mutates this state. */
static bool active;
static uint32_t origin;

static int finish(int64_t timestamp) {
    active = false;
    zmk_hid_masked_modifiers_clear();
    return raise_zmk_keycode_state_changed(
        zmk_keycode_state_changed_from_encoded(BACKSPACE, false, timestamp));
}

void personal_interrupt_backspace(uint32_t position, int64_t timestamp) {
    if (active && origin != position) {
        finish(timestamp);
    }
}

static int down(struct zmk_behavior_binding *b, struct zmk_behavior_binding_event ev) {
    if (active) {
        return ZMK_BEHAVIOR_OPAQUE;
    }
    active = true;
    origin = ev.position;
    zmk_hid_masked_modifiers_set(MOD_LCTL | MOD_RCTL);
    return raise_zmk_keycode_state_changed(
        zmk_keycode_state_changed_from_encoded(BACKSPACE, true, ev.timestamp));
}

static int up(struct zmk_behavior_binding *b, struct zmk_behavior_binding_event ev) {
    return active && origin == ev.position ? finish(ev.timestamp) : ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api plain_backspace_api = {
    .binding_pressed = down,
    .binding_released = up,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .get_parameter_metadata = zmk_behavior_get_empty_param_metadata,
#endif
};
BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL,
                        CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &plain_backspace_api);
