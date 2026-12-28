/*
 * nakano 設定モジュール：設定アプリから変更できるコンボ
 *
 * ZMK 本体の combo.c（MIT, Copyright (c) 2020 The ZMK Contributors）の判定処理をそのまま使い、
 * コンボの一覧（どのキーの組み合わせで、何を出すか）だけを、ビルド時の固定表から
 * 実行中に変更・保存できる表に置き換えたもの。
 *
 * 既定のコンボはキーマップの「nakano,combos」ノードに、ZMK の combos と同じ書き方で書く。
 * 設定アプリで変更すると、その内容がフラッシュに保存されて既定より優先される（combo reset で既定に戻る）。
 * キーマップに zmk,combos ノードを書くと ZMK 本体のコンボも動いて二重になるので書かないこと。
 *
 * ZMK 本体のコンボと同じく「hold-tap の後、tap-dance と keymap の前」でキーの押下を受け取る。
 * これにより連続する J+K は物理キーが割り込むことなく同じ仮想位置へ届く。
 *
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/util.h>

#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/hid.h>
#include <zmk/keymap.h>
#include <zmk/matrix.h>
#include <zmk/virtual_key_position.h>

#include "combo_rt.h"
#if defined(TAKATOMO_INPUT_ORDER)
#include "tap_order.h"
#endif

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#define MAX_PRESSED_COMBOS 4
/* 仮想キー位置：ZMK 本体のコンボ等と重ならないよう、十分離れた番号を使う */
#define COMBO_VIRTUAL_POSITION(idx) (ZMK_VIRTUAL_KEY_POSITION_COMBO(0) + 200 + (idx))

/* ---- 保存される形（フラッシュ） ---- */
#define STORE_VERSION 1

struct combo_store {
    uint8_t version;
    uint8_t reserved[3];
    struct nakano_combo entries[NAKANO_COMBO_MAX];
};

static struct combo_store store;
/* 設定コマンドは cfg_channel の system workqueue で直列処理する。
 * 書き込みに成功するまでは、読み取り中の store を変更しない。 */
static struct combo_store next_store;
BUILD_ASSERT(NAKANO_COMBO_MAX <= 32, "コンボ候補のビットマスクは32ビットです");
BUILD_ASSERT(sizeof(store) <= 1024, "コンボの保存枠は1KiB以内です");

/* ---- 判定に使う形（ZMK の combo.c と同じ） ---- */
struct combo_cfg {
    int32_t key_positions[NAKANO_COMBO_MAX_KEYS];
    int16_t key_position_len;
    int16_t require_prior_idle_ms;
    int32_t timeout_ms;
    uint32_t layer_mask;
    char behavior_name[sizeof(((struct nakano_combo *)0)->behavior)];
    struct zmk_behavior_binding behavior;
    bool slow_release;
    uint8_t store_idx; /* store.entries の何番目か */
};

struct active_combo {
    uint16_t combo_idx;
    uint16_t key_positions_pressed_count;
    struct zmk_position_state_changed_event key_positions_pressed[NAKANO_COMBO_MAX_KEYS];
};

static struct combo_cfg combos[NAKANO_COMBO_MAX];
static int combo_count;

static uint8_t pressed_keys_count;
static struct zmk_position_state_changed_event pressed_keys[NAKANO_COMBO_MAX_KEYS];
static uint32_t candidates; /* 最大32個のコンボ → 1語で足りる */
static int16_t fully_pressed_combo = INT16_MAX;
static uint32_t combo_lookup[ZMK_KEYMAP_LEN];
static struct active_combo active_combos[MAX_PRESSED_COMBOS];
static uint8_t active_combo_count;

static struct k_work_delayable timeout_task;
static int64_t timeout_task_timeout_at;
static int64_t last_tapped_timestamp = INT32_MIN;
static int64_t last_combo_timestamp = INT32_MIN;

/* 表を作り直す必要があるが、コンボの途中なので待っている */
static bool rebuild_pending;
static void rebuild_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(rebuild_work, rebuild_work_handler);

static void store_last_tapped(int64_t timestamp) {
    if (timestamp > last_combo_timestamp) {
        last_tapped_timestamp = timestamp;
    }
}

/* ---- 既定のコンボ（キーマップの nakano,combos ノード） ---- */
#define DT_DRV_COMPAT nakano_combos

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

