/* SPDX-License-Identifier: MIT
 * The first ZMK scroll tick is 16 ms after key down. A shorter chord was
 * completely silent. Send its first detent now and account for the advance
 * in the existing signed accumulator. For 80 units/s the first scheduled
 * tick then accounts for ±1.28 ∓ 1, not an additional detent. No new timer.
 */
static void personal_scroll_start(const struct device *dev, int16_t dx, int16_t dy) {
    if (dev != DEVICE_DT_GET(DT_NODELABEL(msc))) {
        return;
    }
    struct behavior_input_two_axis_data *data = dev->data;
    const struct behavior_input_two_axis_config *cfg = dev->config;
    if (should_be_working(data) || cfg->delay_ms || cfg->acceleration_exponent ||
        cfg->trigger_period_ms != 16 || (!!dx == !!dy)) {
        return;
    }
    int v = dx ? dx : dy;
    if (v != 80 && v != -80) {
        return;
    }
    struct movement_state_1d *axis = dx ? &data->state.x : &data->state.y;
    int first = v > 0 ? 1 : -1;
    if (!input_report_rel(dev, dx ? cfg->x_code : cfg->y_code, first, true, K_NO_WAIT)) {
        axis->remainder = -first;
    }
}
