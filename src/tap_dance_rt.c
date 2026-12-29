/*
 * nakano 設定モジュール：タップダンス（押した回数・長押しで動作が変わるキー。中身は設定アプリで決める）
 *
 * キーマップでは &nktd <番号>（1 から）で割り当てる。1 つのタップダンスに動作を 4 つ決められる：
 *   1 回押し、2 回押し、3 回押し、長押し（1 回目を長く押したとき）
 * 動作は「何を動かすか（0 = キー、1 から先 = nktd ノードの behaviors の順）＋ 値」。マクロ（macro_rt.c）と同じ考え方。
 *
 * 判定（ZMK 本体のタップダンスとほぼ同じ）：
 *   - 押して離したあと、決めた時間（既定 200ms）のうちにもう一度押せば回数が増える。時間が過ぎたらその回数の動作を送る
 *   - 決めてある一番多い回数まで押したら、待たずにその動作にする（離すまで押したまま）
 *   - 1 回目を時間より長く押し続けたら長押しの動作（長押しが決めていなければ、1 回押しの動作を押したままにする）
 *   - 待っている間にほかのキーを押したら、その時点の回数の動作をすぐ送る（押した順番が入れ替わらないように）
 *   - 決めていない回数の動作は、1 回押しの動作で代わりにする
 *
 * 設定アプリの命令（td …。版数 11 から）：
 *   td info                     → ok td info <数> <時間の最小> <時間の最大>
 *   td kinds [開始]             → ok td kinds <behavior の名前> …（0 番はキー。入りきらなければ最後に +<続き>）
 *   td get <番号>               → ok td <番号> <時間ms> <1回> <2回> <3回> <長押し>（各動作は 種類:16進の値。なしは -）
 *   td set <番号> <時間ms> <1回> <2回> <3回> <長押し>
 *   td clear <番号>
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT nakano_behavior_tap_dance

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/keymap.h>

#include "act.h"


LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#define SLOTS 8
#define ACTS 4 /* 0〜2 = 1〜3 回押し、3 = 長押し */
#define HOLD 3
#define TERM_MIN 50
#define TERM_MAX 1000
#define TERM_DEF 200

struct tdact {
    uint8_t kind; /* 0 = なし、1 から = kinds の番号 + 1 */
    uint32_t val;
} __packed;

struct tdslot {
    uint16_t term;
    struct tdact a[ACTS];
} __packed;

static struct tdslot slots[SLOTS];

struct tkind {
    const char *dev;
    bool two_params; /* &bt */
};
#define KIND(node) {.dev = DEVICE_DT_NAME(node), .two_params = DT_NODE_HAS_COMPAT(node, zmk_behavior_bluetooth)},
#define KIND_AT(node, prop, idx) KIND(DT_PHANDLE_BY_IDX(node, prop, idx))
static const struct tkind kinds[] = {
    KIND(DT_INST_PHANDLE(0, key_press))
#if DT_INST_NODE_HAS_PROP(0, behaviors)
    DT_INST_FOREACH_PROP_ELEM(0, behaviors, KIND_AT)
#endif
};

static bool loading_test; /* 試験用の中身を入れている間は保存しない */

/* ---- いま動いているタップダンス（同時に 1 つだけ） ---- */
static struct {
    int slot; /* 0 から。-1 = なし */
    uint32_t position;
    int count;
    bool pressed;
    int held; /* 押したままにしている動作（-1 = なし） */
    struct zmk_behavior_binding_event ev;
    struct k_work_delayable work;
} st = {.slot = -1, .held = -1};

static bool defined(const struct tdslot *s, int i) { return s->a[i].kind != 0; }

static int max_taps(const struct tdslot *s) {
    for (int i = HOLD - 1; i >= 0; i--) {
        if (defined(s, i)) {
            return i + 1;
        }
    }
    return 0;
}