#define PROP_BIT_AT_IDX(n, prop, idx) BIT(DT_PROP_BY_IDX(n, prop, idx))
#define NODE_PROP_BITMASK(n, prop)                                                                 \
    COND_CODE_1(DT_NODE_HAS_PROP(n, prop),                                                         \
                (DT_FOREACH_PROP_ELEM_SEP(n, prop, PROP_BIT_AT_IDX, (|))), (0))
#define BINDING_PARAM(n, cell)                                                                     \
    COND_CODE_0(DT_PHA_HAS_CELL_AT_IDX(n, bindings, 0, cell), (0),                                 \
                (DT_PHA_BY_IDX(n, bindings, 0, cell)))

#define COMBO_DEFAULT(n)                                                                           \
    {                                                                                              \
        .used = 1,                                                                                 \
        .key_count = DT_PROP_LEN(n, key_positions),                                                \
        .keys = {DT_FOREACH_PROP_ELEM_SEP(n, key_positions, DT_PROP_BY_IDX, (, ))},                \
        .slow_release = DT_PROP(n, slow_release),                                                  \
        .timeout_ms = DT_PROP(n, timeout_ms),                                                      \
        .prior_idle_ms = DT_PROP(n, require_prior_idle_ms),                                        \
        .layer_mask = NODE_PROP_BITMASK(n, layers),                                                \
        .behavior = DEVICE_DT_NAME(DT_PHANDLE_BY_IDX(n, bindings, 0)),                             \
        .param1 = BINDING_PARAM(n, param1),                                                        \
        .param2 = BINDING_PARAM(n, param2),                                                        \
    }

#define COMBO_CHECK(n)                                                                             \
    BUILD_ASSERT(DT_PROP_LEN(n, key_positions) >= 1 &&                                             \
                     DT_PROP_LEN(n, key_positions) <= NAKANO_COMBO_MAX_KEYS,                       \
                 "コンボのキーは1〜4個");

DT_INST_FOREACH_CHILD(0, COMBO_CHECK)

static const struct nakano_combo dt_defaults[] = {
    DT_INST_FOREACH_CHILD_SEP(0, COMBO_DEFAULT, (, ))};

BUILD_ASSERT(ARRAY_SIZE(dt_defaults) <= NAKANO_COMBO_MAX, "既定コンボが設定枠を超えています");

#else
static const struct nakano_combo dt_defaults[0];
#endif

static void set_defaults(struct combo_store *dest) {
    memset(dest, 0, sizeof(*dest));
    dest->version = STORE_VERSION;
    for (size_t i = 0; i < ARRAY_SIZE(dt_defaults); i++) {
        dest->entries[i] = dt_defaults[i];
    }
}

/* ---- 保存された表から判定用の表を作る（キー数の少ない順に並べる：combo.c と同じ前提） ---- */
static void rebuild_now(void) {
    combo_count = 0;
    memset(combo_lookup, 0, sizeof(combo_lookup));

    for (int len = 1; len <= NAKANO_COMBO_MAX_KEYS; len++) {
        for (int i = 0; i < NAKANO_COMBO_MAX; i++) {
            const struct nakano_combo *e = &store.entries[i];
            if (!e->used || e->key_count != len) {
                continue;
            }
            struct combo_cfg *c = &combos[combo_count];
            memset(c, 0, sizeof(*c));
            c->key_position_len = e->key_count;
            for (int k = 0; k < e->key_count; k++) {
                c->key_positions[k] = e->keys[k];
            }
            c->timeout_ms = e->timeout_ms;
            c->require_prior_idle_ms = e->prior_idle_ms;
            c->layer_mask = e->layer_mask;
            c->slow_release = e->slow_release;
            /* 設定画面で変更・削除されても、押下と解放には同じ名前と引数を使う。 */
            memcpy(c->behavior_name, e->behavior, sizeof(c->behavior_name));
            c->behavior.behavior_dev = c->behavior_name;
            c->behavior.param1 = e->param1;
            c->behavior.param2 = e->param2;
            c->store_idx = i;

            for (int k = 0; k < e->key_count; k++) {
                if (e->keys[k] < ZMK_KEYMAP_LEN) {
                    combo_lookup[e->keys[k]] |= BIT(combo_count);
                }
            }
            combo_count++;
        }
    }
    rebuild_pending = false;
    LOG_INF("nakano combos: %d active", combo_count);
}

static bool idle(void) { return pressed_keys_count == 0 && active_combo_count == 0; }

