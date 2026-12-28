/* SPDX-License-Identifier: MIT
 *
 * cool642tb-mini の右手用。USB の有無で無線の基準クロックの
 * 動かし方が変わらないように、Zephyr の共用管理機構へ別途1件要求する。
 * USB や Bluetooth が管理する要求には手を触れない。
 */
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/onoff.h>
#include <zephyr/drivers/clock_control/nrf_clock_control.h>
#include <zephyr/bluetooth/conn.h>
#include <hal/nrf_clock.h>
#include <hal/nrf_power.h>
#include <zmk/event_manager.h>
#include <zmk/events/usb_conn_state_changed.h>
#include <zmk/endpoints.h>
#include "radio_guard.h"

BUILD_ASSERT(IS_ENABLED(CONFIG_SOC_NRF52840) && IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL));

static struct onoff_client client;
static int request_status = -ENODEV;
static uint32_t boot_reason;
static uint8_t boot_streak;
static int prior_fault = -1;
/* 起動し直した場合だけ残り得る。電源断での保持は前提にしない。 */
volatile uint32_t __noinit radio_fault_word;

/* 接続状態の変化だけを RAM に残す。キー・ポインター、アドレス、鍵は読まない。 */
struct transition {
    uint32_t ms;
    char type;
    uint8_t side;
    uint8_t value;
    uint8_t detail;
    uint8_t usb;
    uint8_t hf;
};
static struct transition history[16];
static struct transition first_battery_failure;
static uint8_t next, count;
static struct k_spinlock history_lock;

static bool hfxo_active(void) {
    return nrf_clock_hf_is_running(NRF_CLOCK, NRF_CLOCK_HFCLK_HIGH_ACCURACY);
}

static bool vbus_present(void) {
    return nrf_power_usbregstatus_vbusdet_get(NRF_POWER);
}

static void note(char type, uint8_t side, uint8_t value, uint8_t detail) {
    k_spinlock_key_t key = k_spin_lock(&history_lock);
    history[next] = (struct transition){
        .ms = k_uptime_get_32(), .type = type, .side = side,
        .value = value, .detail = detail, .usb = vbus_present(), .hf = hfxo_active(),
    };
    if (!first_battery_failure.type && !history[next].usb && side == 1 &&
        (type == 'D' || (type == 'C' && value) ||
         (type == 'S' && (detail || value < BT_SECURITY_L2)))) {
        first_battery_failure = history[next];
    }
    next = (next + 1) % ARRAY_SIZE(history);
    if (count < ARRAY_SIZE(history)) {
        count++;
    }
    k_spin_unlock(&history_lock, key);
}

static int radio_init(void) {
    boot_reason = nrf_power_resetreas_get(NRF_POWER);
    uint32_t retained = nrf_power_gpregret_get(NRF_POWER, 1);
    uint32_t prev = radio_fault_word;
    radio_fault_word = 0;
    if (retained >= 0xa1 && retained <= 0xa5) {
        boot_streak = retained & 15;
        if (prev == RADIO_FAULT_ENCODE(prev)) {
            prior_fault = (int)(prev & 255);
        }
    }

    struct onoff_manager *mgr = z_nrf_clock_control_get_onoff(CLOCK_CONTROL_NRF_SUBSYS_HF);
    if (mgr) {
        /* 完了状態は USB から問い合わせた時だけ読む。ここで待たない。 */
        sys_notify_init_spinwait(&client.notify);
        request_status = onoff_request(mgr, &client);
    }
    note('B', 0, boot_streak, 0);
    return 0;
}

/* ドライバーは PRE_KERNEL_1 で初期化済み。BLE、USB の初期化より前に要求。 */
SYS_INIT(radio_init, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);

static uint8_t peer_side(struct bt_conn *conn) {
    struct bt_conn_info info;
    if (bt_conn_get_info(conn, &info)) {
        return 0;
    }
    return info.role == BT_CONN_ROLE_PERIPHERAL ? 1 : 2;
}

static void on_connect(struct bt_conn *conn, uint8_t error) {
    note('C', peer_side(conn), error, 0);
}
static void on_disconnect(struct bt_conn *conn, uint8_t reason) {
    note('D', peer_side(conn), reason, bt_conn_get_security(conn));
}
static void on_security(struct bt_conn *conn, bt_security_t level, enum bt_security_err error) {
    note('S', peer_side(conn), level, error);
}
static void on_interval(struct bt_conn *conn, uint16_t interval, uint16_t latency, uint16_t timeout) {
    ARG_UNUSED(timeout);
    note('I', peer_side(conn), MIN(interval, 255), MIN(latency, 255));
}
BT_CONN_CB_DEFINE(radio_guard_conn) = {
    .connected = on_connect, .disconnected = on_disconnect,
    .security_changed = on_security, .le_param_updated = on_interval,
};

static int on_usb(const zmk_event_t *event) {
    const struct zmk_usb_conn_state_changed *ev = as_zmk_usb_conn_state_changed(event);
    if (ev) {
        note('U', 0, ev->conn_state, 0);
    }
    return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(radio_guard_usb, on_usb);
ZMK_SUBSCRIPTION(radio_guard_usb, zmk_usb_conn_state_changed);

/* USB 読み取り専用。radio は状態、radio 0 〜 radio f は新しい順の詳細。 */
void radio_guard_read(const char *cmd, char *out, size_t size) {
    if (!strcmp(cmd, "radio")) {
        int result = request_status;
        if (request_status >= 0 && sys_notify_fetch_result(&client.notify, &result)) {
            result = -EAGAIN;
        }
        k_spinlock_key_t key = k_spin_lock(&history_lock);
        int entries = count;
        k_spin_unlock(&history_lock, key);
        snprintf(out, size, "ok radio 1 %d %d %d %d %u %d %d %u %d %d",
                 request_status, result, (int)hfxo_active(), (int)vbus_present(),
                 (unsigned)boot_reason, boot_streak, prior_fault, (unsigned)k_uptime_get_32(),
                 entries, (int)zmk_endpoint_get_selected().transport);
        return;
    }
    const char *digits = "0123456789abcdef";
    const char *p = strlen(cmd) == 7 && !strncmp(cmd, "radio ", 6) ? strchr(digits, cmd[6]) : NULL;
    int age = p ? (int)(p - digits) : -1;
    struct transition t = {0};
    k_spinlock_key_t key = k_spin_lock(&history_lock);
    if (age >= 0 && age < count) {
        t = history[(next + ARRAY_SIZE(history) - 1 - age) % ARRAY_SIZE(history)];
    } else if (!strcmp(cmd, "radio first")) {
        t = first_battery_failure;
    }
    k_spin_unlock(&history_lock, key);
    if (!t.type) {
        snprintf(out, size, "err radio");
        return;
    }
    snprintf(out, size, "ok radio event %u %c %d %d %d %d %d", (unsigned)t.ms, t.type, t.side,
             t.value, t.detail, t.usb, t.hf);
}
