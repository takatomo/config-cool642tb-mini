/*
 * nakano 設定モジュール：ボールの動きの使い道
 *
 * センサーのドライバ（zmk-pmw3610-driver）が動きを PC に送る直前に、ここ（nakano_ball_motion）を呼ぶ。
 * 次の順に見て、使ったら PC にはポインタの動きとして送らない。
 *   1. ジェスチャー（gesture_rt.c）… ジェスチャーのキーを押している間
 *   2. ボールのモード … いちばん上のレイヤーに「矢印」「音量」などを決めてあるとき、
 *                       ボールを転がした向きと量に応じてキーを送る
 *   3. 直線補正 … ポインタのとき、動かし始めの向きが縦か横に近ければ、その向きだけに動かす
 *
 * ボールのモード（レイヤーごと。レイヤーの ID で 0〜15）：
 *   0 なし / 1 矢印 / 2 ページ（上下 = PageUp/PageDown、左右 = Home/End）/ 3 音量（上下 = 音量、左右 = 曲送り・戻し）/
 *   4 タブ（左右 = 次・前のタブ）/ 5 拡大（上 = 拡大、下 = 縮小）/ 6 元に戻す（左 = 元に戻す、右 = やり直し）/
 *   7 自分で決める（右・左・上・下の 4 つのキー）
 * Ctrl を使うもの（タブ・拡大・元に戻す）は、Mac のとき os_mode.c で ⌘ に入れ替わる。
 *
 * 設定アプリの命令（bm …。版数 12 から）：
 *   bm                         → ok bm <レイヤー0のモード>,<1>,…,<15>
 *   bm get <レイヤー>          → ok bm <レイヤー> <モード> <右> <左> <上> <下>（キーは 16 進、なしは 0）
 *   bm set <レイヤー> <モード> [<右> <左> <上> <下>]
 * 保存：nakano/bm（全レイヤー分をまとめて 1 つ）
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include <dt-bindings/zmk/keys.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/behavior_queue.h>
#include <zmk/keymap.h>

#include "ball_rt.h"
#include "cfg_settings.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#if DT_NODE_EXISTS(DT_NODELABEL(trackball)) && DT_NODE_HAS_COMPAT(DT_NODELABEL(trackball), nakano_pmw3610)
#include <pmw3610_runtime.h>
#if defined(PMW3610_RUNTIME_HAS_MOTION_HOOK) && defined(PMW3610_RUNTIME_HAS_AUTOMOUSE_EXIT)
#define HAVE_HOOK 1
#endif
#endif

#define LAYERS 16
#define DIRS 4 /* 右・左・上・下 */
#if DT_NODE_EXISTS(DT_NODELABEL(kp))
#define KP_DEV DEVICE_DT_NAME(DT_NODELABEL(kp))
#else
#define KP_DEV NULL /* キーマップで &kp を使っていない（試験など） */
#endif

enum {
    BM_NONE,
    BM_ARROW,
    BM_PAGE,
    BM_VOLUME,
    BM_TAB,
    BM_ZOOM,
    BM_UNDO,
    BM_CUSTOM,
    BM_COUNT,
};

static const uint32_t presets[BM_CUSTOM][DIRS] = {
    [BM_ARROW] = {RIGHT, LEFT, UP, DOWN},
    [BM_PAGE] = {END, HOME, PG_UP, PG_DN},
    [BM_VOLUME] = {C_NEXT, C_PREV, C_VOL_UP, C_VOL_DN},
    [BM_TAB] = {LC(TAB), LC(LS(TAB)), 0, 0},
    [BM_ZOOM] = {0, 0, LC(KP_PLUS), LC(KP_MINUS)},
    [BM_UNDO] = {LC(Y), LC(Z), 0, 0},
};

static struct bm_store {
    uint8_t mode[LAYERS];
    uint32_t keys[LAYERS][DIRS]; /* 自分で決めるときのキー（ZMK のキーの値。0 = なし） */
} bm;

static bool loading_test;

static uint32_t key_for(int layer, int dir) {
    uint8_t m = bm.mode[layer];
    if (m == BM_CUSTOM) {
        return bm.keys[layer][dir];
    }
    if (m == BM_UNDO && dir == 0 && nakano_setting_get(NS_OS_MAC)) {
        return LC(LS(Z)); /* Mac のやり直しは ⌘+Shift+Z（Ctrl は ⌘ に入れ替わる） */
    }
    return m < BM_CUSTOM ? presets[m][dir] : 0;
}

