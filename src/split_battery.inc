/* SPDX-License-Identifier: MIT
 *
 * ZMK 603bc3c の split/bluetooth/central.c から取り込む。
 * 検索の失敗を符号付きのまま判定し、左手以外はキューへ入れない。
 * https://github.com/zmkfirmware/zmk/issues/3522
 */
static void queue_split_battery(struct bt_conn *conn, uint8_t level) {
    if (!conn) {
        return;
    }
    int source = peripheral_slot_index_for_conn(conn);
    if (source < 0 || source >= ZMK_SPLIT_BLE_PERIPHERAL_COUNT) {
        return;
    }
    struct peripheral_event_wrapper ev = {
        .source = (uint8_t)source,
        .event = {.type = ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_BATTERY_EVENT,
                  .data = {.battery_event = {.level = level}}},
    };
    k_msgq_put(&peripheral_event_msgq, &ev, K_NO_WAIT);
    k_work_submit(&peripheral_event_work);
}