static void rebuild_work_handler(struct k_work *work) {
    /* この単一CPUで、空きの確認と表の入替の間に入力を挟ませない。 */
    k_sched_lock();
    bool busy = !idle();
    if (!busy) {
        rebuild_now();
    }
    k_sched_unlock();
    if (busy) {
        k_work_reschedule(&rebuild_work, K_MSEC(50));
    }
}

static void request_rebuild(void) {
    rebuild_pending = true;
    k_work_reschedule(&rebuild_work, K_NO_WAIT);
}

static int commit_edit(void) {
#if IS_ENABLED(CONFIG_SETTINGS)
    int err = settings_save_one("nakano/combos", &next_store, sizeof(next_store));
    if (err) {
        LOG_WRN("failed to save combos: %d", err);
        return -EIO;
    }
#endif
    store = next_store;
    request_rebuild();
    return 0;
}

/* ======================================================================== */
/* 以下、判定処理は ZMK の combo.c と同じ                                    */
/* ======================================================================== */

static bool combo_active_on_layer(const struct combo_cfg *combo, uint8_t layer) {
    if (!combo->layer_mask) {
        return true;
    }
    return combo->layer_mask & BIT(layer);
}

static bool is_quick_tap(const struct combo_cfg *combo, int64_t timestamp) {
    return (last_tapped_timestamp + combo->require_prior_idle_ms) > timestamp;
}

static int setup_candidates_for_first_keypress(int32_t position, int64_t timestamp) {
    int number_of_combo_candidates = 0;
    uint8_t highest_active_layer = zmk_keymap_highest_layer_active();

    if (position < 0 || position >= ZMK_KEYMAP_LEN) {
        return 0;
    }
    for (int i = 0; i < combo_count; i++) {
        if (combo_lookup[position] & BIT(i)) {
            const struct combo_cfg *combo = &combos[i];
            if (combo_active_on_layer(combo, highest_active_layer) &&
                !is_quick_tap(combo, timestamp)) {
                candidates |= BIT(i);
                number_of_combo_candidates++;
            }
        }
    }
    return number_of_combo_candidates;
}

static int filter_candidates(int32_t position) {
    if (position < 0 || position >= ZMK_KEYMAP_LEN) {
        candidates = 0;
        return 0;
    }
    candidates &= combo_lookup[position];
    if (candidates == 0) {
        return 0;
    }
    return (candidates & (candidates - 1)) == 0 ? 1 : 2;
}

static int64_t first_candidate_timeout(void) {
    if (pressed_keys_count == 0) {
        return LLONG_MAX;
    }
    int64_t first_timeout = LLONG_MAX;
    for (int i = 0; i < combo_count; i++) {
        if (candidates & BIT(i)) {
            first_timeout = MIN(first_timeout, combos[i].timeout_ms);
        }
    }
    if (first_timeout == LLONG_MAX) {
        return LLONG_MAX;
    }
    return pressed_keys[0].data.timestamp + first_timeout;
}

static inline bool candidate_is_completely_pressed(const struct combo_cfg *candidate) {
    return candidate->key_position_len == pressed_keys_count;
}

static int cleanup(void);

static int filter_timed_out_candidates(int64_t timestamp) {
    int remaining_candidates = 0;
    for (int i = 0; i < combo_count; i++) {
        if (candidates & BIT(i)) {
            if (pressed_keys[0].data.timestamp + combos[i].timeout_ms > timestamp) {
                remaining_candidates++;
            } else {
                candidates &= ~BIT(i);
            }
        }
    }
    LOG_DBG(
        "after filtering out timed out combo candidates: remaining_candidates=%d timestamp=%lld",
        remaining_candidates, timestamp);
    return remaining_candidates;
}

static int capture_pressed_key(const struct zmk_position_state_changed *ev) {
    if (pressed_keys_count == NAKANO_COMBO_MAX_KEYS) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    pressed_keys[pressed_keys_count++] = copy_raised_zmk_position_state_changed(ev);
    return ZMK_EV_EVENT_CAPTURED;
}

static int release_pressed_keys(void) {
    uint8_t count = pressed_keys_count;
    pressed_keys_count = 0;
    for (int i = 0; i < count; i++) {
        struct zmk_position_state_changed_event *ev = &pressed_keys[i];
        if (i == 0) {
            ZMK_EVENT_RELEASE(*ev);
        } else {
            ZMK_EVENT_RAISE(*ev);
        }
    }
    return count;
}

