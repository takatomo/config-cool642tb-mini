/*
 * ホイールを速く回す試験（PC 上）：止めたあとも、スクロールやキーが出続けないことを確かめる（fast-spin）。
 *
 * 右手が左手から受け取るのと同じ「1 クリック = 30 度」のお知らせを、いろいろな速さで流し、PC に送るスクロールの量・キーの
 * 回数と、「最後に回してから、何ミリ秒後まで出ていたか」を数える。お知らせは、実物と同じシステムのワークキューから出す。
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdlib.h>
#include <string.h>
#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>

#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/events/sensor_event.h>
#include <zmk/keymap.h>

#include "../../src/cfg_settings.h"

static int up, down;     /* 出た量（スクロールの行、またはキーを押した回数） */
static int held;         /* 押されたままのキーの数 */
static int reports;      /* 送った回数 */
static int64_t last_out; /* 最後に出た時刻 */
static int64_t first_back; /* 逆向き（down）が最初に出た時刻 */

static void out(int n) {
    up += MAX(n, 0);
    down += MAX(-n, 0);
    reports++;
    last_out = k_uptime_get();
    if (n < 0 && !first_back) {
        first_back = last_out;
    }
}
static void on_input(struct input_event *evt, void *user_data) {
    if (evt->type == INPUT_EV_REL && evt->code == INPUT_REL_WHEEL && evt->value) {
        out(evt->value);
    }
}
INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(msc)), on_input, NULL);

static int on_key(const zmk_event_t *eh) {
    const struct zmk_keycode_state_changed *key = as_zmk_keycode_state_changed(eh);
    if (key) {
        held += key->state ? 1 : -1;
        if (key->state) {
            out(key->keycode == 0x04 ? 1 : -1);
        } else {
            last_out = k_uptime_get();
        }
    }
    return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(nakano_spin_sim, on_key);
ZMK_SUBSCRIPTION(nakano_spin_sim, zmk_keycode_state_changed);

static int dir;
static int64_t last_turn;
static void turn_fn(struct k_work *w) {
    last_turn = k_uptime_get();
    raise_zmk_sensor_event((struct zmk_sensor_event){
        .sensor_index = 0,
        .channel_data_size = 1,
        .channel_data = {{.value = {.val1 = dir * 30}, .channel = SENSOR_CHAN_ROTATION}},
        .timestamp = k_uptime_get(),
    });
}
static K_WORK_DEFINE(turn_work, turn_fn);
static void turn(int d, int clicks, int us) {
    for (int i = 0; i < clicks; i++) {
        struct k_work_sync sync;
        dir = d;
        k_work_submit(&turn_work);
        k_work_flush(&turn_work, &sync);
        k_usleep(us);
    }
}

static void clear(void) {
    up = down = reports = 0;
    first_back = 0;
}
static int after(void) { /* 最後に回してから、何ミリ秒後まで出ていたか。3 秒たっても出ていれば -1 */
    k_msleep(3000);
    return last_out > k_uptime_get() - 500 || held ? -1 : MAX(last_out - last_turn, 0);
}
static void show(const char *what, const char *name, int clicks) {
    const int ms = after();
    printk("> SPIN %s, %s: %d clicks -> %d one way, %d the other way, ", what, name, clicks, up, down);
    if (ms < 0) {
        printk("NEVER STOPS%s\n", held ? " (key held down)" : "");
        exit(0); /* ここから先は、前の分が混ざって意味がない */
    }
    printk("last output %d ms after the last click\n", ms);
    clear();
}

static uint32_t seed = 7;
static uint32_t rnd(uint32_t n) {
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}

static void script(const char *what) {
    turn(1, 10, 100000);
    show(what, "slow", 10);
    turn(1, 24, 6000);
    show(what, "one flick", 24);
    turn(1, 100, 4000);
    const int64_t back = k_uptime_get();
    turn(-1, 10, 40000);
    printk("> SPIN %s, turned back: first output the other way after %d ms\n", what,
           first_back ? (int)(first_back - back) : -1);
    show(what, "100 fast, then 10 back", 110);
    for (int i = 0; i < 8; i++) {
        turn(-1, 20, 5000);
        k_msleep(120);
    }
    show(what, "8 flicks in a row", 160);
    turn(1, 400, 2500);
    show(what, "very fast", 400);
    /* でたらめ：速さ・向き・続ける数を変えながら。止めるたびに、すぐ止まるか・押したままになっていないかを見る */
    int clicks = 0, worst = 0, total = 0;
    for (int i = 0; i < 300; i++) {
        const int d = rnd(2) ? 1 : -1, n = 1 + rnd(rnd(4) ? 12 : 80), us = 1500 + rnd(rnd(3) ? 6000 : 60000);
        turn(d, n, us);
        clicks += n;
        total += d * n;
        if (!rnd(3)) {
            k_msleep(700);
            if (held || last_out > k_uptime_get() - 200) {
                printk("> SPIN %s, random: NEVER STOPS\n", what);
                exit(0);
            }
            worst = MAX(worst, last_out - last_turn);
        }
    }
    k_msleep(700);
    printk("> SPIN %s, random: %d clicks (net %d) -> net %d, held %d, worst %d ms after the last click\n", what, clicks,
           total, up - down, held, worst);
    clear();
    /* 1 クリックで 5 回（設定 enc.taps） */
    nakano_setting_set_key("enc.taps", 5);
    turn(1, 10, 100000);
    show(what, "5 times per click, slow", 10);
    turn(-1, 24, 12000);
    show(what, "5 times per click, one flick", 24);
    nakano_setting_set_key("enc.taps", 1);
}
static void script_macro(void) { /* マクロ（A を 3 回、約 120 ミリ秒）を割り当てたとき */
    turn(1, 5, 300000);
    show("macro", "slow", 5);
    turn(1, 100, 5000);
    show("macro", "100 fast", 100);
}

static void run(void *a, void *b, void *c) {
    const char *const only = getenv("SPIN_SIM_ONLY"); /* keys = キーだけ試す */
    k_msleep(500);
    if (!only || strcmp(only, "keys")) {
        script("scroll");
    }
    zmk_keymap_layer_activate(1, false);
    script("keys");
    zmk_keymap_layer_activate(2, false);
    script_macro();
    exit(0);
}
K_THREAD_DEFINE(spin_sim, 4096, run, NULL, NULL, NULL, 5, 0, 0);
