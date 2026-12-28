/*
 * nakano 設定モジュール：マクロ（設定アプリで中身を書き換えられるマクロ）
 *
 * ZMK 本体のマクロ（zmk,behavior-macro）は、中身をキーマップに書いてファームを作り直す必要がある。
 * こちらは中身をキーボードのフラッシュに保存し、設定アプリから書き換える。
 * キーマップでは &nkmacro <番号>（1 から）で割り当てる。押したときに最後まで流す（離したときは何もしない）。
 *
 * 1つのマクロは「手順」の並び。手順は「種類（1 バイト）＋ 値（32 ビット）」で、種類の下 4 ビットが動かし方：
 *   1 = 押して離す（タップ）   2 = 押したままにする   3 = 離す   4 = 待つ（値はミリ秒）
 * 種類の上 4 ビットは、何を動かすか（版数 8 から）：
 *   0 = キー（&kp）。値は &kp と同じキーの値（修飾キー込み）
 *   1 から先 = nkmacro ノードの behaviors に書いた順（マウスのボタン、スクロール、レイヤーなど）。
 *     値はその behavior の値。値が 2 つある &bt は、下位 16 ビットが 1 つ目、上位 16 ビットが 2 つ目。
 *     マウスの移動（&mmv）とスクロール（&msc）だけは、押している時間に関係なく、値の分だけ 1 回動かす
 *     （値は ZMK の MOVE_X / MOVE_Y と同じ詰め方で、ここでは速さではなく動かす量）。
 * 版数 7 までの手順は上 4 ビットが 0（キー）なので、保存してあるマクロはそのまま使える。
 *
 * 手順は、ZMK 本体の「behavior の順番待ち」（behavior_queue）で順に動かす。
 * ZMK 本体のマクロも同じ仕組みで動いている。
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT nakano_behavior_macro

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/behavior_queue.h>
#include <zmk/keymap.h>
#include <zmk/events/position_state_changed.h>

#include "macro_rt.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#define SLOTS CONFIG_NAKANO_MACRO_SLOTS
#define STEPS CONFIG_NAKANO_MACRO_STEPS
#define MACRO_NAME_MAX 16
#define WAIT_MAX 10000 /* 1回の「待つ」の上限（ミリ秒） */
#define TIME_MAX 1000  /* キーを押している時間・手順の間隔の上限（ミリ秒） */

/* 動かし方（手順の種類の下 4 ビット） */
enum {
    STEP_NONE = 0,
    STEP_TAP = 1,
    STEP_PRESS = 2,
    STEP_RELEASE = 3,
    STEP_WAIT = 4,
};
#define STEP_ACT(type) ((type) & 0x0F)
#define STEP_KIND(type) ((type) >> 4) /* 何を動かすか（kinds の番号） */

struct mstep {
    uint8_t type;
    uint32_t val;
} __packed;

struct mslot {
    uint16_t tap_ms;  /* タップでキーを押している時間 */
    uint16_t wait_ms; /* 手順と手順の間隔 */
    uint8_t count;
    uint8_t name_len;
    char name[MACRO_NAME_MAX];
    struct mstep steps[STEPS];
} __packed;

BUILD_ASSERT(CONFIG_ZMK_BEHAVIORS_QUEUE_SIZE > STEPS * 2,
             "マクロの手順の上限の 2 倍より、CONFIG_ZMK_BEHAVIORS_QUEUE_SIZE を大きくしてください");

static struct mslot slots[SLOTS];
static struct mstep staging[STEPS]; /* 書き込み途中の手順（mac commit で確定） */

#define DEF_TAP_MS 30
#define DEF_WAIT_MS 15

static void slot_init(struct mslot *m) {
    memset(m, 0, sizeof(*m));
    m->tap_ms = DEF_TAP_MS;
    m->wait_ms = DEF_WAIT_MS;
}

/* ---- 手順で動かせるもの ---- */

