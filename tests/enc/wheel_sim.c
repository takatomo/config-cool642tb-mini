/*
 * ホイールの試験（PC 上）：本物の読み取りプログラム（alps,ec11 / nakano,wheel）に、24 クリック・12 パルスのホイールの
 * 信号を入れて、クリックの数と動作の回数が合うかを数える（Kailh の密閉型 CEN98 シリーズと同じ：1 クリックで A と B が
 * 1 回ずつ変わる）。接点は、変わるたびに 0〜3 回ばたつく。
 *
 * 線も実物に合わせてまねる（nakano,wheel-sim）：
 *   - 接点が閉じている線は 0 V
 *   - 開いている線は、引っぱっている間だけ上がり、RISE_NS で「1」と読めるようになる。引っぱっていなければ、その前のまま
 *   - 閉じている線を引っぱっていた時間を数える（電気が流れていた時間）
 *
 * SPDX-License-Identifier: MIT
 */
#define DT_DRV_COMPAT nakano_wheel_sim

#include <stdlib.h>
#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/gpio/gpio_utils.h>
#include <zephyr/kernel.h>

#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/events/sensor_event.h>

#define RISE_NS CONFIG_NAKANO_WHEEL_SIM_RISE_NS

/* ======================== 接点と線（端子のふり） ======================== */
static const struct device *const port = DEVICE_DT_INST_GET(0);
static struct wire {
    bool closed;          /* 接点 */
    enum { OPEN, UP, LOW } drive; /* 引っぱらない・上へ引っぱる・GND に落とす */
    int64_t charge;       /* 線の電圧の代わり（ns）。RISE_NS 以上で「1」、最大はその 2 倍 */
    uint32_t at;          /* 最後に計算した時刻（us） */
    uint8_t irq;          /* 0 = なし、1 = 変化で、2 = 0 の間ずっと */
    bool last;
} wire[2] = {{.closed = CONFIG_NAKANO_WHEEL_SIM_START & 2, .charge = 2 * RISE_NS},
             {.closed = CONFIG_NAKANO_WHEEL_SIM_START & 1, .charge = 2 * RISE_NS}};
static struct {
    struct gpio_driver_data common;
    sys_slist_t callbacks;
} sim_data;
static const struct gpio_driver_config sim_config = {.port_pin_mask = GPIO_PORT_PIN_MASK_FROM_DT_INST(0)};
static uint32_t reads, burn_us; /* 読んだ回数、閉じている線を引っぱっていた時間 */

static bool level(struct wire *w) {
    const uint32_t now = k_cycle_get_32(); /* native_sim は 1 MHz */
    const int64_t dt = (int64_t)(uint32_t)(now - w->at) * 1000;
    w->at = now;
    if (w->closed) {
        w->charge = 0;
        burn_us += w->drive == UP ? dt / 1000 : 0;
    } else if (w->drive == UP) {
        w->charge = MIN(w->charge + dt, 2 * RISE_NS);
    } else if (w->drive == LOW) { /* 落とす力は、引っぱる力の約 26 倍（500 と 13k） */
        w->charge = MAX(w->charge - 26 * dt, 0);
    }
    return w->charge >= RISE_NS && !w->closed;
}
static void check_irq(struct k_timer *t);
static K_TIMER_DEFINE(later, check_irq, NULL);
static void check_irq(struct k_timer *t) { /* 割り込みの中で呼ぶ */
    gpio_port_pins_t hit = 0;
    for (int i = 0; i < 2; i++) {
        const bool now = level(&wire[i]);
        if ((wire[i].irq == 1 && now != wire[i].last) || (wire[i].irq == 2 && !now)) {
            hit |= BIT(i);
        }
        wire[i].last = now;
    }
    if (hit) {
        gpio_fire_callbacks(&sim_data.callbacks, port, hit);
    }
    if ((wire[0].irq == 2 && !level(&wire[0])) || (wire[1].irq == 2 && !level(&wire[1]))) {
        k_timer_start(&later, K_USEC(100), K_NO_WAIT);
    }
}