static void tap_key(uint32_t keycode) {
    if (KP_DEV == NULL) {
        return;
    }
    struct zmk_behavior_binding b = {.behavior_dev = KP_DEV, .param1 = keycode};
    struct zmk_behavior_binding_event ev = {
        .position = INT32_MAX,
        .timestamp = k_uptime_get(),
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
        .source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL,
#endif
    };
    zmk_behavior_queue_add(&ev, b, true, 10);
    zmk_behavior_queue_add(&ev, b, false, 0);
}

/* ---- ボールのモード ---- */

static int32_t acc_x, acc_y;
static int acc_layer = -1;
static int64_t acc_ms;

static bool ball_mode(int16_t x, int16_t y) {
    zmk_keymap_layer_id_t layer = zmk_keymap_layer_index_to_id(zmk_keymap_highest_layer_active());
    if (layer >= LAYERS || bm.mode[layer] == BM_NONE) {
        acc_layer = -1;
        return false;
    }
    int64_t now = k_uptime_get();
    if (acc_layer != layer || now - acc_ms > 300) { /* 止めてから動かしたら、数え直す */
        acc_x = 0;
        acc_y = 0;
        acc_layer = layer;
    }
    acc_ms = now;
    acc_x += x;
    acc_y += y;

    int32_t tick = nakano_setting_get(NS_TB_BM_TICK);
    int dir = -1;
    if (abs(acc_x) >= abs(acc_y)) {
        if (abs(acc_x) >= tick) {
            dir = acc_x > 0 ? 0 : 1;
            acc_x -= acc_x > 0 ? tick : -tick;
            acc_y = 0;
        }
    } else if (abs(acc_y) >= tick) {
        dir = acc_y < 0 ? 2 : 3; /* 上に転がすと y はマイナス */
        acc_y -= acc_y > 0 ? tick : -tick;
        acc_x = 0;
    }
    /* 1 回の読み取りで送るのは 1 つまで（勢いよく弾いても、キーが大量に出続けないように） */
    acc_x = CLAMP(acc_x, -tick, tick);
    acc_y = CLAMP(acc_y, -tick, tick);
    if (dir >= 0) {
        uint32_t k = key_for(layer, dir);
        if (k) {
            tap_key(k);
        }
    }
    return true;
}

/* ---- 直線補正 ---- */

static int32_t snap_x, snap_y;
static uint8_t snap_lock; /* 0 = まだ決めていない 1 = 横だけ 2 = 縦だけ 3 = 斜め（補正しない） */
static int64_t snap_ms;

#define SNAP_DECIDE 8    /* 動かし始めにこの量だけ動いたら向きを決める */
#define SNAP_IDLE_MS 150 /* これだけ止まったら、次の動きは新しい動かし始め */

static bool snap_on(void) {
    int32_t s = nakano_setting_get(NS_TB_SNAP);
    return s == 1 || (s == 2 && nakano_tb_precision_active());
}

static void snap(int16_t *x, int16_t *y) {
    int64_t now = k_uptime_get();
    if (now - snap_ms > SNAP_IDLE_MS) {
        snap_x = 0;
        snap_y = 0;
        snap_lock = 0;
    }
    snap_ms = now;
    if (snap_lock == 0) {
        snap_x += *x;
        snap_y += *y;
        int32_t ax = abs(snap_x), ay = abs(snap_y);
        if (ax + ay >= SNAP_DECIDE) {
            snap_lock = (ax >= 2 * ay) ? 1 : (ay >= 2 * ax) ? 2 : 3;
        }
    }
    if (snap_lock == 1) {
        *y = 0;
    } else if (snap_lock == 2) {
        *x = 0;
    }
}

bool nakano_ball_motion(int16_t *x, int16_t *y, bool pointer) {
    if (nakano_gs_motion(*x, *y)) {
        return true;
    }
    if (ball_mode(*x, *y)) {
        return true;
    }
    if (pointer && snap_on()) {
        snap(x, y);
        if (*x == 0 && *y == 0) {
            return true;
        }
    }
    return false;
}

void nakano_ball_apply(void) {
#ifdef HAVE_HOOK
    pmw3610_runtime_set_motion_hook(nakano_ball_motion);
    pmw3610_runtime_set_automouse_no_timeout((nakano_setting_get(NS_TB_AM_EXIT) & 1) != 0);
#endif
}

/* ---- 保存 ---- */

static void bm_save(void) {
    if (loading_test) {
        return;
    }
#if IS_ENABLED(CONFIG_SETTINGS)
    int err = settings_save_one("nakano/bm", &bm, sizeof(bm));
    if (err) {
        LOG_WRN("failed to save ball modes: %d", err);
    }
#endif
}