/* nkmacro に書いた key-press・none・behaviors（使っていない behavior はビルドで省かれるので、参照しておく） */
#define SELF_NAME DEVICE_DT_NAME(DT_DRV_INST(0))
#define NONE_NAME DEVICE_DT_NAME(DT_INST_PHANDLE(0, none))

struct mkind {
    const char *dev;         /* behavior の名前 */
    bool two_params;         /* 値が 2 つある（&bt） */
    bool relative;           /* マウスの移動・スクロール（値の分だけ 1 回動かす） */
    uint16_t x_code, y_code; /* 横・縦の動きとして送る番号（relative のとき） */
};

#define KIND(node)                                                                                 \
    {                                                                                              \
        .dev = DEVICE_DT_NAME(node),                                                               \
        .two_params = DT_NODE_HAS_COMPAT(node, zmk_behavior_bluetooth),                            \
        .relative = DT_NODE_HAS_COMPAT(node, zmk_behavior_input_two_axis),                         \
        .x_code = DT_PROP_OR(node, x_input_code, 0),                                               \
        .y_code = DT_PROP_OR(node, y_input_code, 0),                                               \
    },
#define KIND_AT(node, prop, idx) KIND(DT_PHANDLE_BY_IDX(node, prop, idx))

static const struct mkind kinds[] = {
    KIND(DT_INST_PHANDLE(0, key_press)) /* 0 番はキー */
#if DT_INST_NODE_HAS_PROP(0, behaviors)
    DT_INST_FOREACH_PROP_ELEM(0, behaviors, KIND_AT)
#endif
};
BUILD_ASSERT(ARRAY_SIZE(kinds) <= 16, "nkmacro の behaviors は 15 個まで（種類の上 4 ビットに入る数）");

static bool step_valid(const struct mstep *s) {
    int act = STEP_ACT(s->type), kind = STEP_KIND(s->type);
    if (act == STEP_WAIT) {
        return kind == 0 && s->val <= WAIT_MAX;
    }
    if (act < STEP_TAP || act > STEP_RELEASE || kind >= ARRAY_SIZE(kinds)) {
        return false;
    }
    if (kinds[kind].relative) {
        return act == STEP_TAP && s->val != 0;
    }
    return kind != 0 || s->val != 0;
}

/* ---- 実行 ---- */

/* マウスの移動・スクロールは、順番待ちに自分（nkmacro）を REL_BASE + 動作の番号 で入れ、順番が来たら送る */
#define REL_BASE 0x10000

static void send_relative(uint32_t kind, uint32_t val) {
#if IS_ENABLED(CONFIG_INPUT)
    if (kind >= ARRAY_SIZE(kinds) || !kinds[kind].relative) {
        return;
    }
    const struct device *dev = zmk_behavior_get_binding(kinds[kind].dev);
    int16_t x = (int16_t)(val >> 16), y = (int16_t)(val & 0xFFFF);
    if (x) {
        input_report_rel(dev, kinds[kind].x_code, x, y == 0, K_NO_WAIT);
    }
    if (y) {
        input_report_rel(dev, kinds[kind].y_code, y, true, K_NO_WAIT);
    }
#endif
}

/* i 番目の手順のすぐ後に続く「待つ」の合計 */
static uint32_t waits_after(const struct mslot *m, int i) {
    uint32_t w = 0;
    for (int k = i + 1; k < m->count && m->steps[k].type == STEP_WAIT; k++) {
        w += m->steps[k].val;
    }
    return w;
}

static int queue(const struct zmk_behavior_binding_event *ev, const char *dev, uint32_t p1,
                 uint32_t p2, bool press, uint32_t wait) {
    struct zmk_behavior_binding b = {.behavior_dev = dev, .param1 = p1, .param2 = p2};
    int err = zmk_behavior_queue_add(ev, b, press, wait);
    if (err) {
        LOG_ERR("macro: behavior queue full (%d), rest dropped", err);
    }
    return err;
}

