/*
 * nakano 設定モジュール：トラックボール
 *
 *  - CPI・オートマウス・スクロールの細かさ → ドライバに渡す（pmw3610_runtime.h）
 *  - 速さ・加速・スクロールの向き → この入力加工（input processor）で、センサーの値を PC に送る前に変える
 *
 * 入力加工は ZMK 本体の正式な拡張の仕組み。右手の overlay で trackball_listener に付けている。
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT nakano_input_processor_runtime

#include <stdlib.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/input/input.h>
#include <zephyr/sys/util.h>

#include <drivers/input_processor.h>

#include "cfg_settings.h"
#include <zmk/keymap.h>

#if DT_NODE_EXISTS(DT_NODELABEL(trackball)) && DT_NODE_HAS_COMPAT(DT_NODELABEL(trackball), nakano_pmw3610)
#include <pmw3610_runtime.h>
#define HAVE_PMW3610_RUNTIME 1
#endif

void nakano_ball_apply(void);

void nakano_trackball_settings_changed(void) {
    nakano_ball_apply(); /* ボールのモード・ジェスチャー・直線補正・オートマウスの戻り方（ball_rt.c） */
#ifdef HAVE_PMW3610_RUNTIME
    pmw3610_runtime_set_cpi(nakano_setting_get(NS_TB_CPI));
    pmw3610_runtime_set_scroll_tick(nakano_setting_get(NS_TB_SCROLL_DIV));
    pmw3610_runtime_set_automouse(nakano_setting_get(NS_TB_AM_ON) != 0,
                                  nakano_setting_get(NS_TB_AM_MS));
    pmw3610_runtime_set_smart_mode(nakano_setting_get(NS_TB_SMART));
    pmw3610_runtime_set_force_awake(nakano_setting_get(NS_TB_AWAKE) != 0);
    pmw3610_runtime_set_squal_min(nakano_setting_get(NS_TB_SQUAL_MIN));
    pmw3610_runtime_set_jitter(nakano_setting_get(NS_TB_JITTER));
#ifdef PMW3610_RUNTIME_HAS_LAYERS
    pmw3610_runtime_set_automouse_layer(nakano_setting_get(NS_TB_AM_LAYER));
    pmw3610_runtime_set_scroll_modes(nakano_setting_get(NS_TB_SCR_MODES));
#endif
#ifdef PMW3610_RUNTIME_HAS_ORIENTATION
    pmw3610_runtime_set_orientation(nakano_setting_get(NS_TB_ROT));
#endif
#ifdef PMW3610_RUNTIME_HAS_AM_THRESHOLD
    pmw3610_runtime_set_automouse_threshold(nakano_setting_get(NS_TB_AM_THR));
#endif
#ifdef PMW3610_RUNTIME_HAS_REPORT_RATE
    pmw3610_runtime_set_report_250(nakano_setting_get(NS_TB_RATE) == 1);
#endif
#endif
}

/*
 * 速さと加速の計算（1000倍の固定小数点）
 *   倍率 = 速さ% × 加速係数
 *   加速係数 = 1 + 加速 × 0.04 × (1回の移動量 − 1)、ただし最大 4 倍
 *   （ゆっくり動かすと速さ%どおり、速く弾くほど大きく動く）
 * 割り切れない端数は次の移動に持ち越す（ゆっくり動かしても動きが消えないように）
 */
int32_t nakano_tb_scale(int32_t value, int32_t speed_pct, int32_t accel, int32_t *remainder) {
    int32_t mag = abs(value);
    int32_t acc = 1000 + MIN(accel * 40 * MAX(0, mag - 1), 3000);
    int64_t scaled = (int64_t)value * speed_pct * 10 * acc / 1000 + *remainder;
    int32_t out = (int32_t)(scaled / 1000);
    *remainder = (int32_t)(scaled % 1000);
    return out;
}

/* 精密モードのレイヤーがオンか（ビットはレイヤーの ID。スクロールのレイヤーと同じ） */
bool nakano_tb_precision_active(void) {
    int32_t prec = nakano_setting_get(NS_TB_PREC_LAYERS);
    for (int i = 0; prec && i < 16; i++) {
        if ((prec & BIT(i)) && zmk_keymap_layer_active(i)) {
            return true;
        }
    }
    return false;
}

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

static int32_t rem_x, rem_y;

static int ip_handle_event(const struct device *dev, struct input_event *event, uint32_t param1,
                           uint32_t param2, struct zmk_input_processor_state *state) {
    if (event->type != INPUT_EV_REL) {
        return ZMK_INPUT_PROC_CONTINUE;
    }

    switch (event->code) {
    case INPUT_REL_X:
    case INPUT_REL_Y: {
        int32_t speed = nakano_setting_get(NS_TB_SPEED);
        int32_t accel = nakano_setting_get(NS_TB_ACCEL);
        /* 精密モード：決めたレイヤーがオンの間は遅くする（加速もかけない） */
        if (nakano_tb_precision_active()) {
            speed = speed * nakano_setting_get(NS_TB_PREC_PCT) / 100;
            accel = 0;
        }
        if (speed == 100 && accel == 0) {
            break; /* 変更なし */
        }
        int32_t *rem = (event->code == INPUT_REL_X) ? &rem_x : &rem_y;
        event->value = nakano_tb_scale(event->value, speed, accel, rem);
        break;
    }
    case INPUT_REL_WHEEL:
        if (nakano_setting_get(NS_TB_SCROLL_INV)) {
            event->value = -event->value;
        }
        break;
    case INPUT_REL_HWHEEL:
        if (nakano_setting_get(NS_TB_HSCROLL_INV)) {
            event->value = -event->value;
        }
        break;
    default:
        break;
    }
    return ZMK_INPUT_PROC_CONTINUE;
}

static const struct zmk_input_processor_driver_api ip_api = {
    .handle_event = ip_handle_event,
};

#define IP_INST(n)                                                                                 \
    DEVICE_DT_INST_DEFINE(n, NULL, NULL, NULL, NULL, POST_KERNEL,                                  \
                          CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &ip_api);

DT_INST_FOREACH_STATUS_OKAY(IP_INST)

#endif
