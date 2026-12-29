/*
 * nakano 設定モジュール：数値の設定の一覧と保存
 *
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include "cfg_settings.h"
#include "link_rest.h"

LOG_MODULE_REGISTER(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

/* 休んでいる間だけ左右の通信を減らすまでの秒数の初期値 */
#ifdef CONFIG_NAKANO_LINK_REST_SEC
#define NAKANO_LINK_REST_SEC CONFIG_NAKANO_LINK_REST_SEC
#else
#define NAKANO_LINK_REST_SEC 10
#endif

#ifndef CONFIG_PMW3610_CPI
#define CONFIG_PMW3610_CPI 600
#endif
#ifndef CONFIG_PMW3610_AUTOMOUSE_TIMEOUT_MS
#define CONFIG_PMW3610_AUTOMOUSE_TIMEOUT_MS 800
#endif
#ifndef CONFIG_PMW3610_SCROLL_TICK
#define CONFIG_PMW3610_SCROLL_TICK 16
#endif

/* オートマウスレイヤー・スクロールレイヤーの初期値は、トラックボールのデバイスツリーの値 */
#if DT_HAS_COMPAT_STATUS_OKAY(nakano_pmw3610)
#define TB_NODE DT_INST(0, nakano_pmw3610)
#define TB_AM_LAYER_DEF (DT_PROP(TB_NODE, automouse_layer) > 0 ? DT_PROP(TB_NODE, automouse_layer) : 0)
#define TB_SCR_BIT(node, prop, idx) | (1 << (2 * DT_PROP_BY_IDX(node, prop, idx)))
#define TB_SCR_DEF (0 DT_FOREACH_PROP_ELEM(TB_NODE, scroll_layers, TB_SCR_BIT))
#else
#define TB_AM_LAYER_DEF 0
#define TB_SCR_DEF 0
#endif
/* オートマウスに入る動きの大きさ・PC に送る回数の初期値は、右手の .conf の値 */
#ifdef CONFIG_PMW3610_MOVEMENT_THRESHOLD
#define TB_AM_THR_DEF CONFIG_PMW3610_MOVEMENT_THRESHOLD
#else
#define TB_AM_THR_DEF 5
#endif
/* 単発の移動もすぐ送る。125_SW のままなら TailTune で 125 Hz にも戻せる。 */
#define TB_RATE_DEF (IS_ENABLED(CONFIG_PMW3610_POLLING_RATE_250) || \
                     IS_ENABLED(CONFIG_PMW3610_POLLING_RATE_125_SW))
/* センサーの向きの初期値は、右手の .conf の CONFIG_PMW3610_ORIENTATION_* */
#define TB_ROT_DEF                                                                                 \
    (IS_ENABLED(CONFIG_PMW3610_ORIENTATION_90)    ? 1                                              \
     : IS_ENABLED(CONFIG_PMW3610_ORIENTATION_180) ? 2                                              \
     : IS_ENABLED(CONFIG_PMW3610_ORIENTATION_270) ? 3                                              \
                                                  : 0)

struct setting_def {
    const char *key;
    int32_t min, max, def, step;
    void (*on_change)(void);
};

/* 未実装の機能のときに使われる空の関数（各機能のファイルで同名の関数があればそちらが使われる） */
__weak void nakano_trackball_settings_changed(void) {}
__weak void nakano_power_settings_changed(void) {}
__weak void nakano_battery_settings_changed(void) {}
__weak void nakano_os_changed(void) {}

