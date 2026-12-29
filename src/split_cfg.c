/*
 * nakano 設定モジュール：左右で共通の設定（電池の計算のしかた・起動時の LED）
 *
 * 設定アプリは右手とだけ通信するので、左手の分は右手から送る。
 * 送り方は ZMK 本体の「behavior を相手側で動かす」仕組み（zmk_behavior_invoke_binding、
 * locality = EVENT_SOURCE）を使う。内部用の behavior「nkcfg」（param1 = 設定の番号、param2 = 値）を
 * 左手で動かすと、左手はその値を保存して使う。
 *
 * 右手が送るのは：
 *   - 左右がつながって、左手から最初の電池残量を受け取ったとき。RESEND_MS 後に、念のためもう 1 回
 *   - 設定アプリで設定が変わったとき
 * 左右がつながっていないときに送った分は ZMK が捨てる。次につながったときに送り直される。
 * もう 1 回送るのは、初めてペアリングした直後は、最初の分が届かないことがあるため（模擬で確認）。左手は、
 * 値が変わったときだけ保存するので、同じ値が何度届いても害はない。
 *
 * 右手ではさらに、PC に Bluetooth で知らせる電池残量を「右手だけ／左右の少ないほう／左右の平均」から
 * 選べるようにする（電池ドライバの nakano_battery_report_pct を上書き）。
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT nakano_behavior_split_cfg

#include <stdio.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/util.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/event_manager.h>

#include "split_cfg.h"
#include "batlog.h"
#include "../drivers/battery/nakano_battery.h"

#if IS_ENABLED(CONFIG_NAKANO_SETTINGS)
LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);
#include "cfg_settings.h"
#else
/* 左手など、設定モジュール本体（cfg_settings.c）がないとき */
LOG_MODULE_REGISTER(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);
#endif

#if IS_ENABLED(CONFIG_NAKANO_SETTINGS)
/* ---------------- 右手 ---------------- */

static const enum nakano_setting_id pcfg_ns[NPC_COUNT] = {
    [NPC_BAT_MODE] = NS_BAT_MODE, [NPC_BAT_MIN] = NS_BAT_MIN_MV, [NPC_BAT_MAX] = NS_BAT_MAX_MV,
    [NPC_BAT_AVG] = NS_BAT_AVG,   [NPC_LED] = NS_LED_BOOT,
};

int nakano_pcfg_get(enum nakano_pcfg k) { return nakano_setting_get(pcfg_ns[k]); }

#if IS_ENABLED(CONFIG_ZMK_SPLIT_BLE_CENTRAL_BATTERY_LEVEL_FETCHING)
#include <zmk/events/battery_state_changed.h>

static int peripheral_pct = -1;

int nakano_pcfg_peripheral_pct(void) { return peripheral_pct; }

