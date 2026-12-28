/* SPDX-License-Identifier: MIT */
#define DT_DRV_COMPAT takatomo_host_key
#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/keymap.h>

/* Selection is based on the Windows overlay, not the highest active layer.
 * Save the down code so a profile change cannot change the matching up.
 * These zero-argument behaviors are each assigned to one key on this layout.
 */
struct host_key_config {
    uint32_t mac_code;
    uint32_t win_code;
};
struct host_key_data {
    uint32_t code;
    uint32_t position;
};

static int host_press(struct zmk_behavior_binding *b, struct zmk_behavior_binding_event ev) {
    const struct device *dev = zmk_behavior_get_binding(b->behavior_dev);
    const struct host_key_config *cfg = dev->config;
    struct host_key_data *data = dev->data;
    if (data->code) {
        return ZMK_BEHAVIOR_OPAQUE;
    }
    data->code = zmk_keymap_layer_active(1) ? cfg->win_code : cfg->mac_code;
    data->position = ev.position;
    return raise_zmk_keycode_state_changed(
        zmk_keycode_state_changed_from_encoded(data->code, true, ev.timestamp));
}

static int host_release(struct zmk_behavior_binding *b, struct zmk_behavior_binding_event ev) {
    const struct device *dev = zmk_behavior_get_binding(b->behavior_dev);
    struct host_key_data *data = dev->data;
    if (!data->code || data->position != ev.position) {
        return ZMK_BEHAVIOR_OPAQUE;
    }
    uint32_t code = data->code;
    data->code = 0;
    return raise_zmk_keycode_state_changed(
        zmk_keycode_state_changed_from_encoded(code, false, ev.timestamp));
}

static const struct behavior_driver_api host_key_api = {
    .binding_pressed = host_press,
    .binding_released = host_release,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .get_parameter_metadata = zmk_behavior_get_empty_param_metadata,
#endif
};

#define HOST_KEY(n)                                                                                \
    static const struct host_key_config host_key_cfg_##n = {                                       \
        .mac_code = DT_INST_PROP(n, mac_code), .win_code = DT_INST_PROP(n, win_code)};             \
    static struct host_key_data host_key_data_##n;                                                 \
    BEHAVIOR_DT_INST_DEFINE(n, NULL, NULL, &host_key_data_##n, &host_key_cfg_##n, POST_KERNEL,    \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &host_key_api);
DT_INST_FOREACH_STATUS_OKAY(HOST_KEY)