/* 手順 1 つ分を押す・離す */
static int queue_step(const struct zmk_behavior_binding_event *ev, const struct mstep *s,
                      bool press, uint32_t wait) {
    const struct mkind *k = &kinds[STEP_KIND(s->type)];
    if (k->two_params) {
        return queue(ev, k->dev, s->val & 0xFFFF, s->val >> 16, press, wait);
    }
    return queue(ev, k->dev, s->val, 0, press, wait);
}

static int run_slot(int n, struct zmk_behavior_binding_event event) {
    if (n < 1 || n > SLOTS) {
        return -EINVAL;
    }
    const struct mslot *m = &slots[n - 1];
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
    event.source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL;
#endif
    /* 先頭の「待つ」は、何もしない behavior（&none）を待ち時間つきで入れる */
    int i = 0;
    uint32_t lead = 0;
    for (; i < m->count && m->steps[i].type == STEP_WAIT; i++) {
        lead += m->steps[i].val;
    }
    if (lead && queue(&event, NONE_NAME, 0, 0, true, lead)) {
        return -ENOMEM;
    }
    for (; i < m->count; i++) {
        const struct mstep *s = &m->steps[i];
        uint32_t after = m->wait_ms + waits_after(m, i);
        int err = 0;
        switch (STEP_ACT(s->type)) {
        case STEP_TAP:
            if (kinds[STEP_KIND(s->type)].relative) {
                err = queue(&event, SELF_NAME, REL_BASE + STEP_KIND(s->type), s->val, true, after);
                break;
            }
            err = queue_step(&event, s, true, m->tap_ms);
            if (!err) {
                err = queue_step(&event, s, false, after);
            }
            break;
        case STEP_PRESS:
            err = queue_step(&event, s, true, after);
            break;
        case STEP_RELEASE:
            err = queue_step(&event, s, false, after);
            break;
        default:
            break; /* 待つ（前の手順に足してある） */
        }
        if (err) {
            return err;
        }
    }
    return 0;
}

