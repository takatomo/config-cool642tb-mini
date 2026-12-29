/*
 * ホイール（回転エンコーダー）の省電力の読み取り
 *
 * 機械式のホイールは、中の 2 つの接点（A・B）が GND とつながったり離れたりする。ふつうの読み方（alps,ec11）は、チップの
 * 中の抵抗（約 13k）で線をずっと電源側へ引っぱっておくので、接点が閉じた位置で止まると、1 本あたり約 0.2 mA が流れ続ける。
 * Kailh の密閉型（1 周 24 クリック・12 パルス）は 1 クリックで A と B が 1 回ずつ変わるので、ならすと約 0.2 mA になる。
 *
 * ここでは、止まっている間の引っぱり方を変える：
 *   WAIT … 両方開いて止まっている。引っぱったまま、どちらかが閉じるのを割り込みで待つ（開いている間は電気が流れない）
 *   REST … どちらかが閉じて止まっている。ふだんは引っぱらず、2〜4 ミリ秒ごとに一瞬（約 3 マイクロ秒）だけ引っぱって読む
 *   MOVE … 動いている。引っぱったまま、1 ミリ秒ごとに読む。しばらく変化がなければ、WAIT か REST へ
 *
 * 一瞬の引っぱりで読めるのは、線にコンデンサなどが付いていない基板だけ。そこで、線が開いているときに、いったん GND に
 * 落としてから引っぱり直し、すぐに上がるかを自分で確かめる（check_rise）。上がらない基板では、REST でも引っぱったままに
 * する（流れる電気は alps,ec11 と同じだが、ホイールは必ず動く）。
 *
 * 時計は、ほかで使っていない RTC2 を直接使う（Zephyr のタイマーより、1 回あたりの手間が少ない）。
 *
 * 知らせ方は alps,ec11 と同じ（回った角度。steps の意味も同じ）。ただし、接点の変化 2 回（24 クリックの品なら 1 クリック）
 * ごとにまとめて知らせるので、左右の間の無線も減る。
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT nakano_wheel

#include <zephyr/device.h>
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/atomic.h>

BUILD_ASSERT(DT_NUM_INST_STATUS_OKAY(DT_DRV_COMPAT) == 1, "nakano,wheel は 1 つだけ");
BUILD_ASSERT(DT_SAME_NODE(DT_GPIO_CTLR(DT_DRV_INST(0), a_gpios), DT_GPIO_CTLR(DT_DRV_INST(0), b_gpios)),
             "A と B は同じポートに");

#define MOVE_MS 1         /* 動いている間に読む間隔 */
#define QUIET_MS 50       /* これだけ変化がなければ「止まった」 */
#define REST_MS 2         /* 閉じて止まっている間に読む間隔 */
#define REST_LONG_MS 4    /* 同（LONG_MS より長く止まっているとき。電気を節約する） */
#define LONG_MS (30 * 60 * 1000)
#define SETTLE_US 3       /* 引っぱってから読むまで。線の容量（数十 pF）× 13k は 1 マイクロ秒ほど */
#define CHECK_MS 3        /* 変化してからこれだけたったら、線が上がる速さを確かめる */
#define CHECK_TRIES 2     /* 続けてこれだけ上がらなければ、この基板では引っぱったままにする */
#define SLOW_READ_EVERY 64 /* まだ確かめていない間は、何回かに 1 回、次の回まで引っぱったままにして読む */
#define UNKNOWN_MS 400    /* 向きが分からなかったクリックを、次のクリックの向きで補ってよい時間 */

static const struct gpio_dt_spec line[2] = {GPIO_DT_SPEC_INST_GET(0, a_gpios), GPIO_DT_SPEC_INST_GET(0, b_gpios)};