/* count 回押したときの動作の番号（決めていなければ 1 回押し） */
static int tap_index(const struct tdslot *s, int count) {
    int i = MIN(count, HOLD) - 1;
    return (i >= 0 && defined(s, i)) ? i : 0;
}

bool nakano_act_binding(uint8_t kind, uint32_t val, struct zmk_behavior_binding *b) {
    if (!kind || kind > ARRAY_SIZE(kinds)) {
        return false;
    }
    const struct tkind *k = &kinds[kind - 1];
    *b = (struct zmk_behavior_binding){.behavior_dev = k->dev};
    if (k->two_params) {
        b->param1 = val & 0xFFFF;
        b->param2 = val >> 16;
    } else {
        b->param1 = val;
    }
    return true;
}

static void invoke(int act, bool pressed) {
    const struct tdact *a = &slots[st.slot].a[act];
    struct zmk_behavior_binding b;
    if (!nakano_act_binding(a->kind, a->val, &b)) {
        return;
    }
    struct zmk_behavior_binding_event ev = st.ev;
    ev.timestamp = k_uptime_get();
    zmk_behavior_invoke_binding(&b, ev, pressed);
}

static void reset(void) {
    k_work_cancel_delayable(&st.work);
    st.slot = -1;
    st.count = 0;
    st.pressed = false;
    st.held = -1;
}

/* その動作を押して離す（タップ）して終わる */
static void finish_tap(int act) {
    invoke(act, true);
    invoke(act, false);
    reset();
}

/* その動作を押したままにする（キーを離したときに離す） */
static void hold_act(int act) {
    k_work_cancel_delayable(&st.work);
    st.held = act;
    invoke(act, true);
}

static void timer_cb(struct k_work *work) {
    if (st.slot < 0) {
        return;
    }
    const struct tdslot *s = &slots[st.slot];
    if (st.pressed) {
        /* 押し続けている：1 回目なら長押し、それ以外はその回数の動作を押したまま */
        hold_act(st.count == 1 && defined(s, HOLD) ? HOLD : tap_index(s, st.count));
    } else {
        finish_tap(tap_index(s, st.count));
    }
}