#if IS_ENABLED(CONFIG_SETTINGS)
static int bm_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    static struct bm_store t; /* 大きいのでスタックに置かない */
    if (len != sizeof(t) || read_cb(cb_arg, &t, sizeof(t)) != sizeof(t)) {
        return 0; /* 形が違う（古い版など）なら使わない */
    }
    for (int i = 0; i < LAYERS; i++) {
        if (t.mode[i] >= BM_COUNT) {
            t.mode[i] = BM_NONE;
        }
    }
    bm = t;
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(nakano_bm, "nakano/bm", NULL, bm_settings_set, NULL, NULL);
#endif

/* ---- 命令 ---- */

int nakano_bm_cmd(char *args, char *reply, size_t size) {
    while (*args == ' ') {
        args++;
    }
    if (!*args) {
        int w = snprintf(reply, size, "ok bm ");
        for (int i = 0; i < LAYERS; i++) {
            w += snprintf(reply + w, size - w, i ? ",%d" : "%d", bm.mode[i]);
        }
        return 0;
    }
    char verb[8];
    int layer = -1, used = 0;
    if (sscanf(args, "%7s %d%n", verb, &layer, &used) < 2 || layer < 0 || layer >= LAYERS) {
        snprintf(reply, size, "err bm syntax");
        return 0;
    }
    if (!strcmp(verb, "get")) {
        snprintf(reply, size, "ok bm %d %d %x %x %x %x", layer, bm.mode[layer], bm.keys[layer][0],
                 bm.keys[layer][1], bm.keys[layer][2], bm.keys[layer][3]);
        return 0;
    }
    if (!strcmp(verb, "set")) {
        char *save, *tok = strtok_r(args + used, " ", &save);
        int mode = tok ? atoi(tok) : -1;
        if (mode < 0 || mode >= BM_COUNT) {
            snprintf(reply, size, "err bm mode");
            return 0;
        }
        uint32_t keys[DIRS] = {0};
        for (int i = 0; i < DIRS; i++) {
            tok = strtok_r(NULL, " ", &save);
            if (tok) {
                keys[i] = strtoul(tok, NULL, 16);
            }
        }
        bm.mode[layer] = mode;
        if (mode == BM_CUSTOM) {
            memcpy(bm.keys[layer], keys, sizeof(keys));
        }
        acc_layer = -1;
        bm_save();
        snprintf(reply, size, "ok bm set %d", layer);
        return 0;
    }
    snprintf(reply, size, "err bm syntax");
    return 0;
}

/* ---- 試験用（PC 上のシミュレーター） ----
 * CONFIG_NAKANO_TEST_CMDS：起動時に流す命令。命令は / で区切り（; は CMake が消すため）、語は , で区切る（空白を書けないため）。
 *   set,<設定のキー>,<値> / bm,set,… / gs,set,…
 * nakano,behavior-test-motion：&nkmv <x+1000> <y+1000> を押すと、ボールがその分だけ動いたことにする */

static void run_test_cmds(void) {
    static char buf[160], reply[64];
    strncpy(buf, CONFIG_NAKANO_TEST_CMDS, sizeof(buf) - 1);
    for (char *c = buf; *c; c++) {
        if (*c == ',') {
            *c = ' ';
        }
    }
    char *save, *cmd = strtok_r(buf, "/", &save);
    loading_test = true;
    for (; cmd; cmd = strtok_r(NULL, "/", &save)) {
        char key[24];
        int val;
        reply[0] = 0;
        if (sscanf(cmd, "set %23s %d", key, &val) == 2) {
            snprintf(reply, sizeof(reply), "%d", nakano_setting_set_key(key, val));
        } else if (!strncmp(cmd, "bm ", 3)) {
            nakano_bm_cmd(cmd + 3, reply, sizeof(reply));
        } else if (!strncmp(cmd, "gs ", 3)) {
            nakano_gs_cmd(cmd + 3, reply, sizeof(reply));
        }
        LOG_INF("NKT cmd %s -> %s", cmd, reply);
    }
    loading_test = false;
}

static int ball_init(void) {
    if (CONFIG_NAKANO_TEST_CMDS[0]) {
        run_test_cmds();
    }
    return 0;
}
SYS_INIT(ball_init, APPLICATION, 90);

#if DT_HAS_COMPAT_STATUS_OKAY(nakano_behavior_test_motion)
#define DT_DRV_COMPAT nakano_behavior_test_motion

static int tm_pressed(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    int16_t x = (int16_t)binding->param1 - 1000, y = (int16_t)binding->param2 - 1000;
    if (nakano_ball_motion(&x, &y, true)) {
        LOG_INF("NKT motion used");
    } else {
        LOG_INF("NKT motion out %d %d", x, y);
        nakano_am_test_moved();
    }
    return ZMK_BEHAVIOR_OPAQUE;
}

static int tm_released(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

static const struct behavior_driver_api tm_api = {
    .binding_pressed = tm_pressed,
    .binding_released = tm_released,
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &tm_api);
#endif
