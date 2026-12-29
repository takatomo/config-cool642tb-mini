/*
 * nakano 設定モジュール：エンコーダー（回したときの動作を設定アプリで切り替える）
 *
 * ZMK 本体の sensor-rotate と同じ仕組みで、キーマップの一番下のレイヤーの sensor-bindings にだけ置く。
 * 回したときは「有効なレイヤーのうち一番上で、設定のあるレイヤー」の動作を使う：
 *   1. 設定アプリでそのレイヤーに決めた動作（どの behavior でも。encb set。フラッシュに保存）
 *   2. キーマップの layer-defaults で決めたそのレイヤーの既定（bindings の何番目の組か）
 *   3. 一番下のレイヤーなら、設定 enc.mode で選んだ組（これまでの設定との互換）
 * bindings には「上に回す, 下に回す」（ZMK の言い方では時計回り, 反時計回り）の組を並べる（既定に使う動作の一覧）。
 *   enc.inv  … 向きを逆にする
 *   enc.taps … 1目盛りあたり何回動作させるか
 *
 * 回転量を何クリック分かに換算する部分は ZMK の behavior_sensor_rotate_common.c（MIT）と同じ考え方。
 * 動作を出す順番は、ZMK 本体の順番待ち（behavior_queue）を使わず、ここで決める（「回した分を出す」の説明を参照）。
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT nakano_behavior_sensor_rotate_runtime

#include <stdlib.h>

#include <zephyr/device.h>
#include <zephyr/drivers/sensor.h>
#include <zephyr/input/input.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/keymap.h>
#include <zmk/sensors.h>
#include <zmk/virtual_key_position.h>
#include <zmk/events/position_state_changed.h>
#include <dt-bindings/zmk/pointing.h>

#include <stdio.h>
#include <string.h>
#include <zephyr/settings/settings.h>

#include "cfg_settings.h"
#include "enc_behavior.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#define MAX_MODES 12

struct enc_rt_config {
    struct zmk_behavior_binding bindings[MAX_MODES * 2];
    int binding_count;
    int tap_ms;
};

/* 設定アプリで決めたレイヤーごとの動作（[0] = 上に回す（時計回り）、[1] = 下に回す（反時計回り）。behavior は Studio と同じ番号） */
struct encb {
    uint8_t set;
    uint8_t reserved;
    uint16_t id[2];
    uint32_t p1[2];
    uint32_t p2[2];
};
static struct encb user_cfg[ZMK_KEYMAP_LAYERS_LEN];

/* 回した分を出すところ（エンコーダー 1 つ分） */
struct enc_out {
    struct k_work_delayable work;
    struct zmk_behavior_binding b; /* 次に出す動作 */
    struct zmk_behavior_binding_event event;
    int tap_ms;
    int left;     /* あと何回出すか */
    int last;     /* そのうち、最後のクリックの分 */
    int64_t at;   /* 最後に回した時刻 */
    bool down;    /* held を押している */
    struct zmk_behavior_binding held;
};

struct enc_rt_data {
    struct sensor_value remainder[ZMK_KEYMAP_SENSORS_LEN][ZMK_KEYMAP_LAYERS_LEN];
    int triggers[ZMK_KEYMAP_SENSORS_LEN][ZMK_KEYMAP_LAYERS_LEN];
    struct enc_out out[ZMK_KEYMAP_SENSORS_LEN];
};

/* ---- 回した分を出す ----
 * 以前は、1 クリックごとに「押す・tap_ms 待つ・離す」を ZMK 本体の順番待ち（behavior_queue）に入れていた。出せるのは
 * 20 ミリ秒に 1 回なのに、速く回すと 1 秒に 100 クリック以上来るので、
 *   - 止めたあとも、たまった分（最大 64 クリック = 約 1.3 秒）が出続けた
 *   - 順番待ちがいっぱいになると「押す」だけ入って「離す」が捨てられ、スクロールやキーがずっと出たままになった
 * ここでは、押したら必ず離し、回すのをやめたらすぐ止まるように、自分で順番に出す：
 *   - スクロール（&msc）は、たまった分を足して 1 回で送る。速く回しても 1 クリックも減らず、遅れない
 *   - ほかの動作は 1 つずつ。たまっているときは 1 回を短くして追いつく。回すのをやめて STOP_MS たったら、残りは捨てる
 *   - 向きや動作（レイヤー）が変わったら、前の分は捨てて（スクロールは先に送って）、すぐ新しいほうを出す
 */