static inline int press_combo_behavior(int combo_idx, const struct combo_cfg *combo,
                                       int64_t timestamp) {
    struct zmk_behavior_binding_event event = {
        .position = COMBO_VIRTUAL_POSITION(combo->store_idx),
        .timestamp = timestamp,
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
        .source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL,
#endif
    };
#if defined(TAKATOMO_INPUT_ORDER)
    personal_before_chord(event.position, timestamp);
#endif
    last_combo_timestamp = timestamp;
    return zmk_behavior_invoke_binding(&combo->behavior, event, true);
}

static inline int release_combo_behavior(int combo_idx, const struct combo_cfg *combo,
                                         int64_t timestamp) {
    struct zmk_behavior_binding_event event = {
        .position = COMBO_VIRTUAL_POSITION(combo->store_idx),
        .timestamp = timestamp,
#if IS_ENABLED(CONFIG_ZMK_SPLIT)
        .source = ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL,
#endif
    };
    return zmk_behavior_invoke_binding(&combo->behavior, event, false);
}

static void move_pressed_keys_to_active_combo(struct active_combo *active_combo) {
    int combo_length = MIN(pressed_keys_count, combos[active_combo->combo_idx].key_position_len);
    for (int i = 0; i < combo_length; i++) {
        active_combo->key_positions_pressed[i] = pressed_keys[i];
    }
    active_combo->key_positions_pressed_count = combo_length;
    for (int i = 0; i + combo_length < pressed_keys_count; i++) {
        pressed_keys[i] = pressed_keys[i + combo_length];
    }
    pressed_keys_count -= combo_length;
}

static struct active_combo *store_active_combo(int32_t combo_idx) {
    for (int i = 0; i < MAX_PRESSED_COMBOS; i++) {
        if (active_combos[i].combo_idx == UINT16_MAX) {
            active_combos[i].combo_idx = combo_idx;
            active_combo_count++;
            return &active_combos[i];
        }
    }
    return NULL;
}

static void activate_combo(int combo_idx) {
    struct active_combo *active_combo = store_active_combo(combo_idx);
    if (active_combo == NULL) {
        release_pressed_keys();
        return;
    }
    move_pressed_keys_to_active_combo(active_combo);
    press_combo_behavior(combo_idx, &combos[combo_idx],
                         active_combo->key_positions_pressed[0].data.timestamp);
}

static void deactivate_combo(int active_combo_index) {
    active_combo_count--;
    if (active_combo_index != active_combo_count) {
        memcpy(&active_combos[active_combo_index], &active_combos[active_combo_count],
               sizeof(struct active_combo));
    }
    active_combos[active_combo_count] = (struct active_combo){0};
    active_combos[active_combo_count].combo_idx = UINT16_MAX;
}

static bool release_combo_key(int32_t position, int64_t timestamp, bool pointer_only) {
    for (int combo_idx = 0; combo_idx < active_combo_count; combo_idx++) {
        struct active_combo *active_combo = &active_combos[combo_idx];
        if (pointer_only) {
            const struct combo_cfg *c = &combos[active_combo->combo_idx];
            const char *name = c->behavior_name;
            /* A leftover key of an already-ended combo has no effects. The
             * modifiers of Ctrl/Alt + click belong to the pointer gesture. */
            bool residual = !c->slow_release &&
                            active_combo->key_positions_pressed_count < c->key_position_len;
            if (!residual && strcmp(name, "mouse_key_press") && strcmp(name, "double_click") &&
                strcmp(name, "mouse_scroll") && strcmp(name, "ctrl_mb1") && strcmp(name, "alt_mb1")) {
                continue;
            }
        }

        bool key_released = false;
        bool all_keys_pressed = active_combo->key_positions_pressed_count ==
                                combos[active_combo->combo_idx].key_position_len;
        bool all_keys_released = true;
        for (int i = 0; i < active_combo->key_positions_pressed_count; i++) {
            if (key_released) {
                active_combo->key_positions_pressed[i - 1] = active_combo->key_positions_pressed[i];
                all_keys_released = false;
            } else if (active_combo->key_positions_pressed[i].data.position != position) {
                all_keys_released = false;
            } else {
                key_released = true;
            }
        }

        if (key_released) {
            active_combo->key_positions_pressed_count--;
            const struct combo_cfg *c = &combos[active_combo->combo_idx];
            if ((c->slow_release && all_keys_released) || (!c->slow_release && all_keys_pressed)) {
                release_combo_behavior(active_combo->combo_idx, c, timestamp);
            }
            if (all_keys_released) {
                deactivate_combo(combo_idx);
            }
            return true;
        }
    }
    return false;
}

