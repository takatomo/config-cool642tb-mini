/* SPDX-License-Identifier: MIT */
/* USB給電から電池へ移った直後だけを観測。PM、充電、出力先、登録、NVS は操作しない。 */
#include <errno.h>
#include <stdio.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/sys/crc.h>
#include <zmk/workqueue.h>
#include <hal/nrf_clock.h>
#include <hal/nrf_power.h>
#include <hal/nrf_saadc.h>
#include "rail_trace.h"
#include "rail_model.h"

BUILD_ASSERT(IS_ENABLED(CONFIG_ADC_NRFX_SAADC) && IS_ENABLED(CONFIG_SOC_NRF52840));
BUILD_ASSERT(IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL));
BUILD_ASSERT(IS_ENABLED(CONFIG_ZMK_LOW_PRIORITY_WORK_QUEUE));
BUILD_ASSERT(sizeof(struct rail_sample) == 24 * sizeof(uint32_t));
#define RAIL_MAGIC 0x52544c33u

/* 再起動前の状態は表示にだけ用いる。電源断では失われる。 */
struct rail_record {
    uint32_t magic, seq;
    struct rail_sample data;
    uint32_t crc;
};
static volatile struct rail_record __noinit saved[2];
static uint32_t serial;
static struct rail_sample live, prior;
static bool prior_valid, ready;
static struct k_spinlock lock;
static const struct device *const adc = DEVICE_DT_GET(DT_NODELABEL(adc));
static int channel_status = -ENODEV;
static uint32_t next_read, baseline, prior_serial;
static uint8_t usb_attempts;

static uint32_t checksum(const struct rail_sample *s, uint32_t seq) {
    return crc32_ieee((const uint8_t *)s, sizeof(*s)) ^ RAIL_MAGIC ^ seq;
}

static void restore(void) {
    for (unsigned i = 0; i < 2; ++i) {
        uint32_t n = saved[i].seq;
        struct rail_sample s = saved[i].data;
        if (saved[i].magic == RAIL_MAGIC && (n & 1u) == i &&
            saved[i].crc == checksum(&s, n) && (s.clocks & RAIL_NO_USB) &&
            (!prior_valid || (int32_t)(n - serial) > 0)) {
            prior_valid = true;
            prior = s;
            serial = n;
        }
    }
}

static void commit(const struct rail_sample *sample) {
    uint32_t n = ++serial;
    volatile struct rail_record *r = &saved[n & 1u];
    r->magic = 0;
    r->data = *sample;
    r->seq = n;
    r->crc = checksum(sample, n);
    r->magic = RAIL_MAGIC;
}

/* ブートローダー通過後の値を保存。共有の RESETREAS は消去しない。 */
void rail_boot(uint32_t reason, uint8_t streak, int fault) {
    restore();
    if (prior_valid) {
        if (!prior.restarts) {
            prior.first_reset = reason;
            prior.first_streak = streak;
            prior.fault_plus_one = (uint32_t)(fault + 1);
        }
        if (prior.restarts < UINT32_MAX) prior.restarts++;
        commit(&prior);
        prior_serial = serial;
    }
}

static void preserve(void) {
    /* 電池だけで再起動が続いても最初の切断を残す。 */
    if (!(live.clocks & RAIL_NO_USB) ||
        (prior_valid && !(live.clocks & RAIL_SEEN_USB))) return;
    commit(&live);
}

static uint32_t power_irq(void) {
    /* 読み取りのみ。共有の割り込みを制御したりイベントを消したりしない。 */
    return (uint32_t)NVIC_GetEnableIRQ(CLOCK_POWER_IRQn) |
           ((uint32_t)NVIC_GetPendingIRQ(CLOCK_POWER_IRQn) << 1) |
           ((uint32_t)NVIC_GetActive(CLOCK_POWER_IRQn) << 2) |
           ((NRF_CLOCK->EVENTS_HFCLKSTARTED & 1u) << 3) |
           ((NRF_POWER->EVENTS_USBDETECTED & 1u) << 4) |
           ((NRF_POWER->EVENTS_USBREMOVED & 1u) << 5) |
           ((NRF_POWER->EVENTS_USBPWRRDY & 1u) << 6);
}

static bool vbus(void) {
    return nrf_power_usbregstatus_vbusdet_get(NRF_POWER);
}