#define FAST_MS 8   /* たまっているときの 1 回の長さ。スクロールを送る間隔 */
#define STOP_MS 100 /* 最後に回してから、これを過ぎたら、たまっている分は捨てる */
#define LEFT_MAX 1000

extern struct k_msgq zmk_behavior_queue_msgq; /* ZMK 本体の順番待ち（app/src/behavior_queue.c）。マクロが使う */

#define MSC DT_NODELABEL(msc)
#if DT_NODE_HAS_STATUS(MSC, okay) && IS_ENABLED(CONFIG_ZMK_POINTING)
/* 1 クリックのスクロール量。&msc を tap_ms の間押したときに出る量と同じ（小さすぎて 0 になるときは 1） */
static int scroll_per_click(int16_t speed, int tap_ms) {
    const int period = DT_PROP(MSC, trigger_period_ms);
    const int v = speed * period * MAX(tap_ms / period, 1) / 1000;
    return v ? v : CLAMP(speed, -1, 1);
}
static bool scroll_out(const struct enc_out *o) {
    const struct device *msc = DEVICE_DT_GET(MSC);
    if (zmk_behavior_get_binding(o->b.behavior_dev) != msc) {
        return false;
    }
    const int x = scroll_per_click(MOVE_X_DECODE(o->b.param1), o->tap_ms) * o->left;
    const int y = scroll_per_click(MOVE_Y_DECODE(o->b.param1), o->tap_ms) * o->left;
    if (x) {
        input_report_rel(msc, DT_PROP(MSC, x_input_code), CLAMP(x, INT16_MIN, INT16_MAX), !y, K_NO_WAIT);
    }
    if (y) {
        input_report_rel(msc, DT_PROP(MSC, y_input_code), CLAMP(y, INT16_MIN, INT16_MAX), true, K_NO_WAIT);
    }
    return true;
}
#else
static bool scroll_out(const struct enc_out *o) { return false; }
#endif

static void out_step(struct k_work *work) {
    struct enc_out *o = CONTAINER_OF(k_work_delayable_from_work(work), struct enc_out, work);
    struct zmk_behavior_binding_event event = o->event;
    event.timestamp = k_uptime_get();
    if (o->down) {
        o->down = false;
        zmk_behavior_invoke_binding(&o->held, event, false);
    }
    if (event.timestamp - o->at > STOP_MS) {
        o->left = MIN(o->left, o->last); /* 最後の 1 クリックの分（enc.taps 回）は、必ず出す */
    }
    if (!o->left) {
        return;
    }
    if (scroll_out(o)) {
        o->left = 0;
        k_work_schedule(&o->work, K_MSEC(FAST_MS)); /* この間に来た分は、次にまとめて送る */
        return;
    }
    if (k_msgq_num_used_get(&zmk_behavior_queue_msgq)) {
        k_work_schedule(&o->work, K_MSEC(FAST_MS)); /* マクロを流している途中なら、終わるまで待つ */
        return;
    }
    o->left--;
    o->held = o->b;
    o->down = true;
    zmk_behavior_invoke_binding(&o->held, event, true);
    k_work_schedule(&o->work, K_MSEC(o->left > 2 ? MIN(o->tap_ms, FAST_MS) : o->tap_ms));
}

static void out_add(struct enc_out *o, const struct zmk_behavior_binding *b,
                    const struct zmk_behavior_binding_event *event, int count, int tap_ms) {
    if (o->left &&
        (o->b.behavior_dev != b->behavior_dev || o->b.param1 != b->param1 || o->b.param2 != b->param2)) {
        scroll_out(o); /* スクロールなら、たまっている分を先に送る。ほかの動作なら捨てる */
        o->left = 0;
    }
    o->b = *b;
    o->event = *event;
    o->tap_ms = tap_ms;
    o->last = count;
    o->at = k_uptime_get();
    o->left = MIN(o->left + count, LEFT_MAX);
    if (!k_work_delayable_is_pending(&o->work)) {
        out_step(&o->work.work);
    }
}