static int sim_configure(const struct device *dev, gpio_pin_t pin, gpio_flags_t flags) {
    level(&wire[pin]);
    wire[pin].drive = flags & GPIO_OUTPUT ? LOW : flags & GPIO_PULL_UP ? UP : OPEN;
    k_timer_start(&later, K_USEC(100), K_NO_WAIT);
    return 0;
}
static int sim_get(const struct device *dev, gpio_port_value_t *value) {
    reads++;
    *value = level(&wire[0]) | level(&wire[1]) << 1;
    return 0;
}
static int sim_irq(const struct device *dev, gpio_pin_t pin, enum gpio_int_mode mode, enum gpio_int_trig trig) {
    wire[pin].last = level(&wire[pin]);
    wire[pin].irq = mode == GPIO_INT_MODE_DISABLED ? 0 : mode == GPIO_INT_MODE_EDGE ? 1 : 2;
    k_timer_start(&later, K_USEC(100), K_NO_WAIT);
    return 0;
}
static int sim_callback(const struct device *dev, struct gpio_callback *cb, bool set) {
    return gpio_manage_callback(&sim_data.callbacks, cb, set);
}
static int sim_set_masked(const struct device *dev, gpio_port_pins_t mask, gpio_port_value_t value) { return 0; }
static int sim_set(const struct device *dev, gpio_port_pins_t pins) { return 0; }
static DEVICE_API(gpio, sim_api) = {
    .pin_configure = sim_configure,
    .port_get_raw = sim_get,
    .port_set_masked_raw = sim_set_masked,
    .port_set_bits_raw = sim_set,
    .port_clear_bits_raw = sim_set,
    .port_toggle_bits = sim_set,
    .pin_interrupt_configure = sim_irq,
    .manage_callback = sim_callback,
};
DEVICE_DT_INST_DEFINE(0, NULL, NULL, &sim_data, &sim_config, PRE_KERNEL_1, CONFIG_GPIO_INIT_PRIORITY, &sim_api);

/* ======================== ホイールを回す ======================== */
static uint32_t seed = CONFIG_NAKANO_WHEEL_SIM_SEED;
static uint32_t rnd(uint32_t n) { /* 0〜n-1（xorshift） */
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed % n;
}
static struct wire *moving;
static void toggle_isr(struct k_timer *t) { /* 実物と同じく、割り込みの中で接点を切り替える */
    level(moving); /* ここまでの分を計算してから */
    moving->closed = !moving->closed;
    check_irq(NULL);
    k_timer_start(&later, K_USEC(100), K_NO_WAIT); /* 線が上がりきってから、もう一度 */
}
static K_TIMER_DEFINE(contact, toggle_isr, NULL);
static void toggle(int which, int after_us) {
    moving = &wire[which];
    k_timer_start(&contact, K_USEC(after_us), K_NO_WAIT);
    k_timer_status_sync(&contact);
}
static int flip(int which) { /* 接点が 1 回変わる（ばたつきあり）。かかった時間（us）を返す */
    int spent = 100;
    toggle(which, 100);
    for (int i = 2 * rnd(4); i; i--) {
        const int us = 100 * (1 + rnd(3));
        toggle(which, us);
        spent += us;
    }
    return spent;
}
static void pause_us(int us) {
    if (us > 0) {
        k_usleep(us);
    }
}
/* 1 クリック：片方が変わり、half_us 後にもう片方が変わる。変わり終わってから rest_us 止まる */
static void click(bool cw, int half_us, int rest_us) {
    /* 両方同じ状態で止まる品と、違う状態で止まる品では、先に変わる接点が逆になる */
    const int first = cw == (wire[0].closed == wire[1].closed) ? 0 : 1;
    pause_us(half_us - flip(first));
    pause_us(rest_us - flip(!first));
}

static int up, down;   /* 動作（キー）の回数 */
static int plus, minus; /* 読み取りが知らせたクリック */
static void report(const char *name, int clicks) {
    k_msleep(800);
    printk("> WHEEL %s: %d clicks, %d one way, %d the other way (reported %d, %d)\n", name, clicks, down, up, minus, plus);
    up = down = plus = minus = 0;
}
static void power(const char *name, int seconds) { /* 止まっている間の電気 */
    level(&wire[0]);
    level(&wire[1]);
    reads = burn_us = 0;
    k_msleep(seconds * 1000);
    level(&wire[0]);
    level(&wire[1]);
    /* 引き上げ 13k・電池 2.6 V で、1 本 200 uA。1 回読むたびに 2 本読む */
    printk("> WHEEL %s, %s: %d reads/s, leak %d.%d uA\n", name,
           wire[0].closed && wire[1].closed ? "both closed" : wire[0].closed || wire[1].closed ? "one closed" : "both open",
           reads / 2 / seconds, burn_us / 5000 / seconds, burn_us / 500 / seconds % 10);
}

static void script_basic(void) {
    for (int i = 0; i < 24; i++) click(true, 27000, 53000);
    report("slow, one way", 24);
    for (int i = 0; i < 24; i++) click(false, 27000, 53000);
    report("slow, the other way", 24);
    for (int i = 0; i < 48; i++) click(true, 5000, 9000);
    report("fast", 48);
    for (int i = 0; i < 20; i++) click(i & 1, 20000, 40000);
    report("back and forth", 20);
    for (int i = 0; i < 2; i++) {
        click(true, 6000, 1000);
        power("right after a click", 10);
        k_sleep(K_SECONDS(1800));
        power("after 30 minutes", 60);
    }
    report("one click after a long rest", 2);
    for (int i = 0; i < 2; i++) { /* 止まっている間の間隔（4 ms）より速い最初のクリック + 続きの 3 クリック */
        click(i & 1, 1000, 12000);
        for (int k = 0; k < 3; k++) click(i & 1, 6000, 12000);
        k_sleep(K_SECONDS(1801));
    }
    report("a flick after a long rest", 8);
    for (int i = 0; i < 40; i++) { /* 1 クリックずつ、間をあけて（片方だけ閉じている時間は 2.5 ms〜） */
        click(rnd(2), 100 * (25 + rnd(20)), 500000);
    }
    k_msleep(800);
    printk("> WHEEL single quick clicks: 40 clicks, %d in total\n", up + down);
    up = down = plus = minus = 0;
}