int rail_lf_source(void) {
    nrf_clock_lfclk_t src;
    if (!nrf_clock_is_running(NRF_CLOCK, NRF_CLOCK_DOMAIN_LFCLK, &src)) return -1;
    return src == NRF_CLOCK_LFCLK_XTAL ? 1 : 0;
}

/* 既存の電池ドライバーは論理ch0 (AIN7)。ここでは論理ch1の内部VDD入力だけを使う。 */
static int vdd(void) {
    if (channel_status) return channel_status;
    int16_t sample = 0;
    const struct adc_sequence seq = {
        .channels = BIT(1), .buffer = &sample, .buffer_size = sizeof(sample), .resolution = 12,
    };
    int ret = adc_read(adc, &seq);
    if (ret) return ret;
    int32_t mv = sample;
    ret = adc_raw_to_millivolts(adc_ref_internal(adc), ADC_GAIN_1_6, 12, &mv);
    return ret ? ret : mv;
}

/* USB設定と同じシステムキューでは時刻だけを更新し、測定の完了を待たない。 */
static void heartbeat(struct k_work *work) {
    ARG_UNUSED(work);
    k_spinlock_key_t key = k_spin_lock(&lock);
    uint32_t elapsed = k_uptime_get_32() - live.edge;
    if (!vbus() && (live.clocks & (RAIL_NO_USB | RAIL_RETURNED | RAIL_DONE)) == RAIL_NO_USB &&
        elapsed <= RAIL_HORIZON) {
        live.work_ms = elapsed;
        preserve();
    }
    k_spin_unlock(&lock, key);
}
static K_WORK_DEFINE(heartbeat_work, heartbeat);

/* ADCはZMKの電池残量と同じ低優先度キュー。切替をまたいだ読取値を除外する。 */
static void probe(struct k_work *work) {
    ARG_UNUSED(work);
    k_spinlock_key_t key = k_spin_lock(&lock);
    bool bus = vbus();
    uint32_t edge = live.edge;
    uint32_t elapsed = k_uptime_get_32() - edge;
    bool active = (live.clocks & (RAIL_NO_USB | RAIL_RETURNED | RAIL_DONE)) == RAIL_NO_USB;
    bool measure = bus ? usb_attempts > 0 : active && elapsed <= RAIL_HORIZON && elapsed >= next_read;
    k_spin_unlock(&lock, key);
    if (!measure) return;
    int mv = vdd();
    key = k_spin_lock(&lock);
    if (vbus() == bus && edge == live.edge) {
        if (bus) {
            if (usb_attempts) usb_attempts--;
            if (mv > 0 && mv <= 3700) {
                baseline = (uint32_t)mv;
                usb_attempts = 0;
                if (!(live.clocks & RAIL_NO_USB)) live.adc_error = 0;
            }
            if (!(live.clocks & RAIL_NO_USB)) rail_voltage(&live, true, mv);
        } else if (!(live.clocks & (RAIL_RETURNED | RAIL_DONE))) {
            rail_voltage(&live, false, mv);
            next_read = elapsed + (elapsed < 1000 ? 100 : 500);
            preserve();
        }
    }
    k_spin_unlock(&lock, key);
}
static K_WORK_DEFINE(probe_work, probe);

static void poll_rail(struct k_timer *timer) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    bool bus = vbus();
    bool returned = bus && (live.clocks & (RAIL_SEEN_USB | RAIL_NO_USB | RAIL_RETURNED)) ==
                           (RAIL_SEEN_USB | RAIL_NO_USB);
    bool new_edge = !bus && (!(live.clocks & RAIL_NO_USB) || (live.clocks & RAIL_RETURNED));
    if (new_edge) next_read = 0;
    bool run = rail_tick(&live, k_uptime_get_32(), bus,
                         nrf_clock_hf_is_running(NRF_CLOCK, NRF_CLOCK_HFCLK_HIGH_ACCURACY),
                         rail_lf_source(), baseline);
    if (returned) live.return_irq = power_irq();
    if (!bus) {
        baseline = 0;
        usb_attempts = 3;
    }
    bool submit = bus ? usb_attempts > 0 : run && live.irq_ms >= next_read;
    if (!bus || !(live.clocks & RAIL_NO_USB)) live.power_irq = power_irq();
    if (!bus || returned) preserve();
    k_spin_unlock(&lock, key);
    if (!bus && run) (void)k_work_submit(&heartbeat_work);
    if (submit) (void)k_work_submit_to_queue(zmk_workqueue_lowprio_work_q(), &probe_work);
    if (!run) {
        k_timer_stop(timer);
        /* 給電の復帰と停止が重なった場合は次の抜去に備え直す。 */
        key = k_spin_lock(&lock);
        bool rearm = (live.clocks & RAIL_RETURNED) || !(live.clocks & RAIL_DONE) || vbus();
        k_spin_unlock(&lock, key);
        if (rearm) k_timer_start(timer, K_MSEC(20), K_MSEC(100));
    }
}
static K_TIMER_DEFINE(rail_timer, poll_rail, NULL);