static const struct setting_def defs[NS_COUNT] = {
    [NS_TB_CPI] = {"tb.cpi", 200, 3200, CONFIG_PMW3610_CPI, 200, nakano_trackball_settings_changed},
    [NS_TB_SPEED] = {"tb.speed", 10, 400, 100, 1, NULL},
    [NS_TB_ACCEL] = {"tb.accel", 0, 10, 0, 1, NULL},
    [NS_TB_AM_ON] = {"tb.am_on", 0, 1, (TB_AM_LAYER_DEF > 0), 1, nakano_trackball_settings_changed},
    [NS_TB_AM_MS] = {"tb.am_ms", 100, 5000, CONFIG_PMW3610_AUTOMOUSE_TIMEOUT_MS, 50,
                     nakano_trackball_settings_changed},
    [NS_TB_SCROLL_DIV] = {"tb.scroll_div", 2, 64, CONFIG_PMW3610_SCROLL_TICK, 1,
                          nakano_trackball_settings_changed},
    [NS_TB_SCROLL_INV] = {"tb.scroll_inv", 0, 1, 0, 1, NULL},
    [NS_TB_SMART] = {"tb.smart", 0, 3, IS_ENABLED(CONFIG_PMW3610_SMART_ALGORITHM), 1,
                     nakano_trackball_settings_changed},
    [NS_TB_AWAKE] = {"tb.awake", 0, 1, IS_ENABLED(CONFIG_PMW3610_FORCE_AWAKE), 1,
                     nakano_trackball_settings_changed},
    [NS_TB_SQUAL_MIN] = {"tb.squal_min", 0, 150, 0, 1, nakano_trackball_settings_changed},
    [NS_TB_JITTER] = {"tb.jitter", 0, 30, 0, 1, nakano_trackball_settings_changed},
    [NS_TB_AM_LAYER] = {"tb.am_layer", 0, 15, TB_AM_LAYER_DEF, 1, nakano_trackball_settings_changed},
    [NS_TB_ROT] = {"tb.rot", 0, 3, TB_ROT_DEF, 1, nakano_trackball_settings_changed},
    [NS_TB_HSCROLL_INV] = {"tb.hscroll_inv", 0, 1, 0, 1, NULL},
    [NS_TB_AM_THR] = {"tb.am_thr", 0, 50, TB_AM_THR_DEF, 1, nakano_trackball_settings_changed},
    [NS_TB_RATE] = {"tb.rate", 0, 1, TB_RATE_DEF, 1, nakano_trackball_settings_changed},
    [NS_TB_PREC_LAYERS] = {"tb.prec_layers", 0, 0xFFFF, 0, 1, NULL},
    [NS_TB_PREC_PCT] = {"tb.prec_pct", 10, 100, 35, 5, NULL},
    [NS_TB_BM_TICK] = {"tb.bm_tick", 5, 200, 30, 1, NULL},
    [NS_TB_GS_THR] = {"tb.gs_thr", 5, 200, 30, 1, NULL},
    [NS_TB_SNAP] = {"tb.snap", 0, 2, 0, 1, NULL},
    [NS_TB_AM_EXIT] = {"tb.am_exit", 0, 7, 0, 1, nakano_trackball_settings_changed},
    [NS_TB_SCR_MODES] = {"tb.scr_modes", 0, 0x3FFFFFFF, TB_SCR_DEF, 1,
                         nakano_trackball_settings_changed},
    [NS_ENC_MODE] = {"enc.mode", 0, 7, 0, 1, NULL},
    [NS_ENC_INV] = {"enc.inv", 0, 1, 0, 1, NULL},
    [NS_ENC_TAPS] = {"enc.taps", 1, 5, 1, 1, NULL},
    [NS_HOST_JIS] = {"host.jis", 0, 1, CONFIG_NAKANO_HOST_JIS_DEFAULT, 1, NULL},
    [NS_HOST_IME] = {"host.ime", 0, 1, 1, 1, NULL},
    [NS_OS_MAC] = {"os.mac", 0, 1, 0, 1, nakano_os_changed},
    [NS_OS_SWAP] = {"os.swap", 0, 1, 0, 1, NULL},
    [NS_OS_LAYER] = {"os.layer", 0, 15, 0, 1, nakano_os_changed},
    [NS_PWR_LINK_REST] = {"pwr.link_rest", 0, 1, IS_ENABLED(CONFIG_NAKANO_LINK_REST), 1, nakano_link_settings_changed},
    [NS_PWR_LINK_REST_S] = {"pwr.link_rest_s", 5, 600, NAKANO_LINK_REST_SEC, 1, nakano_link_settings_changed},
    [NS_PWR_SLEEP_MIN] = {"pwr.sleep_min", 0, 240, 0, 1, nakano_power_settings_changed},
    [NS_BAT_MODE] = {"bat.mode", 0, 2, 0, 1, nakano_battery_settings_changed},
    [NS_BAT_MIN_MV] = {"bat.min_mv", 1000, 4500, 1950, 10, nakano_battery_settings_changed},
    [NS_BAT_MAX_MV] = {"bat.max_mv", 1000, 4500, 2350, 10, nakano_battery_settings_changed},
    [NS_BAT_AVG] = {"bat.avg", 1, 10, 5, 1, nakano_battery_settings_changed},
    [NS_LED_BOOT] = {"led.boot", 0, 2, 1, 1, nakano_battery_settings_changed},
    [NS_BAT_REPORT] = {"bat.report", 0, 2, 0, 1, NULL},
};