/* でたらめに回す：速さ・向き・休みの長さ・ばたつきを変えて、1 クリックずつ答え合わせをする */
static void script_random(void) {
    int missed = 0, extra = 0, wrong = 0, late = 0;
    bool cw = true;
    for (int i = 0; i < CONFIG_NAKANO_WHEEL_SIM_CLICKS; i++) {
        if (!rnd(4)) {
            cw = !cw;
        }
        const int half = 100 * (45 + rnd(rnd(3) ? 60 : 800)); /* 4.5 ms〜（最速で 1 秒に 100 クリックほど） */
        plus = minus = 0;
        click(cw, half, 100 * (45 + rnd(rnd(3) ? 60 : 800)));
        if (!rnd(20)) {
            k_msleep(rnd(rnd(5) ? 400 : 5000));
        }
        const int right = cw ? minus : plus, left = cw ? plus : minus;
        wrong += left;
        if (right == 0) { /* 読むのが最後の変化から 1 ms 遅れることはある */
            k_msleep(3);
            late += (cw ? minus : plus) == 1;
            missed += (cw ? minus : plus) == 0;
        } else {
            extra += right - 1;
        }
    }
    printk("> WHEEL random: %d clicks, missed %d, extra %d, wrong way %d\n", CONFIG_NAKANO_WHEEL_SIM_CLICKS, missed,
           extra, wrong);
    if (IS_ENABLED(CONFIG_NAKANO_WHEEL_SIM_VERBOSE)) {
        printk("> INFO late %d, up %d, down %d\n", late, up, down);
    }
}

/* はじくように回す：休んだあと、最初の接点の変化が、読む間隔（2〜4 ms）より速いこともある。1 回ごとに合計を答え合わせする */
static void script_flicks(void) {
    int clicks = 0, missed = 0, extra = 0, wrong = 0;
    bool cw = true;
    for (int i = 0; i < CONFIG_NAKANO_WHEEL_SIM_FLICKS; i++) {
        if (!rnd(3)) {
            cw = !cw;
        }
        const int n = 2 + rnd(8);
        k_msleep(500 + rnd(2000));
        plus = minus = 0;
        for (int k = 0; k < n; k++) {
            click(cw, 100 * (k ? 20 + rnd(60) : 3 + rnd(60)), 100 * (20 + rnd(60)));
        }
        k_msleep(5);
        const int right = cw ? minus : plus;
        clicks += n;
        wrong += cw ? plus : minus;
        missed += MAX(n - right, 0);
        extra += MAX(right - n, 0);
    }
    printk("> WHEEL flicks: %d clicks, missed %d, extra %d, wrong way %d\n", clicks, missed, extra, wrong);
}

static void run(void *a, void *b, void *c) {
    const char *const other = getenv("WHEEL_SIM_SEED"); /* ビルドし直さずに、別のでたらめを試す */
    if (other) {
        seed = atoi(other);
    }
    k_msleep(500);
    if (CONFIG_NAKANO_WHEEL_SIM_CLICKS || CONFIG_NAKANO_WHEEL_SIM_FLICKS) {
        script_random();
        script_flicks();
    } else {
        script_basic();
    }
    exit(0);
}
K_THREAD_DEFINE(wheel_sim, 4096, run, NULL, NULL, NULL, 5, 0, 0);

static int on_event(const zmk_event_t *eh) {
    const struct zmk_keycode_state_changed *key = as_zmk_keycode_state_changed(eh);
    const struct zmk_sensor_event *turn = as_zmk_sensor_event(eh);
    if (key && key->state) {
        up += key->keycode == 0x04;
        down += key->keycode == 0x05;
    }
    if (turn) { /* alps,ec11 は 1 回の変化（15 度）ごと、nakano,wheel は 1 クリック（30 度）ごと */
        static int rest;
        rest += turn->channel_data[0].value.val1;
        plus += rest / 30 > 0 ? rest / 30 : 0;
        minus -= rest / 30 < 0 ? rest / 30 : 0;
        rest %= 30;
    }
    return ZMK_EV_EVENT_BUBBLE;
}
ZMK_LISTENER(nakano_wheel_sim, on_event);
ZMK_SUBSCRIPTION(nakano_wheel_sim, zmk_keycode_state_changed);
ZMK_SUBSCRIPTION(nakano_wheel_sim, zmk_sensor_event);