static enum { WAIT, MOVE, REST } state;
static uint8_t interval;  /* いま読んでいる間隔（ms） */
static uint32_t still;    /* 変化がない時間（ms） */
static bool pulled;       /* いま線を引っぱっているか */
static uint8_t quick;     /* 一瞬の引っぱりで読めると確かめた線（bit1 = A、bit0 = B） */
static uint8_t failed;    /* 続けて「すぐには上がらない」だった回数 */
static uint8_t turns;

static atomic_t clicks;   /* まだ渡していないクリック（符号 = 向き） */
static const struct sensor_trigger *trigger;
static sensor_trigger_handler_t handler;

static void tick(void);

/* ======================== 端子と時計 ======================== */
#if defined(CONFIG_SOC_SERIES_NRF52X)
#include <hal/nrf_gpio.h>
#include <hal/nrf_rtc.h>

/* 読むたびに通る所なので、レジスタを直接書く */
#define PORT ((NRF_GPIO_Type *)DT_REG_ADDR(DT_GPIO_CTLR(DT_DRV_INST(0), a_gpios)))
#define PIN_A DT_INST_GPIO_PIN(0, a_gpios)
#define PIN_B DT_INST_GPIO_PIN(0, b_gpios)
#define RTC NRF_RTC2
BUILD_ASSERT(!DT_NODE_HAS_STATUS_OKAY(DT_NODELABEL(rtc2)), "RTC2 をほかで使っていないこと");

static void pull(bool on) {
    /* 引っぱらない間は、浮いた線で余計な電気が流れないように、入力も切り離す */
    const uint32_t cnf = on ? GPIO_PIN_CNF_PULL_Pullup << GPIO_PIN_CNF_PULL_Pos
                            : GPIO_PIN_CNF_INPUT_Disconnect << GPIO_PIN_CNF_INPUT_Pos;
    PORT->PIN_CNF[PIN_A] = cnf;
    PORT->PIN_CNF[PIN_B] = cnf;
    pulled = on;
}
static uint8_t lines(void) {
    const uint32_t in = PORT->IN;
    return (in >> PIN_A & 1) << 1 | (in >> PIN_B & 1);
}

static uint32_t due; /* 次に読む時刻（RTC2 の目盛り。1 目盛り = 1/32768 秒） */
static bool early(void) { /* 次に読む時刻まで、まだ 3 目盛り以上あるか（過ぎていれば引き算が大きな数になる） */
    return NRF_RTC_WRAP(due - nrf_rtc_counter_get(RTC)) - 3 < 1000;
}
static void clock_next(void) {
    do { /* 無線の処理などが長く割り込んで、書いたときにはもう過ぎていたら、決め直す（でないと、時計が一周する 512 秒後になる） */
        due = NRF_RTC_WRAP(nrf_rtc_counter_get(RTC) + interval * 32768 / 1000);
        nrf_rtc_cc_set(RTC, 0, due);
        nrf_rtc_event_clear(RTC, NRF_RTC_EVENT_COMPARE_0);
    } while (!early());
}
static void clock_isr(const void *arg) {
    if (early()) { /* 1 回の合図が 2 回届くことがある（nRF52840 の正誤表 179）。2 回目は捨てる */
        nrf_rtc_event_clear(RTC, NRF_RTC_EVENT_COMPARE_0);
        if (early()) { /* 捨てている間に、本物の時刻が来ていないこと */
            return;
        }
    }
    clock_next();
    tick();
}
static void clock_set(uint8_t ms) { /* 0 = 止める */
    interval = ms;
    if (ms) {
        clock_next();
        nrf_rtc_int_enable(RTC, NRF_RTC_INT_COMPARE0_MASK);
        nrf_rtc_task_trigger(RTC, NRF_RTC_TASK_START);
    } else {
        nrf_rtc_int_disable(RTC, NRF_RTC_INT_COMPARE0_MASK);
        nrf_rtc_task_trigger(RTC, NRF_RTC_TASK_STOP);
    }
}
static void clock_init(void) {
    nrf_rtc_prescaler_set(RTC, 0);
    /* 優先度は端子の割り込み（GPIOTE）と同じ。互いに割り込まず、無線の割り込みは妨げない */
    IRQ_CONNECT(DT_IRQN(DT_NODELABEL(rtc2)), DT_IRQ(DT_NODELABEL(gpiote), priority), clock_isr, NULL, 0);
    irq_enable(DT_IRQN(DT_NODELABEL(rtc2)));
}