static int on_pressed(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    int n = (int)binding->param1 - 1;
    if (n < 0 || n >= SLOTS) {
        return ZMK_BEHAVIOR_OPAQUE;
    }
    /* ほかのタップダンスが待っている：先に終わらせる */
    if (st.slot >= 0 && (st.slot != n || st.position != event.position)) {
        if (st.held >= 0) {
            invoke(st.held, false);
            reset();
        } else {
            finish_tap(tap_index(&slots[st.slot], st.count));
        }
    }
    const struct tdslot *s = &slots[n];
    if (st.slot < 0) {
        st.slot = n;
        st.position = event.position;
        st.count = 0;
        st.held = -1;
    }
    st.ev = event;
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
    st.ev.source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL;
#endif
    st.count++;
    st.pressed = true;
    k_work_cancel_delayable(&st.work);
    int most = max_taps(s);
    if (most && st.count >= most && !(st.count == 1 && defined(s, HOLD))) {
        hold_act(tap_index(s, st.count)); /* これ以上の回数はないので、すぐ決める */
        return ZMK_BEHAVIOR_OPAQUE;
    }
    k_work_schedule(&st.work, K_MSEC(s->term));
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_released(struct zmk_behavior_binding *binding,
                       struct zmk_behavior_binding_event event) {
    int n = (int)binding->param1 - 1;
    if (st.slot != n || st.position != event.position) {
        return ZMK_BEHAVIOR_OPAQUE;
    }
    st.pressed = false;
    if (st.held >= 0) {
        invoke(st.held, false);
        reset();
        return ZMK_BEHAVIOR_OPAQUE;
    }
    const struct tdslot *s = &slots[n];
    int most = max_taps(s);
    if (!most && !defined(s, HOLD)) {
        reset();
        return ZMK_BEHAVIOR_OPAQUE;
    }
    k_work_reschedule(&st.work, K_MSEC(s->term)); /* 次に押すのを待つ */
    return ZMK_BEHAVIOR_OPAQUE;
}

/* 待っている間にほかのキーを押したら、すぐ決める */
static int td_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (ev == NULL || !ev->state || st.slot < 0 || st.held >= 0 || ev->position == st.position) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    const struct tdslot *s = &slots[st.slot];
    if (st.pressed) {
        hold_act(st.count == 1 && defined(s, HOLD) ? HOLD : tap_index(s, st.count));
    } else {
        finish_tap(tap_index(s, st.count));
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(nakano_td, td_listener);
ZMK_SUBSCRIPTION(nakano_td, zmk_position_state_changed);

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

static const struct behavior_driver_api td_api = {
    .binding_pressed = on_pressed,
    .binding_released = on_released,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .parameter_metadata = &metadata,
#endif
};

int nakano_td_cmd(char *args, char *reply, size_t size);

static int td_init(const struct device *dev) {
    for (int i = 0; i < SLOTS; i++) {
        memset(&slots[i], 0, sizeof(slots[i]));
        slots[i].term = TERM_DEF;
    }
    k_work_init_delayable(&st.work, timer_cb);
    if (CONFIG_NAKANO_TD_TEST_SLOT1[0]) {
        static char cmd[96], reply[64];
        snprintf(cmd, sizeof(cmd), "set 1 %s", CONFIG_NAKANO_TD_TEST_SLOT1);
        for (char *c = cmd; *c; c++) {
            if (*c == ',') {
                *c = ' '; /* 試験の設定ではカンマ区切りで書く（空白を書けないため） */
            }
        }
        loading_test = true;
        nakano_td_cmd(cmd, reply, sizeof(reply));
        loading_test = false;
        LOG_INF("tap dance test preload: %s", reply);
    }
    return 0;
}

BEHAVIOR_DT_INST_DEFINE(0, td_init, NULL, NULL, NULL, POST_KERNEL,
                        CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &td_api);

/* ---- 保存：nakano/td/<番号> ---- */

static void save_slot(int n) {
    if (loading_test) {
        return;
    }
#if IS_ENABLED(CONFIG_SETTINGS)
    char key[24];
    snprintf(key, sizeof(key), "nakano/td/%d", n + 1);
    bool empty = true;
    for (int i = 0; i < ACTS; i++) {
        empty &= !slots[n].a[i].kind;
    }
    int err = empty && slots[n].term == TERM_DEF ? settings_delete(key)
                                                 : settings_save_one(key, &slots[n], sizeof(slots[n]));
    if (err) {
        LOG_ERR("tap dance save failed: %d", err);
    }
#endif
}

static bool slot_valid(const struct tdslot *s) {
    if (s->term < TERM_MIN || s->term > TERM_MAX) {
        return false;
    }
    for (int i = 0; i < ACTS; i++) {
        if (s->a[i].kind > ARRAY_SIZE(kinds)) {
            return false;
        }
    }
    return true;
}

#if IS_ENABLED(CONFIG_SETTINGS)
static int td_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    int n = atoi(name) - 1;
    struct tdslot s;
    if (n < 0 || n >= SLOTS || len != sizeof(s) || read_cb(cb_arg, &s, sizeof(s)) != sizeof(s) ||
        !slot_valid(&s)) {
        return 0;
    }
    slots[n] = s;
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(nakano_td, "nakano/td", NULL, td_settings_set, NULL, NULL);
#endif

/* ---- 命令 ---- */

static int parse_act(const char *t, struct tdact *a) {
    if (!strcmp(t, "-")) {
        a->kind = 0;
        a->val = 0;
        return 0;
    }
    char *end;
    unsigned long k = strtoul(t, &end, 10);
    if (*end != ':' || k >= ARRAY_SIZE(kinds)) {
        return -EINVAL;
    }
    unsigned long v = strtoul(end + 1, &end, 16);
    if (*end || (k == 0 && v == 0)) {
        return -EINVAL;
    }
    a->kind = k + 1;
    a->val = v;
    return 0;
}

int nakano_act_parse(const char *t, uint8_t *kind, uint32_t *val) {
    struct tdact a;
    int err = parse_act(t, &a);
    if (!err) {
        *kind = a.kind;
        *val = a.val;
    }
    return err;
}

int nakano_act_format(char *buf, size_t size, uint8_t kind, uint32_t val) {
    return kind ? snprintf(buf, size, " %d:%x", kind - 1, val) : snprintf(buf, size, " -");
}

int nakano_td_cmd(char *args, char *reply, size_t size) {
    if (!strcmp(args, "info")) {
        snprintf(reply, size, "ok td info %d %d %d", SLOTS, TERM_MIN, TERM_MAX);
        return 0;
    }
    if (!strncmp(args, "kinds", 5)) {
        int start = atoi(args + 5);
        int w = snprintf(reply, size, "ok td kinds");
        int i = MAX(start, 0);
        for (; i < ARRAY_SIZE(kinds); i++) {
            int len = strlen(kinds[i].dev);
            if (w + len + 1 + 6 >= (int)size) {
                break;
            }
            w += snprintf(reply + w, size - w, " %s", kinds[i].dev);
        }
        if (i < ARRAY_SIZE(kinds)) {
            snprintf(reply + w, size - w, " +%d", i);
        }
        return 0;
    }
    int n = 0, used = 0;
    char verb[8];
    if (sscanf(args, "%7s %d%n", verb, &n, &used) < 2 || n < 1 || n > SLOTS) {
        snprintf(reply, size, "err td syntax");
        return 0;
    }
    struct tdslot *s = &slots[n - 1];
    if (!strcmp(verb, "get")) {
        int w = snprintf(reply, size, "ok td %d %d", n, s->term);
        for (int i = 0; i < ACTS; i++) {
            if (s->a[i].kind) {
                w += snprintf(reply + w, size - w, " %d:%x", s->a[i].kind - 1, s->a[i].val);
            } else {
                w += snprintf(reply + w, size - w, " -");
            }
        }
        return 0;
    }
    if (!strcmp(verb, "clear")) {
        if (st.slot == n - 1) {
            reset();
        }
        memset(s, 0, sizeof(*s));
        s->term = TERM_DEF;
        save_slot(n - 1);
        snprintf(reply, size, "ok td clear %d", n);
        return 0;
    }
    if (!strcmp(verb, "set")) {
        struct tdslot t = {0};
        char *save, *tok = strtok_r(args + used, " ", &save);
        t.term = tok ? atoi(tok) : 0;
        for (int i = 0; i < ACTS; i++) {
            tok = strtok_r(NULL, " ", &save);
            if (!tok || parse_act(tok, &t.a[i])) {
                snprintf(reply, size, "err td act %d", i + 1);
                return 0;
            }
        }
        if (!slot_valid(&t)) {
            snprintf(reply, size, "err td term");
            return 0;
        }
        if (st.slot == n - 1) {
            reset();
        }
        *s = t;
        save_slot(n - 1);
        snprintf(reply, size, "ok td set %d", n);
        return 0;
    }
    snprintf(reply, size, "err td syntax");
    return 0;
}

#else

bool nakano_act_binding(uint8_t kind, uint32_t val, struct zmk_behavior_binding *b) { return false; }
int nakano_act_parse(const char *t, uint8_t *kind, uint32_t *val) { return -ENOTSUP; }
int nakano_act_format(char *buf, size_t size, uint8_t kind, uint32_t val) {
    return snprintf(buf, size, " -");
}

int nakano_td_cmd(char *args, char *reply, size_t size) {
    snprintf(reply, size, "err td none");
    return 0;
}

#endif
