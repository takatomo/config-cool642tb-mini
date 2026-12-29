/*
 * nakano 設定モジュール：起動したとき、XIAO の LED で電池残量を知らせる
 *
 * 左右どちらでも動く（それぞれ自分の電池を表示）。左手の設定は右手から送られてきたもの（split_cfg.c）。
 * 起動して 1 秒後に電池を測り（設定の読み込みが終わってから）、設定 led.boot に応じて：
 *   1 = 色で 2 秒：50% 以上は緑、20% 以上は黄（赤＋緑）、それ未満は赤
 *   2 = 点滅の回数：20% ごとに 1 回（1〜5 回）。20% 未満は赤、それ以外は緑
 * ディープスリープから起きたときも、起動と同じなので表示する。
 * LED は XIAO の基板上の RGB LED（devicetree の led0 = 赤、led1 = 緑、led2 = 青）。
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/logging/log.h>

#include "boot_led.h"
#include "split_cfg.h"
#include "../drivers/battery/nakano_battery.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#if DT_NODE_EXISTS(DT_ALIAS(led0)) && DT_NODE_EXISTS(DT_ALIAS(led1)) &&                          \
    DT_HAS_COMPAT_STATUS_OKAY(nakano_battery_voltage_divider) && DT_HAS_CHOSEN(zmk_battery)

static const struct gpio_dt_spec led_red = GPIO_DT_SPEC_GET(DT_ALIAS(led0), gpios);
static const struct gpio_dt_spec led_green = GPIO_DT_SPEC_GET(DT_ALIAS(led1), gpios);

#define COLOR_MS 2000
#define BLINK_ON_MS 250
#define BLINK_OFF_MS 300

static struct k_work_delayable led_work;
static int blinks_left;  /* 点滅の残り（オンとオフで 2 ずつ数える） */
static bool use_red, use_green;

static void leds(bool red, bool green) {
    gpio_pin_set_dt(&led_red, red);
    gpio_pin_set_dt(&led_green, green);
}

static void leds_release(void) {
    leds(false, false);
    /* 使い終わったら端子を切り離して、少しでも電気を使わないように */
    gpio_pin_configure_dt(&led_red, GPIO_DISCONNECTED);
    gpio_pin_configure_dt(&led_green, GPIO_DISCONNECTED);
}

/* この半分の電池の残量（PC に知らせる値ではなく、この半分そのもの） */
static int read_battery_pct(void) {
    const struct device *bat = DEVICE_DT_GET(DT_CHOSEN(zmk_battery));
    struct nakano_battery_reading r;
    if (!device_is_ready(bat) || sensor_sample_fetch(bat) || nakano_battery_get(&r)) {
        return -1;
    }
    return r.pct;
}

static void led_step(struct k_work *work) {
    if (blinks_left > 0) {
        /* 点滅中：偶数ならオン、奇数ならオフ */
        bool on = (blinks_left % 2) == 0;
        leds(on && use_red, on && use_green);
        blinks_left--;
        k_work_schedule(&led_work, K_MSEC(on ? BLINK_ON_MS : BLINK_OFF_MS));
        return;
    }
    leds_release();
}

static void led_start(struct k_work *work);

int nakano_boot_led_show(int style) {
    if (style == 0) {
        return 0;
    }
    int pct = read_battery_pct();
    if (pct < 0) {
        LOG_WRN("boot LED: battery not readable");
        return -EIO;
    }
    if (gpio_pin_configure_dt(&led_red, GPIO_OUTPUT_INACTIVE) ||
        gpio_pin_configure_dt(&led_green, GPIO_OUTPUT_INACTIVE)) {
        return -EIO;
    }
    LOG_INF("boot LED: battery %d%%, style %d", pct, style);
    k_work_cancel_delayable(&led_work);
    if (style == 1) {
        use_red = pct < 50;
        use_green = pct >= 20;
        leds(use_red, use_green);
        blinks_left = 0;
        k_work_schedule(&led_work, K_MSEC(COLOR_MS));
    } else {
        int n = CLAMP((pct + 19) / 20, 1, 5);
        use_red = pct < 20;
        use_green = !use_red;
        blinks_left = n * 2;
        k_work_schedule(&led_work, K_NO_WAIT);
    }
    return 0;
}

static struct k_work_delayable start_work;

static void led_start(struct k_work *work) { nakano_boot_led_show(nakano_pcfg_get(NPC_LED)); }

static int boot_led_init(void) {
    if (!gpio_is_ready_dt(&led_red) || !gpio_is_ready_dt(&led_green)) {
        return 0;
    }
    k_work_init_delayable(&led_work, led_step);
    k_work_init_delayable(&start_work, led_start);
    /* 設定の読み込み（起動の最後）が終わってから表示する */
    k_work_schedule(&start_work, K_MSEC(1000));
    return 0;
}

SYS_INIT(boot_led_init, APPLICATION, 99);

#else

int nakano_boot_led_show(int style) { return -ENOTSUP; }

#endif