static int on_pressed(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    if (binding->param1 >= REL_BASE) {
        send_relative(binding->param1 - REL_BASE, binding->param2);
    } else {
        run_slot(binding->param1, event);
    }
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_released(struct zmk_behavior_binding *binding,
                       struct zmk_behavior_binding_event event) {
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

static const struct behavior_driver_api macro_api = {
    .binding_pressed = on_pressed,
    .binding_released = on_released,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .parameter_metadata = &metadata,
#endif
};

#if CONFIG_NAKANO_MACRO_TEST_PRELOAD
static int parse_step(const char *t, struct mstep *s);
#endif

static int macro_init(const struct device *dev) {
    for (int i = 0; i < SLOTS; i++) {
        slot_init(&slots[i]);
    }
#if CONFIG_NAKANO_MACRO_TEST_PRELOAD
    /* 試験用（tests/macro）：マクロ1 に CONFIG_NAKANO_MACRO_TEST_STEPS の手順（種類:16進の値 をカンマ区切り）を入れる */
    static char text[] = CONFIG_NAKANO_MACRO_TEST_STEPS;
    struct mslot *m = &slots[0];
    for (char *t = text, *next; t && m->count < STEPS; t = next) {
        next = strchr(t, ',');
        if (next) {
            *next++ = '\0';
        }
        if (parse_step(t, &m->steps[m->count])) {
            LOG_ERR("macro: bad test step %s", t);
            m->count = 0;
            break;
        }
        m->count++;
    }
#endif
    return 0;
}

BEHAVIOR_DT_INST_DEFINE(0, macro_init, NULL, NULL, NULL, POST_KERNEL,
                        CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &macro_api);

/* ---- 保存 ---- */

#if IS_ENABLED(CONFIG_SETTINGS)
static void save_slot(int n) {
    char key[24];
    snprintf(key, sizeof(key), "nakano/mac/%d", n);
    const struct mslot *m = &slots[n - 1];
    int err = m->count || m->name_len ? settings_save_one(key, m, sizeof(*m)) : settings_delete(key);
    if (err) {
        LOG_ERR("macro save failed: %d", err);
    }
}

static int mac_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    int n = atoi(name);
    if (n < 1 || n > SLOTS || len != sizeof(struct mslot)) {
        return 0; /* 手順の数の上限を変えたファームでは読まない */
    }
    struct mslot m;
    if (read_cb(cb_arg, &m, sizeof(m)) != sizeof(m) || m.count > STEPS || m.name_len > MACRO_NAME_MAX) {
        return 0;
    }
    for (int i = 0; i < m.count; i++) {
        if (!step_valid(&m.steps[i])) {
            return 0;
        }
    }
    slots[n - 1] = m;
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(nakano_mac, "nakano/mac", NULL, mac_settings_set, NULL, NULL);
#else
static void save_slot(int n) {}
#endif

/* ---- 設定アプリの命令 ---- */

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 「-」は空。それ以外は 16 進（UTF-8 のバイト列） */
static int parse_name(const char *s, char *out) {
    if (!strcmp(s, "-")) {
        return 0;
    }
    size_t len = strlen(s);
    if (len % 2 || len / 2 > MACRO_NAME_MAX) {
        return -EINVAL;
    }
    for (size_t i = 0; i < len / 2; i++) {
        int hi = hex_nibble(s[i * 2]), lo = hex_nibble(s[i * 2 + 1]);
        if (hi < 0 || lo < 0) {
            return -EINVAL;
        }
        out[i] = (char)(hi << 4 | lo);
    }
    return len / 2;
}

static int format_slot(int n, char *reply, size_t size) {
    const struct mslot *m = &slots[n - 1];
    int w = snprintf(reply, size, "ok mac %d %u %u %u ", n, m->tap_ms, m->wait_ms, m->count);
    if (!m->name_len) {
        return w + snprintf(reply + w, size - w, "-");
    }
    for (int i = 0; i < m->name_len && w + 3 < (int)size; i++) {
        w += snprintf(reply + w, size - w, "%02x", (uint8_t)m->name[i]);
    }
    return w;
}

/* 「種類:16進の値」 */
static int parse_step(const char *t, struct mstep *s) {
    char *end;
    unsigned long type = strtoul(t, &end, 10);
    if (*end != ':' || type > UINT8_MAX) {
        return -EINVAL;
    }
    unsigned long val = strtoul(end + 1, &end, 16);
    if (*end) {
        return -EINVAL;
    }
    s->type = type;
    s->val = val;
    return step_valid(s) ? 0 : -EINVAL;
}

static int next_num(char **saveptr, long *out) {
    char *t = strtok_r(NULL, " ", saveptr);
    char *end;
    if (!t) {
        return -EINVAL;
    }
    *out = strtol(t, &end, 10);
    return *end ? -EINVAL : 0;
}

int nakano_macro_cmd(char *args, char *reply, size_t size) {
    char *saveptr;
    char *verb = strtok_r(args, " ", &saveptr);
    if (!verb) {
        return snprintf(reply, size, "err mac syntax");
    }
    if (!strcmp(verb, "info")) {
        return snprintf(reply, size, "ok mac info %d %d %d %d", SLOTS, STEPS, MACRO_NAME_MAX, WAIT_MAX);
    }
    if (!strcmp(verb, "kinds")) {
        /* kinds [開始] → ok mac kinds <behavior の名前> …（番号の順。入りきらなければ最後に +<続き>） */
        char *t = strtok_r(NULL, " ", &saveptr);
        int w = snprintf(reply, size, "ok mac kinds");
        for (int i = t ? MAX(atoi(t), 0) : 0; i < ARRAY_SIZE(kinds); i++) {
            if (w + 1 + strlen(kinds[i].dev) + 5 >= size) {
                return w + snprintf(reply + w, size - w, " +%d", i);
            }
            w += snprintf(reply + w, size - w, " %s", kinds[i].dev);
        }
        return w;
    }
    if (!strcmp(verb, "begin")) {
        memset(staging, 0, sizeof(staging));
        return snprintf(reply, size, "ok mac begin");
    }
    if (!strcmp(verb, "put")) {
        /* put <開始位置> <種類:値> ... */
        long start;
        if (next_num(&saveptr, &start) || start < 0 || start >= STEPS) {
            return snprintf(reply, size, "err mac put start");
        }
        int i = start;
        for (char *t; (t = strtok_r(NULL, " ", &saveptr));) {
            if (i >= STEPS) {
                return snprintf(reply, size, "err mac too many steps");
            }
            if (parse_step(t, &staging[i])) {
                return snprintf(reply, size, "err mac bad step %d", i);
            }
            i++;
        }
        return snprintf(reply, size, "ok mac put %d", i);
    }

    long n;
    if (next_num(&saveptr, &n) || n < 1 || n > SLOTS) {
        return snprintf(reply, size, "err mac number");
    }
    if (!strcmp(verb, "get")) {
        return format_slot(n, reply, size);
    }
    if (!strcmp(verb, "steps")) {
        /* steps <番号> <開始位置> → ok mac steps <番号> <開始位置> 種類:値 ...（入りきらなければ最後に +<続き>） */
        long start = 0;
        char *t = strtok_r(NULL, " ", &saveptr);
        if (t) {
            start = atoi(t);
        }
        const struct mslot *m = &slots[n - 1];
        int w = snprintf(reply, size, "ok mac steps %ld %ld", n, start);
        for (int i = start; i < m->count; i++) {
            char tok[16];
            int l = snprintf(tok, sizeof(tok), " %u:%x", m->steps[i].type, m->steps[i].val);
            if (w + l + 5 >= (int)size) {
                snprintf(reply + w, size - w, " +%d", i);
                return 0;
            }
            memcpy(reply + w, tok, l + 1);
            w += l;
        }
        return w;
    }
    if (!strcmp(verb, "commit")) {
        /* commit <番号> <押している時間> <間隔> <手順の数> <名前（16進 / ->） */
        long tap, wait, count;
        if (next_num(&saveptr, &tap) || next_num(&saveptr, &wait) ||
            next_num(&saveptr, &count)) {
            return snprintf(reply, size, "err mac commit syntax");
        }
        char *nm = strtok_r(NULL, " ", &saveptr);
        if (tap < 1 || tap > TIME_MAX || wait < 0 || wait > TIME_MAX || count < 0 ||
            count > STEPS || !nm) {
            return snprintf(reply, size, "err mac out of range");
        }
        for (int i = 0; i < count; i++) {
            if (!step_valid(&staging[i])) {
                return snprintf(reply, size, "err mac bad step %d", i);
            }
        }
        char name[MACRO_NAME_MAX];
        int nl = parse_name(nm, name);
        if (nl < 0) {
            return snprintf(reply, size, "err mac name");
        }
        struct mslot *m = &slots[n - 1];
        slot_init(m);
        m->tap_ms = tap;
        m->wait_ms = wait;
        m->count = count;
        m->name_len = nl;
        memcpy(m->name, name, nl);
        memcpy(m->steps, staging, sizeof(struct mstep) * count);
        save_slot(n);
        return format_slot(n, reply, size);
    }
    if (!strcmp(verb, "clear")) {
        slot_init(&slots[n - 1]);
        save_slot(n);
        return format_slot(n, reply, size);
    }
    if (!strcmp(verb, "run")) {
        /* 設定アプリの「試す」。キーボードのキーを押したときと同じように流す */
        struct zmk_behavior_binding_event ev = {
            .layer = zmk_keymap_layer_default(), .position = 0, .timestamp = k_uptime_get()};
        int err = run_slot(n, ev);
        return err ? snprintf(reply, size, "err mac run %d", err)
                   : snprintf(reply, size, "ok mac run %ld", n);
    }
    return snprintf(reply, size, "err mac syntax");
}

#else

int nakano_macro_cmd(char *args, char *reply, size_t size) {
    return snprintf(reply, size, "err mac not supported");
}

#endif