static int cleanup(void) {
    k_work_cancel_delayable(&timeout_task);
    timeout_task_timeout_at = 0;
    candidates = 0;
    if (fully_pressed_combo != INT16_MAX) {
        activate_combo(fully_pressed_combo);
        fully_pressed_combo = INT16_MAX;
    }
    return release_pressed_keys();
}

static void update_timeout_task(void) {
    int64_t first_timeout = first_candidate_timeout();
    if (timeout_task_timeout_at == first_timeout) {
        return;
    }
    if (first_timeout == LLONG_MAX) {
        timeout_task_timeout_at = 0;
        k_work_cancel_delayable(&timeout_task);
        return;
    }
    int64_t remaining = first_timeout - k_uptime_get();
    if (k_work_reschedule(&timeout_task, remaining > 0 ? K_MSEC(remaining) : K_NO_WAIT) >= 0) {
        timeout_task_timeout_at = first_timeout;
    }
}

static int position_state_down(const zmk_event_t *ev, struct zmk_position_state_changed *data) {
    int num_candidates = 0;
#if defined(TAKATOMO_INPUT_ORDER)
    personal_interrupt_backspace(data->position, data->timestamp);
#endif
    if (pressed_keys_count) {
        filter_timed_out_candidates(data->timestamp);
        num_candidates = filter_candidates(data->position);
        /* A complete pair (e.g. I+P) can still be awaiting a third key.
         * If this press rules that out, finish the pair *before* storing
         * the new key. J is then eligible to start J+K, not a stray J. */
        if (!num_candidates && fully_pressed_combo != INT16_MAX &&
            pressed_keys_count == combos[fully_pressed_combo].key_position_len) {
            cleanup();
        }
    }
    if (!pressed_keys_count) {
        num_candidates = setup_candidates_for_first_keypress(data->position, data->timestamp);
        if (num_candidates == 0) {
            return ZMK_EV_EVENT_BUBBLE;
        }
    }

    int ret = capture_pressed_key(data);
    update_timeout_task();
#if defined(TAKATOMO_INPUT_ORDER)
    if (pressed_keys_count == 1 && num_candidates) {
        personal_pending_tap(data->position, data->timestamp, timeout_task_timeout_at);
    }
#endif

    if (num_candidates) {
        for (int i = 0; i < combo_count; i++) {
            if (candidates & BIT(i)) {
                const struct combo_cfg *candidate_combo = &combos[i];
                if (candidate_is_completely_pressed(candidate_combo)) {
                    fully_pressed_combo = i;
                    if (num_candidates == 1) {
                        cleanup();
                    }
                }
                return ret;
            }
        }
    } else {
        cleanup();
        return ret;
    }
    return -EINVAL;
}

static int position_state_up(const zmk_event_t *ev, struct zmk_position_state_changed *data) {
#if defined(TAKATOMO_INPUT_ORDER)
    /* An earlier Q/C release can send Eisu and clear the modifier mask.
     * End Windows Ctrl+H first, so a held Backspace cannot gain Ctrl. */
    personal_interrupt_backspace(data->position, data->timestamp);
#endif
    /* A pointer or residual release does not end a new pair or triple.
     * Other modifier/layer actions still flush keys before changing state. */
    if (pressed_keys_count && active_combo_count &&
        release_combo_key(data->position, data->timestamp, true)) {
        return ZMK_EV_EVENT_HANDLED;
    }
    int released_keys = cleanup();
    if (release_combo_key(data->position, data->timestamp, false)) {
        return ZMK_EV_EVENT_HANDLED;
    }
    if (released_keys > 1) {
        struct zmk_position_state_changed_event dupe_ev =
            copy_raised_zmk_position_state_changed(data);
        ZMK_EVENT_RAISE(dupe_ev);
        return ZMK_EV_EVENT_CAPTURED;
    }
    return ZMK_EV_EVENT_BUBBLE;
}

static void combo_timeout_handler(struct k_work *item) {
    if (timeout_task_timeout_at == 0 || k_uptime_get() < timeout_task_timeout_at) {
        return;
    }
    if (filter_timed_out_candidates(timeout_task_timeout_at) == 0) {
        cleanup();
    }
    update_timeout_task();
}

