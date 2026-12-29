/*
 * nakano 設定モジュール：休んでいる間だけ、左右の通信を減らす（右手だけで動く）
 *
 * 左右の無線は、右手が決まった間隔で呼びかけ、左手が返事をする。左手は用がなければ返事を休めるが、右手は毎回呼びかけるので、
 * 触っていない間も右手の電池が減りつづける（ZMK の間隔は 7.5 ms = 1 秒に約 130 回）。
 * そこで、設定 pwr.link_rest_s の秒数だけ操作がなければ間隔を 30 ms に広げ、操作があれば元に戻す。
 *
 *   - 広げている間に左手のキーを押すと、右手に届くまでが平均 20 ms・最大 60 ms くらいになる（ふだんは平均 7 ms・最大 15 ms）。
 *     元の速さに戻り終わるまで（0.6 秒くらい）は、続くキーも同じ
 *   - 左手が耳を澄ます間隔は、どちらも約 0.24 秒（間隔 ×（休んでよい回数 + 1））なので、左手の電池は変わらない
 *   - 切れたとみなすまでの時間は、どちらも ZMK の設定と同じ 4 秒
 *   - USB から給電されている間は広げない。設定 pwr.link_rest が 0 なら何もしない
 *   - ZMK 本体は変えていない。間隔の変更は、Bluetooth の決まりにある手順（Connection Update）で行う。切り替えは左右が同じ
 *     瞬間に行うので、途中で切れたりキーが抜けたりしない
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/input/input.h>
#include <zephyr/bluetooth/conn.h>

#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/events/sensor_event.h>
#include <zmk/usb.h>

#include "cfg_settings.h"
#include "link_rest.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#define SETTLE_MS 10000 /* つながった直後は、暗号や設定の受け渡しがあるので、少なくともこれだけは広げない */
#define FAST_INT CONFIG_ZMK_SPLIT_BLE_PREF_INT /* 単位は 1.25 ms */
#define FAST_LAT CONFIG_ZMK_SPLIT_BLE_PREF_LATENCY
#define REST_INT 24 /* 30 ms */
#define REST_LAT ((FAST_LAT + 1) * FAST_INT / REST_INT)
#define RETRY_MS 3000 /* 頼んでも変わらないとき、もう一度頼むまで */
#define TRIES 3       /* 広げるほうは、これだけ頼んでだめなら、次に操作があるまであきらめる */
#define USB_CHECK_MS 10000

BUILD_ASSERT(FAST_INT < REST_INT);