#else /* PC 上の試験（tests/enc） */
static void pull(bool on) {
    for (int i = 0; i < 2; i++) {
        gpio_pin_configure(line[i].port, line[i].pin, on ? GPIO_INPUT | GPIO_PULL_UP : GPIO_DISCONNECTED);
    }
    pulled = on;
}
static uint8_t lines(void) { return gpio_pin_get_dt(&line[0]) << 1 | gpio_pin_get_dt(&line[1]); }
static void clock_isr(struct k_timer *t) { tick(); }
static K_TIMER_DEFINE(clock, clock_isr, NULL);
static void clock_set(uint8_t ms) {
    interval = ms;
    if (ms) {
        k_timer_start(&clock, K_MSEC(ms), K_MSEC(ms));
    } else {
        k_timer_stop(&clock);
    }
}
static void clock_init(void) {}
#endif

/* 開いている線が、一瞬の引っぱりで上がるかを確かめる（本番より短い時間で上がれば合格） */
static void check_rise(uint8_t open) {
    for (int i = 0; i < 2; i++) {
        const uint8_t bit = i ? 1 : 2;
        if (!(open & bit) || (quick & bit)) {
            continue;
        }
        gpio_pin_configure(line[i].port, line[i].pin, GPIO_INPUT | GPIO_OUTPUT_LOW);
        k_busy_wait(2);
        const bool fell = !gpio_pin_get_raw(line[i].port, line[i].pin); /* 大きなコンデンサは、落としきれない */
        gpio_pin_configure(line[i].port, line[i].pin, GPIO_INPUT | GPIO_PULL_UP);
        k_busy_wait(1);
        if (fell && gpio_pin_get_raw(line[i].port, line[i].pin)) {
            quick |= bit;
            failed = 0;
        } else if (failed < CHECK_TRIES) {
            failed++;
        }
    }
}

/* ======================== 接点の変化 → クリック ======================== */
static uint8_t seen;       /* 最後に読んだ状態（bit1 = A、bit0 = B。1 = 開いている） */
static int8_t half;        /* まだ知らせていない変化（1 クリックの半分） */
static int8_t going;       /* いま続けて回している向き（止まったら 0） */
static uint8_t unknown;    /* 向きが分からなかったクリックの数 */
static uint32_t unknown_at;

static int step(uint8_t ab) {
    /* 添え字 = 新しい状態 | 前の状態 << 2（alps,ec11 と同じ表） */
    static const int8_t dir[16] = {0, 1, -1, 0, -1, 0, 0, 1, 1, 0, 0, -1, 0, -1, 1, 0};
    const int8_t d = dir[ab | seen << 2];
    seen = ab;
    if (!d) { /* 読む前に両方変わっていた = 1 クリックぶん動いた */
        if (!going) { /* 回し始めで、向きがまだ分からない */
            const uint32_t now = k_uptime_get_32();
            unknown = now - unknown_at > UNKNOWN_MS ? 1 : unknown + 1;
            unknown_at = now;
        }
        return going;
    }
    half += d;
    if (half > -2 && half < 2) {
        return 0;
    }
    going = half / 2;
    half = 0;
    /* 少し前の向きが分からなかった分も、続けて回した向きとみなす */
    const int n = unknown && k_uptime_get_32() - unknown_at <= UNKNOWN_MS ? 1 + unknown : 1;
    unknown = 0;
    return going * n;
}

