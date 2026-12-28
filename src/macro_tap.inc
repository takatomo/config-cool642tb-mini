/* SPDX-License-Identifier: MIT
 * Included in the pinned ZMK macro source. Send zero-delay keyboard
 * operations directly so subsequent keys cannot overtake them.
 */
#include <dt-bindings/zmk/keys.h>
#include <zmk/hid.h>

static bool personal_direct_key(const struct behavior_macro_trigger_state *state,
                                struct zmk_behavior_binding *key,
                                const struct zmk_behavior_binding *macro,
                                const struct zmk_behavior_binding_event *event) {
    if (state->tap_ms || state->wait_ms || !key->behavior_dev ||
        zmk_behavior_get_binding(key->behavior_dev) != DEVICE_DT_GET(DT_NODELABEL(kp))) {
        return false;
    }
    if (state->mode != MACRO_MODE_TAP) {
        /* Mouse chords keep modifier and button in the same behavior queue. */
        if (!macro->behavior_dev ||
            zmk_behavior_get_binding(macro->behavior_dev) != DEVICE_DT_GET(DT_NODELABEL(both_command))) {
            return false;
        }
        zmk_behavior_invoke_binding(key, *event, state->mode == MACRO_MODE_PRESS);
        return true;
    }
    /* Direct Ctrl+Q/C keeps the real Ctrl on the next overlapping key.
     * Mask only the Eisu down event. Its up carries any still-held mods.
     * This also suppresses Shift pressed between Q/C down and up. */
    bool plain = key->param1 == LANG2;
    if (plain) {
        zmk_hid_masked_modifiers_set(0xff);
    }
    zmk_behavior_invoke_binding(key, *event, true);
    if (plain) {
        zmk_hid_masked_modifiers_clear();
    }
    zmk_behavior_invoke_binding(key, *event, false);
    return true;
}