static int32_t values[NS_COUNT];

static int32_t clamp_step(int idx, int32_t v) {
    const struct setting_def *d = &defs[idx];
    if (v < d->min) {
        v = d->min;
    }
    if (v > d->max) {
        v = d->max;
    }
    if (d->step > 1) {
        v = d->min + ((v - d->min + d->step / 2) / d->step) * d->step;
        if (v > d->max) {
            v = d->max;
        }
    }
    return v;
}

int32_t nakano_setting_get(enum nakano_setting_id id) {
    return (id < NS_COUNT) ? values[id] : 0;
}

int nakano_setting_find(const char *key) {
    for (int i = 0; i < NS_COUNT; i++) {
        if (!strcmp(defs[i].key, key)) {
            return i;
        }
    }
    return -ENOENT;
}

const char *nakano_setting_key(int idx) { return (idx >= 0 && idx < NS_COUNT) ? defs[idx].key : NULL; }

int32_t nakano_setting_get_by_index(int idx) { return values[idx]; }

void nakano_setting_range(int idx, int32_t *min, int32_t *max, int32_t *def) {
    *min = defs[idx].min;
    *max = defs[idx].max;
    *def = defs[idx].def;
}

static void save_one(int idx) {
#if !IS_ENABLED(CONFIG_SETTINGS)
    return;
#endif
    char name[32];
    snprintf(name, sizeof(name), "nakano/s/%s", defs[idx].key);
    int err = settings_save_one(name, &values[idx], sizeof(values[idx]));
    if (err) {
        LOG_WRN("failed to save %s: %d", defs[idx].key, err);
    }
}

int nakano_setting_set_by_index(int idx, int32_t value, int32_t *applied) {
    if (idx < 0 || idx >= NS_COUNT) {
        return -ENOENT;
    }
    if (value < defs[idx].min || value > defs[idx].max) {
        return -EINVAL;
    }
    value = clamp_step(idx, value);
    if (value != values[idx]) {
        values[idx] = value;
        save_one(idx); /* 同じ値なら保存しない（フラッシュの消耗を避ける） */
        if (defs[idx].on_change) {
            defs[idx].on_change();
        }
    }
    if (applied) {
        *applied = values[idx];
    }
    return 0;
}

int nakano_setting_set_key(const char *key, int32_t value) {
    return nakano_setting_set_by_index(nakano_setting_find(key), value, NULL);
}

void nakano_settings_reset_all(void) {
    for (int i = 0; i < NS_COUNT; i++) {
        if (values[i] != defs[i].def) {
            values[i] = defs[i].def;
            save_one(i);
        }
    }
    nakano_trackball_settings_changed();
    nakano_power_settings_changed();
    nakano_battery_settings_changed(); /* 電池・LED の設定も、すぐ使い・左手へ送る */
    nakano_os_changed();
}

#if IS_ENABLED(CONFIG_SETTINGS)
/* 読み戻し：Zephyr の settings は "nakano/s/<キー>" の "<キー>" 部分を name に渡してくる */
static int s_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    int idx = nakano_setting_find(name);
    if (idx < 0) {
        return 0; /* 今のファームにない設定（古い版の名残など）は無視 */
    }
    int32_t v;
    if (len != sizeof(v) || read_cb(cb_arg, &v, sizeof(v)) != sizeof(v)) {
        return -EINVAL;
    }
    values[idx] = clamp_step(idx, v);
    return 0;
}

static int s_commit(void) {
    nakano_trackball_settings_changed();
    nakano_power_settings_changed();
    nakano_os_changed();
    return 0;
}

#endif

static int s_init(void) {
    for (int i = 0; i < NS_COUNT; i++) {
        values[i] = defs[i].def;
    }
    return 0;
}

/* 保存値を読み込む前に既定値を入れておく */
SYS_INIT(s_init, APPLICATION, 0);

#if IS_ENABLED(CONFIG_SETTINGS)
SETTINGS_STATIC_HANDLER_DEFINE(nakano_values, "nakano/s", NULL, s_set, s_commit, NULL);
#else
/* settings がない（試験用ビルドなど）ときは、既定値のまま各機能に反映する */
static int s_apply_defaults(void) {
    nakano_trackball_settings_changed();
    nakano_power_settings_changed();
    nakano_os_changed();
    return 0;
}
SYS_INIT(s_apply_defaults, APPLICATION, 99);
#endif