static int enc_accept_data(struct zmk_behavior_binding *binding,
                           struct zmk_behavior_binding_event event,
                           const struct zmk_sensor_config *sensor_config, size_t channel_data_size,
                           const struct zmk_sensor_channel_data *channel_data) {
    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    struct enc_rt_data *data = dev->data;
    const struct sensor_value value = channel_data[0].value;
    int sensor_index = ZMK_SENSOR_POSITION_FROM_VIRTUAL_KEY_POSITION(event.position);
    int triggers;

    if (value.val1 == 0) {
        triggers = value.val2;
    } else {
        struct sensor_value remainder = data->remainder[sensor_index][event.layer];
        remainder.val1 += value.val1;
        remainder.val2 += value.val2;
        if (abs(remainder.val2) >= 1000000) {
            remainder.val1 += remainder.val2 / 1000000;
            remainder.val2 %= 1000000;
        }
        int trigger_degrees = 360 / sensor_config->triggers_per_rotation;
        triggers = remainder.val1 / trigger_degrees;
        remainder.val1 %= trigger_degrees;
        data->remainder[sensor_index][event.layer] = remainder;
    }

    data->triggers[sensor_index][event.layer] = triggers;
    return 0;
}

static int enc_process(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event,
                       enum behavior_sensor_binding_process_mode mode) {
    const struct device *dev = zmk_behavior_get_binding(binding->behavior_dev);
    const struct enc_rt_config *cfg = dev->config;
    struct enc_rt_data *data = dev->data;
    const int sensor_index = ZMK_SENSOR_POSITION_FROM_VIRTUAL_KEY_POSITION(event.position);

    if (mode != BEHAVIOR_SENSOR_BINDING_PROCESS_MODE_TRIGGER) {
        data->triggers[sensor_index][event.layer] = 0;
        return ZMK_BEHAVIOR_TRANSPARENT;
    }

    int triggers = data->triggers[sensor_index][event.layer];
    if (triggers == 0) {
        return ZMK_BEHAVIOR_TRANSPARENT;
    }

    bool cw = triggers > 0;
    if (nakano_setting_get(NS_ENC_INV)) {
        cw = !cw;
    }
    struct zmk_behavior_binding b;
    if (!nakano_encb_resolve(cw ? 0 : 1, &b)) {
        return ZMK_BEHAVIOR_OPAQUE; /* どのレイヤーにも動作がない */
    }
    int count = abs(triggers) * nakano_setting_get(NS_ENC_TAPS);

#if IS_ENABLED(CONFIG_ZMK_SPLIT)
    event.source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL;
#endif

    out_add(&data->out[sensor_index], &b, &event, count, cfg->tap_ms);
    return ZMK_BEHAVIOR_OPAQUE;
}

/* ---- 既定（キーマップの bindings と layer-defaults） ---- */

static const struct enc_rt_config *enc_cfg(void);

#define LAYER_DEFAULTS_LEN DT_INST_PROP_LEN_OR(0, layer_defaults, 0)
#if LAYER_DEFAULTS_LEN > 0
static const int layer_defaults[] = DT_INST_PROP(0, layer_defaults);
BUILD_ASSERT(LAYER_DEFAULTS_LEN % 2 == 0, "layer-defaults は「レイヤーの番号, 組の番号」の組");
#endif

/* そのレイヤーの既定の組の番号（なければ -1） */
static int default_mode_for_layer(zmk_keymap_layer_id_t id) {
#if LAYER_DEFAULTS_LEN > 0
    for (int i = 0; i + 1 < LAYER_DEFAULTS_LEN; i += 2) {
        if (layer_defaults[i] == id) {
            return layer_defaults[i + 1];
        }
    }
#endif
    if (id == zmk_keymap_layer_default()) {
        return nakano_setting_get(NS_ENC_MODE);
    }
    return -1;
}