static int combo_listener(const zmk_event_t *eh) {
    struct zmk_position_state_changed *data = as_zmk_position_state_changed(eh);
    if (data != NULL) {
        return data->state ? position_state_down(eh, data) : position_state_up(eh, data);
    }
    struct zmk_keycode_state_changed *kev = as_zmk_keycode_state_changed(eh);
    if (kev != NULL && kev->state && !is_mod(kev->usage_page, kev->keycode)) {
        store_last_tapped(kev->timestamp);
    }
    return ZMK_EV_EVENT_BUBBLE;
}

/* 捕まえたイベントを放す（ZMK_EVENT_RELEASE）と、ZMK は捕まえたリスナーの次から処理を続ける */
ZMK_LISTENER(nakano_combo, combo_listener);
ZMK_SUBSCRIPTION(nakano_combo, zmk_position_state_changed);
ZMK_SUBSCRIPTION(nakano_combo, zmk_keycode_state_changed);

/* ======================================================================== */
/* 設定アプリ向けの関数                                                      */
/* ======================================================================== */

const struct nakano_combo *nakano_combo_get(int idx) {
    if (idx < 0 || idx >= NAKANO_COMBO_MAX) {
        return NULL;
    }
    return &store.entries[idx];
}

static int validate_combo(const struct nakano_combo *c) {
    if (!c || c->slow_release > 1 || c->prior_idle_ms < -1) {
        return -EINVAL;
    }
    if (c->key_count < 1 || c->key_count > NAKANO_COMBO_MAX_KEYS) {
        return -EINVAL;
    }
    for (int i = 0; i < c->key_count; i++) {
        if (c->keys[i] >= ZMK_KEYMAP_LEN) {
            return -EINVAL;
        }
        for (int j = 0; j < i; j++) {
            if (c->keys[i] == c->keys[j]) {
                return -EINVAL;
            }
        }
    }
    if (c->timeout_ms < 10 || c->timeout_ms > 2000) {
        return -EINVAL;
    }
    if (memchr(c->behavior, '\0', sizeof(c->behavior)) == NULL ||
        zmk_behavior_get_binding(c->behavior) == NULL) {
        return -ENODEV; /* そんな動作（behavior）はない */
    }
    return 0;
}

int nakano_combo_set(int idx, const struct nakano_combo *c) {
    if (idx < 0 || idx >= NAKANO_COMBO_MAX) {
        return -EINVAL;
    }
    int err = validate_combo(c);
    if (err) {
        return err;
    }
    next_store = store;
    next_store.entries[idx] = *c;
    next_store.entries[idx].used = 1;
    return commit_edit();
}

int nakano_combo_delete(int idx) {
    if (idx < 0 || idx >= NAKANO_COMBO_MAX) {
        return -EINVAL;
    }
    next_store = store;
    memset(&next_store.entries[idx], 0, sizeof(next_store.entries[idx]));
    return commit_edit();
}

int nakano_combo_reset(void) {
    set_defaults(&next_store);
    return commit_edit();
}

/* ---- 起動時：保存された表を読む（なければ既定） ---- */
#if IS_ENABLED(CONFIG_SETTINGS)

static int combos_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    if (len != sizeof(store)) {
        return 0; /* 形式が違う（古い版など）→ 既定のまま */
    }
    /* 700 バイトを超えるので、スタックには置かない（static）。保存データの読み込みは起動時に main スレッドで
     * 動き、そのスタックは 1〜2KB しかない。以前はここをスタックに置いていたため、コンボを保存すると
     * 次の起動からスタックがあふれて、ファーム全体が止まっていた */
    static struct combo_store tmp;
    if (read_cb(cb_arg, &tmp, sizeof(tmp)) != sizeof(tmp) || tmp.version != STORE_VERSION) {
        return 0;
    }
    for (int i = 0; i < NAKANO_COMBO_MAX; i++) {
        const struct nakano_combo *c = &tmp.entries[i];
        if (c->used > 1 || (c->used && validate_combo(c))) {
            LOG_WRN("invalid combo at slot %d, keeping defaults", i);
            return 0;
        }
    }
    store = tmp;
    return 0;
}

static int combos_commit(void) {
    request_rebuild();
    return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(nakano_combos, "nakano/combos", NULL, combos_set, combos_commit,
                               NULL);
#endif

static int combo_rt_init(void) {
    for (int i = 0; i < MAX_PRESSED_COMBOS; i++) {
        active_combos[i].combo_idx = UINT16_MAX;
    }
    k_work_init_delayable(&timeout_task, combo_timeout_handler);
    set_defaults(&store);
    rebuild_now();
    return 0;
}

SYS_INIT(combo_rt_init, APPLICATION, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT);