/* ======================== 状態の切り替え ======================== */
static void move(void) { /* 引っぱった状態で呼ぶ */
    state = MOVE;
    still = 0;
    clock_set(MOVE_MS);
}

static void stop(void) {
    still = 0;
    going = 0;
    if (seen == 3) {
        state = WAIT;
        clock_set(0);
        gpio_pin_interrupt_configure_dt(&line[0], GPIO_INT_LEVEL_LOW);
        gpio_pin_interrupt_configure_dt(&line[1], GPIO_INT_LEVEL_LOW);
    } else {
        state = REST;
        clock_set(REST_MS);
    }
}

/* 時計の割り込みから */
static void tick(void) {
    if (!pulled) {
        pull(true);
        k_busy_wait(SETTLE_US);
    }
    const uint8_t ab = lines();
    if (ab != seen) {
        const int n = step(ab);
        move();
        if (n) {
            atomic_add(&clicks, n);
            if (handler) {
                handler(DEVICE_DT_INST_GET(0), trigger);
            }
        }
        return;
    }
    if (still < LONG_MS) {
        still += interval;
        if (state == MOVE) {
            if (still == CHECK_MS) {
                check_rise(ab);
            } else if (still >= QUIET_MS) {
                stop();
            }
        } else if (still >= LONG_MS) {
            clock_set(REST_LONG_MS);
        }
    }
    if (state == REST && failed < CHECK_TRIES && (quick == 3 || ++turns % SLOW_READ_EVERY)) {
        pull(false);
    }
}

/* 両方開いて止まっていたところから、どちらかが閉じた */
static void closed_isr(const struct device *port, struct gpio_callback *cb, gpio_port_pins_t pins) {
    if (state != WAIT) {
        return;
    }
    gpio_pin_interrupt_configure_dt(&line[0], GPIO_INT_DISABLE);
    gpio_pin_interrupt_configure_dt(&line[1], GPIO_INT_DISABLE);
    move();
    tick();
}

/* ======================== センサーとしての入口（alps,ec11 と同じ） ======================== */
static int wheel_trigger_set(const struct device *dev, const struct sensor_trigger *trig, sensor_trigger_handler_t fn) {
    const unsigned int key = irq_lock();
    atomic_clear(&clicks);
    trigger = trig;
    handler = fn;
    irq_unlock(key);
    return 0;
}
static int wheel_fetch(const struct device *dev, enum sensor_channel chan) { return 0; }
static int wheel_get(const struct device *dev, enum sensor_channel chan, struct sensor_value *val) {
    if (chan != SENSOR_CHAN_ROTATION) {
        return -ENOTSUP;
    }
    *val = (struct sensor_value){.val1 = (int)atomic_clear(&clicks) * 2 * 360 / DT_INST_PROP(0, steps)};
    return 0;
}
static DEVICE_API(sensor, wheel_api) = {
    .trigger_set = wheel_trigger_set,
    .sample_fetch = wheel_fetch,
    .channel_get = wheel_get,
};

static int wheel_init(const struct device *dev) {
    static struct gpio_callback closed_cb;
    if (!gpio_is_ready_dt(&line[0])) {
        return -ENODEV;
    }
    for (int i = 0; i < 2; i++) {
        gpio_pin_configure(line[i].port, line[i].pin, GPIO_INPUT | GPIO_PULL_UP);
    }
    gpio_init_callback(&closed_cb, closed_isr, BIT(line[0].pin) | BIT(line[1].pin));
    gpio_add_callback(line[0].port, &closed_cb);
    clock_init();
    pulled = true;
    k_busy_wait(SETTLE_US);
    seen = lines();
    move(); /* 止まっていれば、QUIET_MS 後に自分で休む */
    return 0;
}
DEVICE_DT_INST_DEFINE(0, wheel_init, NULL, NULL, NULL, POST_KERNEL, CONFIG_SENSOR_INIT_PRIORITY, &wheel_api);