/* 左手に1つずつ送る（ZMK の送信の待ち行列があふれないよう、少し間をあける） */
#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)
static void sync_step(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(sync_work, sync_step);
static int sync_next;
static int sync_rounds; /* あと何回、最初から送るか */
#define RESEND_MS 3000

void nakano_split_cfg_send(uint32_t p1, uint32_t p2) {
    struct zmk_behavior_binding binding = {
        .behavior_dev = DEVICE_DT_NAME(DT_DRV_INST(0)), .param1 = p1, .param2 = p2};
    struct zmk_behavior_binding_event event = {
        .position = 0,
        .timestamp = k_uptime_get(),
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
        .source = 0, /* 1つ目の周辺側（左手） */
#endif
    };
    zmk_behavior_invoke_binding(&binding, event, true);
}

static void sync_step(struct k_work *work) {
    if (sync_next >= NPC_COUNT) {
        if (--sync_rounds > 0) {
            sync_next = 0;
            k_work_schedule(&sync_work, K_MSEC(RESEND_MS));
        }
        return;
    }
    nakano_split_cfg_send(sync_next, nakano_pcfg_get(sync_next));
    sync_next++;
    k_work_schedule(&sync_work, K_MSEC(50));
}

static void sync_start(int rounds) {
    sync_next = 0;
    sync_rounds = rounds;
    k_work_reschedule(&sync_work, K_MSEC(100));
}
#else
static void sync_start(int rounds) {}
void nakano_split_cfg_send(uint32_t p1, uint32_t p2) {}
#endif

/* 左手がつながっているか。ZMK は、左手が切れたときにも「残量 0%」というお知らせを流す。これを本物の残量として扱うと、
 * 切れている間も左手を 0% と数え、次につながったときに設定を送り直さなくなる */
static bool left_linked;
bool nakano_pcfg_left_linked(void) { return left_linked; }

static int peripheral_battery_listener(const zmk_event_t *eh) {
    const struct zmk_peripheral_battery_state_changed *ev =
        as_zmk_peripheral_battery_state_changed(eh);
    if (ev && ev->source == 0 && left_linked) {
        bool first = peripheral_pct < 0;
        peripheral_pct = ev->state_of_charge;
        if (first) { /* つながって最初の通知 */
            sync_start(2);
        }
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(nakano_split_cfg, peripheral_battery_listener);
ZMK_SUBSCRIPTION(nakano_split_cfg, zmk_peripheral_battery_state_changed);

void nakano_pcfg_sync(void) { sync_start(1); }

#include <zephyr/bluetooth/conn.h>
static bool is_left(struct bt_conn *conn) { /* 右手から接続した相手（＝左手）か */
    struct bt_conn_info info;
    return bt_conn_get_info(conn, &info) == 0 && info.role == BT_CONN_ROLE_CENTRAL;
}
static void on_connected(struct bt_conn *conn, uint8_t err) {
    if (!err && is_left(conn)) {
        left_linked = true;
    }
}
static void on_disconnected(struct bt_conn *conn, uint8_t reason) {
    if (is_left(conn)) {
        left_linked = false;
        peripheral_pct = -1;
    }
}
BT_CONN_CB_DEFINE(nakano_split_cfg_conn) = {.connected = on_connected, .disconnected = on_disconnected};

/* PC に知らせる残量：0 = 右手だけ、1 = 左右の少ないほう、2 = 左右の平均 */
uint8_t nakano_battery_report_pct(uint8_t own_pct) {
    if (peripheral_pct < 0) {
        return own_pct;
    }
    switch (nakano_setting_get(NS_BAT_REPORT)) {
    case 1:
        return MIN(own_pct, peripheral_pct);
    case 2:
        return (own_pct + peripheral_pct + 1) / 2;
    default:
        return own_pct;
    }
}
#else
int nakano_pcfg_peripheral_pct(void) { return -1; }
bool nakano_pcfg_left_linked(void) { return false; }
void nakano_split_cfg_send(uint32_t p1, uint32_t p2) {}
void nakano_pcfg_sync(void) {}
#endif

/* 電池・LED の設定が変わった（設定アプリから） */
void nakano_battery_settings_changed(void) {
#if DT_HAS_COMPAT_STATUS_OKAY(nakano_battery_voltage_divider)
    nakano_battery_recompute();
#endif
    nakano_pcfg_sync();
}

#else /* !CONFIG_NAKANO_SETTINGS */
/* ---------------- 左手（右手から送られた値を保存して使う） ---------------- */

/* 範囲と既定値（cfg_settings.c の bat.* / led.boot と同じ） */
static const struct {
    const char *key;
    int min, max, def;
} pcfg_defs[NPC_COUNT] = {
    [NPC_BAT_MODE] = {"bat.mode", 0, 2, 0},
    [NPC_BAT_MIN] = {"bat.min_mv", 1000, 4500, 1950},
    [NPC_BAT_MAX] = {"bat.max_mv", 1000, 4500, 2350},
    [NPC_BAT_AVG] = {"bat.avg", 1, 10, 5},
    [NPC_LED] = {"led.boot", 0, 2, 1},
};


static int pcfg_vals[NPC_COUNT] = {
    [NPC_BAT_MODE] = 0, [NPC_BAT_MIN] = 1950, [NPC_BAT_MAX] = 2350, [NPC_BAT_AVG] = 5, [NPC_LED] = 1,
};

int nakano_pcfg_get(enum nakano_pcfg k) { return pcfg_vals[k]; }
int nakano_pcfg_peripheral_pct(void) { return -1; }
void nakano_pcfg_sync(void) {}

static bool valid(int k, int v) {
    return k >= 0 && k < NPC_COUNT && v >= pcfg_defs[k].min && v <= pcfg_defs[k].max;
}

#if IS_ENABLED(CONFIG_SETTINGS)
static int pcfg_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    for (int k = 0; k < NPC_COUNT; k++) {
        if (!strcmp(name, pcfg_defs[k].key)) {
            int32_t v;
            if (len == sizeof(v) && read_cb(cb_arg, &v, sizeof(v)) == sizeof(v) && valid(k, v)) {
                pcfg_vals[k] = v;
            }
        }
    }
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(nakano_pcfg, "nakano/pc", NULL, pcfg_settings_set, NULL, NULL);
#endif

static void pcfg_set(int k, int v) {
    if (!valid(k, v) || pcfg_vals[k] == v) {
        return; /* つながるたびに同じ値が届くので、変わったときだけ保存する */
    }
    pcfg_vals[k] = v;
    LOG_INF("split cfg from central: %s = %d", pcfg_defs[k].key, v);
#if IS_ENABLED(CONFIG_SETTINGS)
    char key[32];
    snprintf(key, sizeof(key), "nakano/pc/%s", pcfg_defs[k].key);
    int32_t v32 = v;
    settings_save_one(key, &v32, sizeof(v32));
#endif
#if DT_HAS_COMPAT_STATUS_OKAY(nakano_battery_voltage_divider)
    nakano_battery_recompute();
#endif
}

#endif /* CONFIG_NAKANO_SETTINGS */

/* ---------------- 電池の計算のしかた（電池ドライバから呼ばれる。左右とも） ---------------- */
int nakano_battery_cfg_mode(void) { return nakano_pcfg_get(NPC_BAT_MODE); }
int nakano_battery_cfg_min_mv(void) { return nakano_pcfg_get(NPC_BAT_MIN); }
int nakano_battery_cfg_max_mv(void) { return nakano_pcfg_get(NPC_BAT_MAX); }
int nakano_battery_cfg_avg(void) { return nakano_pcfg_get(NPC_BAT_AVG); }

/* ---------------- 内部用の behavior「nkcfg」（左右とも定義する。動くのは左手） ---------------- */
#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

static int nkcfg_pressed(struct zmk_behavior_binding *binding,
                         struct zmk_behavior_binding_event event) {
#if !IS_ENABLED(CONFIG_NAKANO_SETTINGS)
#if IS_ENABLED(CONFIG_NAKANO_BATLOG)
    if (binding->param1 == NPC_ASK_MV) {
        nakano_batlog_answer();
        return ZMK_BEHAVIOR_OPAQUE;
    }
#endif
    pcfg_set(binding->param1, binding->param2);
#endif
    return ZMK_BEHAVIOR_OPAQUE;
}

static int nkcfg_released(struct zmk_behavior_binding *binding,
                          struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api nkcfg_api = {
    .binding_pressed = nkcfg_pressed,
    .binding_released = nkcfg_released,
    .locality = BEHAVIOR_LOCALITY_EVENT_SOURCE,
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL,
                        CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &nkcfg_api);

#endif