static void link_step(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(link_work, link_step);

static uint32_t idle_ms(void) { return nakano_setting_get(NS_PWR_LINK_REST_S) * 1000U; }

static uint32_t connected_ms; /* 左手とつながった時刻 */
static uint32_t last_ms;   /* 最後に操作した時刻 */
static atomic_t widened;   /* 広げている（広げるよう頼んだ）。操作があったら、すぐ戻す */
static uint8_t tries;
static uint16_t asked;     /* 頼んでいる途中の間隔（0 = なし）。変わる前に同じことを何度も頼まない */
static uint32_t asked_ms;

static void find_left(struct bt_conn *conn, void *data) {
    struct bt_conn_info info;
    struct bt_conn **out = data;
    if (!*out && !bt_conn_get_info(conn, &info) && info.role == BT_CONN_ROLE_CENTRAL &&
        info.state == BT_CONN_STATE_CONNECTED) {
        *out = bt_conn_ref(conn);
    }
}

static void link_step(struct k_work *work) {
    struct bt_conn *left = NULL;
    struct bt_conn_info info;
    bt_conn_foreach(BT_CONN_TYPE_LE, find_left, &left);
    if (!left) {
        return; /* つながったら on_connected が始める */
    }
    const bool on = nakano_setting_get(NS_PWR_LINK_REST);
    const uint32_t now = k_uptime_get_32(), quiet = now - last_ms, linked = now - connected_ms;
    /* 広げてよくなるまでの残り（0 = もうよい） */
    const uint32_t left_ms = MAX(quiet < idle_ms() ? idle_ms() - quiet : 0, linked < SETTLE_MS ? SETTLE_MS - linked : 0);
    const bool rest = on && !left_ms && !zmk_usb_is_powered();
    if (bt_conn_get_info(left, &info)) {
        bt_conn_unref(left);
        return;
    }
    const bool resting = info.le.interval != FAST_INT;
    const uint32_t waited = k_uptime_get_32() - asked_ms;
    if (asked == (rest ? REST_INT : FAST_INT) && rest != resting && waited < RETRY_MS) {
        k_work_schedule(&link_work, K_MSEC(RETRY_MS - waited)); /* 変わったら on_updated が先に起こす */
    } else if (rest == resting) {
        tries = 0;
        atomic_set(&widened, resting);
        if (rest || !on) {
            /* 広げている間は、操作か設定の変更があるまで何もしない。USB をつないだときだけは、ときどき見に来て戻す */
            if (rest) {
                k_work_schedule(&link_work, K_MSEC(USB_CHECK_MS));
            }
        } else {
            k_work_schedule(&link_work, K_MSEC(left_ms ? left_ms : USB_CHECK_MS));
        }
    } else if (rest && tries >= TRIES) {
        k_work_schedule(&link_work, K_MSEC(60000));
        tries = 0;
    } else {
        const struct bt_le_conn_param fast = BT_LE_CONN_PARAM_INIT(FAST_INT, FAST_INT, FAST_LAT, CONFIG_ZMK_SPLIT_BLE_PREF_TIMEOUT);
        const struct bt_le_conn_param slow = BT_LE_CONN_PARAM_INIT(REST_INT, REST_INT, REST_LAT, CONFIG_ZMK_SPLIT_BLE_PREF_TIMEOUT);
        atomic_set(&widened, rest); /* 広げるよう頼んだあとで操作があっても、すぐ見直す */
        int err = bt_conn_le_param_update(left, rest ? &slow : &fast);
        tries++;
        if (err) {
            LOG_WRN("link interval change failed (%d)", err);
        }
        asked = err ? 0 : rest ? REST_INT : FAST_INT;
        asked_ms = k_uptime_get_32();
        k_work_schedule(&link_work, K_MSEC(err ? 200 : RETRY_MS));
    }
    bt_conn_unref(left);
}

void nakano_link_touch(void) {
    last_ms = k_uptime_get_32();
    if (atomic_get(&widened)) {
        atomic_set(&widened, 0);
        k_work_reschedule(&link_work, K_NO_WAIT);
    }
}

void nakano_link_settings_changed(void) {
    tries = 0;
    k_work_reschedule(&link_work, K_NO_WAIT);
}

static int link_listener(const zmk_event_t *eh) {
    nakano_link_touch();
    return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(nakano_link_rest, link_listener);
ZMK_SUBSCRIPTION(nakano_link_rest, zmk_position_state_changed);
ZMK_SUBSCRIPTION(nakano_link_rest, zmk_sensor_event);

static void link_input_cb(struct input_event *evt, void *user_data) { nakano_link_touch(); }
INPUT_CALLBACK_DEFINE(NULL, link_input_cb, NULL);

static bool is_left(struct bt_conn *conn) {
    struct bt_conn_info info;
    return !bt_conn_get_info(conn, &info) && info.role == BT_CONN_ROLE_CENTRAL;
}
static void on_connected(struct bt_conn *conn, uint8_t err) {
    if (!err && is_left(conn)) {
        connected_ms = last_ms = k_uptime_get_32();
        atomic_set(&widened, 0);
        tries = 0;
        asked = 0;
        k_work_reschedule(&link_work, K_MSEC(SETTLE_MS));
    }
}
static void on_updated(struct bt_conn *conn, uint16_t interval, uint16_t latency, uint16_t timeout) {
    if (is_left(conn)) {
        asked = 0;
        k_work_reschedule(&link_work, K_NO_WAIT);
    }
}
BT_CONN_CB_DEFINE(nakano_link_rest_conn) = {.connected = on_connected, .le_param_updated = on_updated};
