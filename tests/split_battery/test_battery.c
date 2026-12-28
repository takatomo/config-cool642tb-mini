/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_BATTERY_EVENT 1
#define IS_ENABLED(x) (x)
#define CONFIG_ZMK_SPLIT_BLE_CENTRAL_BATTERY_LEVEL_FETCHING 1
#define CONFIG_ZMK_INPUT_SPLIT 1
#define K_NO_WAIT 0
#define BT_ADDR_LE_STR_LEN 4
#define LOG_DBG(...) ((void)0)
#define LOG_WRN(...) ((void)0)
#define LOG_ERR(...) ((void)0)
#define BT_GATT_ITER_STOP 0
#define BT_GATT_ITER_CONTINUE 1
#define bt_conn_get_dst(c) (c)
#define bt_addr_le_to_str(c, a, n) ((a)[0] = 0)

struct bt_conn { int slot; };
struct bt_gatt_subscribe_params { unsigned value_handle; };
struct bt_gatt_read_params { unsigned unused; };
struct peripheral_slot { unsigned unused; };
static struct peripheral_slot slot;
static int release_before_queue;
static struct peripheral_slot *peripheral_slot_for_conn(struct bt_conn *conn) {
    if (conn->slot < 0 || conn->slot >= ZMK_SPLIT_BLE_PERIPHERAL_COUNT) return NULL;
    if (release_before_queue) conn->slot = -EINVAL;
    return &slot;
}
struct test_event {
    int type;
    struct { struct { uint8_t level; } battery_event; } data;
};
struct peripheral_event_wrapper { uint8_t source; struct test_event event; };
struct zmk_peripheral_battery_state_changed { uint8_t source, state_of_charge; };

static uint8_t peripheral_battery_levels[ZMK_SPLIT_BLE_PERIPHERAL_COUNT];
static struct peripheral_event_wrapper pending;
static int sent, delivered, scheduled, released, rescanned, notified, cleared;
static int peripheral_event_msgq, peripheral_event_work, notify_status_work;

static int peripheral_slot_index_for_conn(struct bt_conn *conn) { return conn->slot; }
static void release_peripheral_input_subs(struct bt_conn *conn) { cleared++; }
static int release_peripheral_slot_for_conn(struct bt_conn *conn) {
    released++;
    if (conn->slot < 0 || conn->slot >= ZMK_SPLIT_BLE_PERIPHERAL_COUNT) return -EINVAL;
    conn->slot = -EINVAL;
    return 0;
}
static int start_scanning(void) { rescanned++; return 0; }
static int k_msgq_put(int *q, struct peripheral_event_wrapper *event, int timeout) {
    assert(q == &peripheral_event_msgq && timeout == K_NO_WAIT);
    pending = *event;
    sent++;
    return 0;
}
static int k_work_submit(int *work) {
    assert(work == &notify_status_work || work == &peripheral_event_work);
    if (work == &notify_status_work) notified++;
    else scheduled++;
    return 0;
}
static int raise_zmk_peripheral_battery_state_changed(
    struct zmk_peripheral_battery_state_changed ev) {
    assert(ev.source < ARRAY_SIZE(peripheral_battery_levels));
    assert(peripheral_battery_levels[ev.source] == ev.state_of_charge);
    delivered++;
    return 0;
}

#include "split_battery.inc"
#include "generated.h"

int main(void) {
    struct bt_conn host = {-EINVAL};
    queue_split_battery(NULL, 0);
    split_central_disconnected(&host, 0);
    assert(!sent && !scheduled && !delivered);
    assert(cleared == 1 && released == 1 && notified == 1 && rescanned == 1);
    struct bt_gatt_subscribe_params sub = {.value_handle = 15};
    struct bt_gatt_read_params read = {0};
    struct bt_conn peripheral = {0};
    uint8_t pct = 84;
    assert(split_central_battery_level_notify_func(&peripheral, &sub, &pct, 1) == 1);
    assert(sent == 1 && scheduled == 1 && pending.source == 0);
    assert(!receive_battery(0, pending.event) && peripheral_battery_levels[0] == 84);
    pct = 42;
    assert(split_central_battery_level_read_func(&peripheral, 0, &read, &pct, 1) == 1);
    assert(sent == 2 && scheduled == 2 && pending.source == 0);
    assert(!receive_battery(0, pending.event) && peripheral_battery_levels[0] == 42);
    split_central_battery_level_notify_func(&host, &sub, &pct, 1);
    split_central_battery_level_read_func(&host, 0, &read, &pct, 1);
    split_central_battery_level_notify_func(&peripheral, &sub, &pct, 0);
    split_central_battery_level_read_func(&peripheral, 1, &read, &pct, 1);
    assert(!split_central_battery_level_notify_func(&peripheral, &sub, NULL, 0));
    assert(!sub.value_handle);
    assert(!split_central_battery_level_read_func(&peripheral, 0, &read, NULL, 0));
    release_before_queue = 1;
    split_central_battery_level_notify_func(&peripheral, &sub, &pct, 1);
    peripheral.slot = 0;
    split_central_battery_level_read_func(&peripheral, 0, &read, &pct, 1);
    assert(sent == 2 && scheduled == 2);
    for (int i = -256; i <= 256; ++i) {
        int before = sent;
        struct bt_conn conn = {i};
        queue_split_battery(&conn, 89);
        if (i >= 0 && i < ZMK_SPLIT_BLE_PERIPHERAL_COUNT) {
            assert(sent == before + 1 && pending.source == i);
            assert(pending.event.data.battery_event.level == 89);
        } else {
            assert(sent == before);
        }
        assert(sent == scheduled);
    }
    for (int i = 0; i < 256; i++) {
        int before = delivered;
        uint8_t saved[sizeof(peripheral_battery_levels)];
        memcpy(saved, peripheral_battery_levels, sizeof(saved));
        int rc = receive_battery((uint8_t)i, pending.event);
        if (i < ZMK_SPLIT_BLE_PERIPHERAL_COUNT) {
            assert(!rc && delivered == before + 1 && peripheral_battery_levels[i] == 89);
        } else {
            assert(rc == -EINVAL && before == delivered);
            assert(!memcmp(saved, peripheral_battery_levels, sizeof(saved)));
        }
    }
    struct bt_conn left = {0};
    int before = sent;
    split_central_disconnected(&left, 0);
    assert(left.slot == -EINVAL && sent == before + 1 && scheduled == sent && pending.source == 0);
    assert(!receive_battery(pending.source, pending.event) && peripheral_battery_levels[0] == 0);
    assert(cleared == 2 && released == 2 && notified == 2 && rescanned == 2);
    printf("OK: %d slot(s), 513 sender and 256 receiver IDs, notify/read/unsubscribe, "
           "host/left disconnect and rescan\n",
           ZMK_SPLIT_BLE_PERIPHERAL_COUNT);
}
