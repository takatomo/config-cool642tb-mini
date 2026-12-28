/* SPDX-License-Identifier: MIT
 * Included in the pinned ZMK tap-dance source, after press/release helpers.
 * This keyboard uses ordinary ZMK tap dances (including J+K as a virtual key).
 */
#include <string.h>
#include "tap_order.h"

/* A key at the same physical position after leaving Symbols can now be a
 * different behavior. Resolve the top non-transparent binding as keymap.c
 * does, without invoking it. The actual key press still goes to keymap.c. */
static bool personal_same_dance(const struct active_tap_dance *td) {
    if (td->position >= ZMK_KEYMAP_LEN) {
        return true;
    }
    for (int i = ZMK_KEYMAP_LAYERS_LEN - 1; i >= 0; --i) {
        zmk_keymap_layer_id_t id = zmk_keymap_layer_index_to_id(i);
        if (id == ZMK_KEYMAP_LAYER_ID_INVAL || !zmk_keymap_layer_active(id)) {
            continue;
        }
        const struct zmk_behavior_binding *b = zmk_keymap_get_layer_binding_at_idx(id, td->position);
        if (!b || !b->behavior_dev || !b->behavior_dev[0] ||
            !strcmp(b->behavior_dev, "transparent")) {
            continue;
        }
        const struct device *dev = zmk_behavior_get_binding(b->behavior_dev);
        return dev && dev->config == td->config;
    }
    return false;
}

/* A second physical tap can be in the combo buffer when the first timer
 * would fire. Wait only until that specific candidate expires. Do not
 * extend the virtual J+K deadline or the time allowed to start a tap. */
void personal_pending_tap(uint32_t position, int64_t press, int64_t deadline) {
    if (position >= ZMK_KEYMAP_LEN || deadline <= press || deadline - press > 100) {
        return;
    }
    struct active_tap_dance *td = find_tap_dance(position);
    if (!td || td->is_pressed || td->tap_dance_decided || press >= td->release_at ||
        deadline < td->release_at || !personal_same_dance(td)) {
        return;
    }
    int64_t remaining = deadline + 1 - k_uptime_get();
    if (remaining > 0) {
        k_work_reschedule(&td->release_timer, K_MSEC(remaining));
    }
}

/* A completed combo bypasses the physical-position tap-dance listener.
 * Commit earlier input BEFORE clicking, setting a modifier or changing layer.
 * A repeated J+K must still advance the same virtual dance. */
void personal_before_chord(uint32_t position, int64_t timestamp) {
    for (int i = 0; i < ZMK_BHV_TAP_DANCE_MAX_HELD; i++) {
        struct active_tap_dance *td = &active_tap_dances[i];
        if (td->position == ZMK_BHV_TAP_DANCE_POSITION_FREE || td->position == position ||
            td->timer_cancelled || td->tap_dance_decided) {
            continue;
        }
        stop_timer(td);
        press_tap_dance_behavior(td, timestamp);
        if (!td->is_pressed) {
            release_tap_dance_behavior(td, timestamp);
        }
    }
}