void rail_note(char kind, uint8_t side, uint8_t value, uint8_t detail, bool usb) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    bool resume = false;
    if (!ready || usb != vbus()) {
        k_spin_unlock(&lock, key);
        return;
    }
    if (!usb) {
        if (!(live.clocks & RAIL_NO_USB) || (live.clocks & RAIL_RETURNED)) {
            rail_edge(&live, k_uptime_get_32(), baseline);
            baseline = 0;
            usb_attempts = 3;
            next_read = 0;
            resume = true;
        }
        if ((live.clocks & RAIL_DONE) || k_uptime_get_32() - live.edge > RAIL_HORIZON) {
            k_spin_unlock(&lock, key);
            return;
        }
        if (kind == 'U') live.usb_event = value + 1u;
        if (kind == 'I' && side == 2) live.left_interval = value;
        live.last_event = k_uptime_get_32() - live.edge;
        live.power_irq = power_irq();
        rail_failure(&live, kind, side, value, detail);
        preserve();
    } else if (kind == 'U') {
        /* 電池上での再起動後、USBを戻すだけで古い記録を上書きしない。 */
        if (live.clocks & RAIL_NO_USB) {
            if (!(live.clocks & RAIL_RETURNED)) {
                live.clocks |= RAIL_RETURNED;
                live.return_irq = power_irq();
                preserve();
            }
        }
        live.clocks |= RAIL_SEEN_USB;
        resume = true;
    }
    k_spin_unlock(&lock, key);
    if (resume) k_timer_start(&rail_timer, K_MSEC(20), K_MSEC(100));
}

static int init_rail(void) {
    if (device_is_ready(adc)) {
        const struct adc_channel_cfg cfg = {
            .channel_id = 1, .gain = ADC_GAIN_1_6, .reference = ADC_REF_INTERNAL,
            .input_positive = NRF_SAADC_INPUT_VDD,
            .acquisition_time = ADC_ACQ_TIME(ADC_ACQ_TIME_MICROSECONDS, 40),
        };
        channel_status = adc_channel_setup(adc, &cfg);
    }
    k_spinlock_key_t key = k_spin_lock(&lock);
    usb_attempts = 3;
    if (vbus()) live.clocks = RAIL_SEEN_USB;
    ready = true;
    k_spin_unlock(&lock, key);
    k_timer_start(&rail_timer, K_MSEC(20), K_MSEC(100));
    return 0;
}
SYS_INIT(init_rail, APPLICATION, 1);

void rail_meta(bool previous, char *out, size_t size) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    bool valid = ready && (!previous || prior_valid);
    struct rail_sample s = previous ? prior : live;
    uint32_t n = previous ? prior_serial : serial;
    k_spin_unlock(&lock, key);
    if (!valid) {
        snprintf(out, size, "err radio");
        return;
    }
    snprintf(out, size, "ok meta %u %u %u %u %u %u %u %u %u %u", (unsigned)previous,
             n, s.host_ms, s.left_ms, s.first_reset, s.first_streak, s.fault_plus_one,
             s.restarts, s.lf_other, s.return_irq);
}

void rail_report(bool previous, char *out, size_t size) {
    k_spinlock_key_t key = k_spin_lock(&lock);
    bool valid = ready && (!previous || prior_valid);
    struct rail_sample s = previous ? prior : live;
    k_spin_unlock(&lock, key);
    if (!valid) {
        snprintf(out, size, "err radio");
        return;
    }
    snprintf(out, size, "ok rail %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u",
             (unsigned)previous, s.edge, s.irq_ms, s.work_ms, s.usb_mv, s.low_mv, s.last_mv,
             s.samples, s.clocks, s.host, s.left, s.usb_event, s.adc_error,
             s.other, s.left_interval, s.power_irq, s.last_event);
}
