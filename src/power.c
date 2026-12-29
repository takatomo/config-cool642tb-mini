/*
 * nakano 設定モジュール：操作しない時間が続いたら完全に眠る（ディープスリープ）
 *
 * 設定 pwr.sleep_min（分）。0 なら眠らない（既定）。
 * USB から給電されている間は眠らない（ZMK 本体のスリープと同じ考え方）。
 *
 * 眠り方は ZMK 本体と同じ：起こす役のデバイス（キーの配線 = kscan）以外を止めて、チップの電源を切る。
 * キーを押すとチップが起動し直す（Bluetooth はつなぎ直しになる）。
 * kscan に wakeup-source が付いている必要がある（cool642tb-mini.dtsi）。
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/input/input.h>
#include <zephyr/sys/poweroff.h>

#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/events/sensor_event.h>
#include <zmk/pm.h>
#include <zmk/usb.h>

#include "cfg_settings.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#define CHECK_INTERVAL K_SECONDS(15)

static int64_t last_activity_ms;

static void sleep_check_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(sleep_check, sleep_check_handler);

static void note_activity(void) { last_activity_ms = k_uptime_get(); }

static void sleep_check_handler(struct k_work *work) {
    int32_t minutes = nakano_setting_get(NS_PWR_SLEEP_MIN);
    if (minutes <= 0) {
        return; /* 眠らない設定 */
    }

    if (!zmk_usb_is_powered() && k_uptime_get() - last_activity_ms > (int64_t)minutes * 60000) {
        LOG_INF("no activity for %d min, entering deep sleep", minutes);
        if (zmk_pm_suspend_devices() < 0) {
            LOG_ERR("failed to suspend devices, staying awake");
            zmk_pm_resume_devices();
        } else {
            sys_poweroff();
        }
    }
    k_work_reschedule(&sleep_check, CHECK_INTERVAL);
}

void nakano_power_settings_changed(void) {
    note_activity();
    if (nakano_setting_get(NS_PWR_SLEEP_MIN) > 0) {
        k_work_reschedule(&sleep_check, CHECK_INTERVAL);
    } else {
        k_work_cancel_delayable(&sleep_check);
    }
}

/* キーとエンコーダーの操作 */
static int power_activity_listener(const zmk_event_t *eh) {
    note_activity();
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(nakano_power, power_activity_listener);
ZMK_SUBSCRIPTION(nakano_power, zmk_position_state_changed);
ZMK_SUBSCRIPTION(nakano_power, zmk_sensor_event);

/* トラックボールなどポインタの操作（すべての入力デバイス） */
static void power_input_cb(struct input_event *evt, void *user_data) { note_activity(); }
INPUT_CALLBACK_DEFINE(NULL, power_input_cb, NULL);
