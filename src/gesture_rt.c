/*
 * nakano 設定モジュール：ジェスチャー（キーを押したままボールを転がすと、転がした向きの動作をする）
 *
 * キーマップでは &nkgs <番号>（1〜4）で割り当てる。1 つのジェスチャーに動作を 5 つ決められる：
 *   押して離しただけ（ボールを動かさなかった）／右／左／上／下
 * 押している間はポインタは動かない。決めた量（tb.gs_thr）だけ転がした時点で、その向きの動作を 1 回送る
 * （1 回押す間に 1 回だけ）。動作の形はタップダンスと同じ（act.h。種類は nktd ノードの behaviors の並び）。
 *
 * 設定アプリの命令（gs …。版数 12 から）：
 *   gs info              → ok gs info <数>
 *   gs get <番号>        → ok gs <番号> <押しただけ> <右> <左> <上> <下>（各動作は 種類:16進の値。なしは -）
 *   gs set <番号> <押しただけ> <右> <左> <上> <下>
 *   gs clear <番号>
 * 保存：nakano/gs/<番号>
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT nakano_behavior_gesture

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/behavior_queue.h>

#include "act.h"
#include "ball_rt.h"
#include "cfg_settings.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#define SLOTS 4
#define ACTS 5 /* 押しただけ・右・左・上・下 */

struct gsact {
    uint8_t kind; /* 0 = なし、1 から = 種類の番号 + 1 */
    uint32_t val;
} __packed;

struct gsslot {
    struct gsact a[ACTS];
} __packed;

static struct gsslot slots[SLOTS];

static struct {
    int slot; /* -1 = 押していない */
    int32_t x, y;
    bool fired;
    struct zmk_behavior_binding_event ev;
} st = {.slot = -1};

static bool loading_test;

static void fire(int act) {
    const struct gsact *a = &slots[st.slot].a[act];
    struct zmk_behavior_binding b;
    if (!nakano_act_binding(a->kind, a->val, &b)) {
        return;
    }
    struct zmk_behavior_binding_event ev = st.ev;
    ev.timestamp = k_uptime_get();
    zmk_behavior_queue_add(&ev, b, true, 10);
    zmk_behavior_queue_add(&ev, b, false, 0);
}

bool nakano_gs_motion(int16_t x, int16_t y) {
    if (st.slot < 0) {
        return false;
    }
    if (!st.fired) {
        st.x += x;
        st.y += y;
        int32_t thr = nakano_setting_get(NS_TB_GS_THR);
        int32_t ax = abs(st.x), ay = abs(st.y);
        if (ax >= thr || ay >= thr) {
            int dir = (ax >= ay) ? (st.x > 0 ? 1 : 2) : (st.y < 0 ? 3 : 4);
            st.fired = true;
            fire(dir);
        }
    }
    return true; /* 押している間は、ポインタを動かさない */
}

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

static int on_pressed(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    int n = binding->param1;
    if (n < 1 || n > SLOTS) {
        return ZMK_BEHAVIOR_OPAQUE;
    }
    st.slot = n - 1;
    st.x = 0;
    st.y = 0;
    st.fired = false;
    st.ev = event;
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_released(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    if (st.slot == (int)binding->param1 - 1) {
        if (!st.fired) {
            fire(0); /* 動かさずに離した */
        }
        st.slot = -1;
    }
    return ZMK_BEHAVIOR_OPAQUE;
}

#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
static const struct behavior_parameter_value_metadata param1_values[] = {
    {
        .display_name = "番号",
        .type = BEHAVIOR_PARAMETER_VALUE_TYPE_RANGE,
        .range = {.min = 1, .max = SLOTS},
    },
};
static const struct behavior_parameter_metadata_set param_sets[] = {{
    .param1_values = param1_values,
    .param1_values_len = ARRAY_SIZE(param1_values),
}};
static const struct behavior_parameter_metadata metadata = {
    .sets_len = ARRAY_SIZE(param_sets),
    .sets = param_sets,
};
#endif

static const struct behavior_driver_api gs_api = {
    .binding_pressed = on_pressed,
    .binding_released = on_released,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .parameter_metadata = &metadata,
#endif
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &gs_api);

#endif

/* ---- 保存：nakano/gs/<番号> ---- */

static void save_slot(int n) {
    if (loading_test) {
        return;
    }
#if IS_ENABLED(CONFIG_SETTINGS)
    char key[24];
    snprintf(key, sizeof(key), "nakano/gs/%d", n + 1);
    int err = settings_save_one(key, &slots[n], sizeof(slots[n]));
    if (err) {
        LOG_WRN("failed to save gesture %d: %d", n + 1, err);
    }
#endif
}

#if IS_ENABLED(CONFIG_SETTINGS)
static int gs_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    int n = atoi(name);
    struct gsslot t;
    if (n < 1 || n > SLOTS || len != sizeof(t) || read_cb(cb_arg, &t, sizeof(t)) != sizeof(t)) {
        return 0;
    }
    slots[n - 1] = t;
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(nakano_gs, "nakano/gs", NULL, gs_settings_set, NULL, NULL);
#endif

/* ---- 命令 ---- */

int nakano_gs_cmd(char *args, char *reply, size_t size) {
    if (!strcmp(args, "info")) {
        snprintf(reply, size, "ok gs info %d", SLOTS);
        return 0;
    }
    int n = 0, used = 0;
    char verb[8];
    if (sscanf(args, "%7s %d%n", verb, &n, &used) < 2 || n < 1 || n > SLOTS) {
        snprintf(reply, size, "err gs syntax");
        return 0;
    }
    struct gsslot *s = &slots[n - 1];
    if (!strcmp(verb, "get")) {
        int w = snprintf(reply, size, "ok gs %d", n);
        for (int i = 0; i < ACTS; i++) {
            w += nakano_act_format(reply + w, size - w, s->a[i].kind, s->a[i].val);
        }
        return 0;
    }
    if (!strcmp(verb, "clear")) {
        if (st.slot == n - 1) {
            st.slot = -1;
        }
        memset(s, 0, sizeof(*s));
        save_slot(n - 1);
        snprintf(reply, size, "ok gs clear %d", n);
        return 0;
    }
    if (!strcmp(verb, "set")) {
        struct gsslot t = {0};
        char *save, *tok = strtok_r(args + used, " ", &save);
        for (int i = 0; i < ACTS; i++) {
            uint8_t kind;
            uint32_t val;
            if (!tok || nakano_act_parse(tok, &kind, &val)) {
                snprintf(reply, size, "err gs act %d", i + 1);
                return 0;
            }
            t.a[i].kind = kind;
            t.a[i].val = val;
            tok = strtok_r(NULL, " ", &save);
        }
        if (st.slot == n - 1) {
            st.slot = -1;
        }
        *s = t;
        save_slot(n - 1);
        snprintf(reply, size, "ok gs set %d", n);
        return 0;
    }
    snprintf(reply, size, "err gs syntax");
    return 0;
}
