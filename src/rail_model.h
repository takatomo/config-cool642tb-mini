/* SPDX-License-Identifier: MIT */
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* すべて32ビットの数値。電圧は SoC の VDD (mV) で、電池そのものとは異なる。 */
struct rail_sample {
    uint32_t edge, irq_ms, work_ms, usb_mv, low_mv, last_mv, samples;
    uint32_t clocks, host, left, usb_event, adc_error;
    uint32_t other, left_interval, power_irq, last_event;
    uint32_t host_ms, left_ms, first_reset, first_streak, fault_plus_one, restarts;
    uint32_t lf_other, return_irq;
};
enum {
    RAIL_SEEN_USB = 1, RAIL_NO_USB = 2, RAIL_RETURNED = 4, RAIL_DONE = 8,
    RAIL_LF_RUNNING = 16, RAIL_LF_XTAL = 32, RAIL_HF_SEEN = 64, RAIL_HF_IDLE = 128,
};
#define RAIL_HORIZON 12000u

static inline void rail_edge(struct rail_sample *s, uint32_t ms, uint32_t usb_mv) {
    uint32_t seen = s->clocks & RAIL_SEEN_USB;
    *s = (struct rail_sample){.edge=ms, .usb_mv=usb_mv, .clocks=seen | RAIL_NO_USB};
}

/* 電池への切替から12秒間だけ観測。USBのイベントが届かない場合もタイマーから記録。 */
static inline bool rail_tick(struct rail_sample *s, uint32_t now, bool bus, bool hf, int lf,
                             uint32_t usb_mv) {
    if (bus) {
        if (s->clocks & RAIL_NO_USB) {
            s->clocks |= RAIL_RETURNED;
        }
        s->clocks |= RAIL_SEEN_USB;
        return true;
    }
    if (!(s->clocks & RAIL_NO_USB) || (s->clocks & RAIL_RETURNED)) {
        rail_edge(s, now, usb_mv);
    }
    s->irq_ms = now - s->edge;
    if (lf >= 0) s->clocks |= RAIL_LF_RUNNING;
    if (lf == 1) s->clocks |= RAIL_LF_XTAL;
    else s->lf_other |= lf < 0 ? 2u : 1u;
    s->clocks |= hf ? RAIL_HF_SEEN : RAIL_HF_IDLE;
    if (s->irq_ms >= RAIL_HORIZON) {
        s->clocks |= RAIL_DONE;
        return false;
    }
    return true;
}

static inline void rail_voltage(struct rail_sample *s, bool bus, int mv) {
    if (mv <= 0 || mv > 3700) {
        s->adc_error = (mv < 0 && mv >= -4095) ? (uint32_t)(-mv) : 4096u;
        return;
    }
    if (bus) {
        s->usb_mv = (uint32_t)mv;
    } else {
        s->last_mv = (uint32_t)mv;
        if (!s->samples || s->low_mv > (uint32_t)mv) s->low_mv = (uint32_t)mv;
        s->samples++;
    }
}

/* 最初の失敗だけを保存し、後続の再接続で上書きしない。 */
static inline void rail_failure(struct rail_sample *s, char type, uint8_t side,
                                uint8_t value, uint8_t detail) {
    uint32_t *field = side == 1 ? &s->host : side == 2 ? &s->left : &s->other;
    if (!*field && (type == 'D' || (type=='C' && value) ||
                             (type=='S' && (detail || value < 2)))) {
        *field = (uint32_t)(uint8_t)type << 16 | (uint32_t)value << 8 | detail;
        if (side == 1) s->host_ms = s->last_event;
        if (side == 2) s->left_ms = s->last_event;
    }
}