/* そのレイヤーの動作（dir 0 = 時計回り）。あれば true */
static bool binding_for_layer(zmk_keymap_layer_id_t id, int dir, struct zmk_behavior_binding *out,
                              bool *is_user) {
    const struct enc_rt_config *cfg = enc_cfg();
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS)
    if (id < ZMK_KEYMAP_LAYERS_LEN && user_cfg[id].set) {
        const char *name = zmk_behavior_find_behavior_name_from_local_id(user_cfg[id].id[dir]);
        /* 透過（&trans）なら、この向きは下のレイヤーの動作を使う */
        if (!name || !strcmp(name, "transparent")) {
            return false;
        }
        *out = (struct zmk_behavior_binding){
            .behavior_dev = name, .param1 = user_cfg[id].p1[dir], .param2 = user_cfg[id].p2[dir]};
        *is_user = true;
        return true;
    }
#endif
    int m = default_mode_for_layer(id);
    if (m < 0 || m >= cfg->binding_count / 2) {
        return false;
    }
    *out = cfg->bindings[m * 2 + dir];
    *is_user = false;
    return true;
}

bool nakano_encb_resolve(int dir, struct zmk_behavior_binding *out) {
    for (int idx = ZMK_KEYMAP_LAYERS_LEN - 1; idx >= 0; idx--) {
        zmk_keymap_layer_id_t id = zmk_keymap_layer_index_to_id(idx);
        if (id == ZMK_KEYMAP_LAYER_ID_INVAL || !zmk_keymap_layer_active(id)) {
            continue;
        }
        bool is_user;
        if (binding_for_layer(id, dir, out, &is_user)) {
            return true;
        }
    }
    return false;
}

/* ---- 設定アプリの命令（encb get / set / clear）。behavior の番号は ZMK Studio と同じもの ---- */
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS)

#if IS_ENABLED(CONFIG_SETTINGS)
static void save_layer(int id) {
    char key[32];
    snprintf(key, sizeof(key), "nakano/encb/%d", id);
    int err = user_cfg[id].set ? settings_save_one(key, &user_cfg[id], sizeof(user_cfg[id]))
                               : settings_delete(key);
    if (err) {
        LOG_ERR("encoder binding save failed: %d", err);
    }
}

static int encb_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    int id = atoi(name);
    if (id < 0 || id >= ZMK_KEYMAP_LAYERS_LEN || len != sizeof(struct encb)) {
        return 0;
    }
    struct encb e;
    if (read_cb(cb_arg, &e, sizeof(e)) == sizeof(e)) {
        user_cfg[id] = e;
    }
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(nakano_encb, "nakano/encb", NULL, encb_settings_set, NULL, NULL);
#else
static void save_layer(int id) {}
#endif

static void format_layer(int id, char *reply, size_t size) {
    if (user_cfg[id].set) {
        /* 設定アプリで決めた値をそのまま返す（透過も含めて） */
        snprintf(reply, size, "ok encb %d u %u %u %u %u %u %u", id, user_cfg[id].id[0],
                 user_cfg[id].p1[0], user_cfg[id].p2[0], user_cfg[id].id[1], user_cfg[id].p1[1],
                 user_cfg[id].p2[1]);
        return;
    }
    struct zmk_behavior_binding b[2];
    bool user = false, ok = true;
    for (int d = 0; d < 2; d++) {
        ok = ok && binding_for_layer(id, d, &b[d], &user);
    }
    if (!ok) {
        snprintf(reply, size, "ok encb %d n", id);
        return;
    }
    snprintf(reply, size, "ok encb %d %c %u %u %u %u %u %u", id, user ? 'u' : 'd',
             zmk_behavior_get_local_id(b[0].behavior_dev), b[0].param1, b[0].param2,
             zmk_behavior_get_local_id(b[1].behavior_dev), b[1].param1, b[1].param2);
}

int nakano_encb_cmd(char *args, char *reply, size_t size) {
    char *saveptr;
    char *verb = strtok_r(args, " ", &saveptr);
    char *sid = strtok_r(NULL, " ", &saveptr);
    if (!verb || !sid) {
        return snprintf(reply, size, "err encb syntax");
    }
    int id = atoi(sid);
    if (id < 0 || id >= ZMK_KEYMAP_LAYERS_LEN) {
        return snprintf(reply, size, "err encb layer");
    }
    if (!strcmp(verb, "get")) {
        format_layer(id, reply, size);
        return 0;
    }
    if (!strcmp(verb, "clear")) {
        user_cfg[id] = (struct encb){0};
        save_layer(id);
        format_layer(id, reply, size);
        return 0;
    }
    if (!strcmp(verb, "set")) {
        unsigned long v[6];
        for (int k = 0; k < 6; k++) {
            char *t = strtok_r(NULL, " ", &saveptr);
            char *end;
            if (!t) {
                return snprintf(reply, size, "err encb set needs 6 values");
            }
            v[k] = strtoul(t, &end, 0);
            if (*end) {
                return snprintf(reply, size, "err encb bad number");
            }
        }
        struct encb e = {.set = 1};
        for (int d = 0; d < 2; d++) {
            e.id[d] = v[d * 3];
            e.p1[d] = v[d * 3 + 1];
            e.p2[d] = v[d * 3 + 2];
            if (!zmk_behavior_find_behavior_name_from_local_id(e.id[d])) {
                return snprintf(reply, size, "err encb behavior");
            }
        }
        user_cfg[id] = e;
        save_layer(id);
        format_layer(id, reply, size);
        return 0;
    }
    return snprintf(reply, size, "err encb syntax");
}
#else
int nakano_encb_cmd(char *args, char *reply, size_t size) {
    return snprintf(reply, size, "err encb not supported");
}
#endif

static int enc_init(const struct device *dev) {
    struct enc_rt_data *data = dev->data;
    for (int i = 0; i < ZMK_KEYMAP_SENSORS_LEN; i++) {
        k_work_init_delayable(&data->out[i].work, out_step);
    }
    return 0;
}

static const struct behavior_driver_api enc_api = {
    .sensor_binding_accept_data = enc_accept_data,
    .sensor_binding_process = enc_process,
};

#define _ENTRY(idx, n)                                                                             \
    {                                                                                              \
        .behavior_dev = DEVICE_DT_NAME(DT_INST_PHANDLE_BY_IDX(n, bindings, idx)),                  \
        .param1 = COND_CODE_0(DT_INST_PHA_HAS_CELL_AT_IDX(n, bindings, idx, param1), (0),          \
                              (DT_INST_PHA_BY_IDX(n, bindings, idx, param1))),                     \
        .param2 = COND_CODE_0(DT_INST_PHA_HAS_CELL_AT_IDX(n, bindings, idx, param2), (0),          \
                              (DT_INST_PHA_BY_IDX(n, bindings, idx, param2))),                     \
    }

#define ENC_INST(n)                                                                                \
    BUILD_ASSERT(DT_INST_PROP_LEN(n, bindings) % 2 == 0 &&                                         \
                     DT_INST_PROP_LEN(n, bindings) <= MAX_MODES * 2,                               \
                 "bindings は「時計回り, 反時計回り」の組で、最大12組");                               \
    static const struct enc_rt_config enc_rt_config_##n = {                                        \
        .bindings = {LISTIFY(DT_INST_PROP_LEN(n, bindings), _ENTRY, (, ), n)},                     \
        .binding_count = DT_INST_PROP_LEN(n, bindings),                                            \
        .tap_ms = DT_INST_PROP_OR(n, tap_ms, 5),                                                   \
    };                                                                                             \
    static struct enc_rt_data enc_rt_data_##n = {};                                                \
    BEHAVIOR_DT_INST_DEFINE(n, enc_init, NULL, &enc_rt_data_##n, &enc_rt_config_##n, POST_KERNEL,  \
                            CONFIG_KERNEL_INIT_PRIORITY_DEFAULT, &enc_api);

DT_INST_FOREACH_STATUS_OKAY(ENC_INST)

static const struct enc_rt_config *enc_cfg(void) { return &enc_rt_config_0; }

#else

int nakano_encb_cmd(char *args, char *reply, size_t size) {
    return snprintf(reply, size, "err encb not supported");
}

#endif
