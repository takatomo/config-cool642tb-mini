/*
 * nakano 設定モジュール：オートマウスレイヤーの戻り方と、戻るキー
 *
 * オートマウスレイヤー（ボールを動かすと自動で入るマウス用のレイヤー）は、ふつうは決めた時間がたつと戻る。
 * 設定 tb.am_exit（ビット）で、戻り方を足せる：
 *   1 … 時間では戻らない（戻るキーやクリックで戻す）
 *   2 … クリックしたら戻る（マウスのボタン &mkp を離したとき）
 *   4 … ほかのキーを押したら戻る（オートマウスレイヤーで「下のレイヤーと同じ」になっているキー。
 *        Shift などの修飾キーは除く。Shift を押しながらクリックできるように）
 *
 * 戻るキー &nkam <値>：
 *   0 … 戻るだけ
 *   1 … 戻って、日本語入力をオフにする
 *   2 … 戻って、日本語入力をオンにする
 * 日本語入力のオン・オフに送るキーは os_mode.c（Mac は かな/英数、Windows は設定 host.ime）。
 * オートマウスに入っていないときに押しても、日本語入力のオン・オフはする。
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT nakano_behavior_automouse_exit

#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <dt-bindings/zmk/hid_usage_pages.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/keymap.h>
#include <zmk/matrix.h>

#include "ball_rt.h"
#include "cfg_settings.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#if DT_NODE_EXISTS(DT_NODELABEL(trackball)) && DT_NODE_HAS_COMPAT(DT_NODELABEL(trackball), nakano_pmw3610)
#include <pmw3610_runtime.h>
#if defined(PMW3610_RUNTIME_HAS_AUTOMOUSE_EXIT)
#define HAVE_DRIVER 1
#endif
#endif

#ifdef HAVE_DRIVER
bool nakano_am_active(void) { return pmw3610_runtime_automouse_active(); }
void nakano_am_exit(void) { pmw3610_runtime_automouse_exit(); }
void nakano_am_test_moved(void) {}
#else
/* ドライバがない（PC 上の試験）：ボールを動かしたことにされたら、オートマウスレイヤーに入ったことにする */
static int test_layer;
bool nakano_am_active(void) { return test_layer > 0; }
void nakano_am_exit(void) {
    if (test_layer > 0) {
        zmk_keymap_layer_deactivate(test_layer, false);
        LOG_INF("NKT am off");
        test_layer = 0;
    }
}
void nakano_am_test_moved(void) {
    int layer = nakano_setting_get(NS_TB_AM_LAYER);
    if (test_layer == 0 && layer > 0 && nakano_setting_get(NS_TB_AM_ON)) {
        test_layer = layer;
        zmk_keymap_layer_activate(layer, false);
        LOG_INF("NKT am on");
    }
}
#endif

/* ---- クリック・ほかのキーで戻る ---- */

#if DT_NODE_EXISTS(DT_NODELABEL(mkp))
#define MKP_DEV DEVICE_DT_NAME(DT_NODELABEL(mkp))
#else
#define MKP_DEV NULL
#endif
/* キーマップで使っていない behavior は ZMK が省くので、ないときは NULL */
#if DT_NODE_EXISTS(DT_NODELABEL(trans))
#define TRANS_DEV DEVICE_DT_NAME(DT_NODELABEL(trans))
#else
#define TRANS_DEV NULL
#endif
#if DT_NODE_EXISTS(DT_NODELABEL(kp))
#define KP_DEV DEVICE_DT_NAME(DT_NODELABEL(kp))
#else
#define KP_DEV NULL
#endif

static bool is_dev(const struct zmk_behavior_binding *b, const char *name) {
    return b && b->behavior_dev && name && !strcmp(b->behavior_dev, name);
}

/* そのキーが、いま有効なレイヤーのどれで決まるか（「下のレイヤーと同じ」を飛ばす） */
static const struct zmk_behavior_binding *resolve(uint32_t position, zmk_keymap_layer_id_t *from) {
    if (position >= ZMK_KEYMAP_LEN) {
        return NULL;
    }
    for (int idx = zmk_keymap_highest_layer_active(); idx >= 0; idx--) {
        zmk_keymap_layer_id_t id = zmk_keymap_layer_index_to_id(idx);
        if (id == ZMK_KEYMAP_LAYER_ID_INVAL ||
            (!zmk_keymap_layer_active(id) && id != zmk_keymap_layer_default())) {
            continue;
        }
        const struct zmk_behavior_binding *b = zmk_keymap_get_layer_binding_at_idx(id, position);
        if (b && b->behavior_dev && !is_dev(b, TRANS_DEV)) {
            *from = id;
            return b;
        }
    }
    return NULL;
}

static bool is_modifier_key(const struct zmk_behavior_binding *b) {
    if (!is_dev(b, KP_DEV)) {
        return false;
    }
    uint32_t page = ZMK_HID_USAGE_PAGE(b->param1), id = ZMK_HID_USAGE_ID(b->param1);
    return page == HID_USAGE_KEY && id >= 0xE0 && id <= 0xE7;
}

static int am_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (ev == NULL || !nakano_am_active()) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    int32_t mode = nakano_setting_get(NS_TB_AM_EXIT);
    zmk_keymap_layer_id_t from = 0;
    const struct zmk_behavior_binding *b = resolve(ev->position, &from);
    if (b == NULL) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    if (!ev->state && (mode & 2) && is_dev(b, MKP_DEV)) {
        nakano_am_exit(); /* クリックを離したら戻る */
    } else if (ev->state && (mode & 4) && from != nakano_setting_get(NS_TB_AM_LAYER) &&
               !is_dev(b, MKP_DEV) && !is_modifier_key(b)) {
        nakano_am_exit(); /* マウス用ではないキーを押したら戻る（そのキーはふつうに働く） */
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(nakano_am, am_listener);
ZMK_SUBSCRIPTION(nakano_am, zmk_position_state_changed);

/* ---- 戻るキー &nkam ---- */

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

static uint32_t ime_key; /* 押したときに送ったキー（離すときに同じものを離す） */

static int on_pressed(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    nakano_am_exit();
    if (binding->param1 == 1 || binding->param1 == 2) {
        ime_key = nakano_os_ime_key(binding->param1 == 2);
        raise_zmk_keycode_state_changed_from_encoded(ime_key, true, event.timestamp);
    }
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_released(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    if (ime_key) {
        raise_zmk_keycode_state_changed_from_encoded(ime_key, false, event.timestamp);
        ime_key = 0;
    }
    return ZMK_BEHAVIOR_OPAQUE;
}

#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
static const struct behavior_parameter_value_metadata param1_values[] = {
    {.display_name = "戻るだけ", .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = 0},
    {.display_name = "戻って日本語オフ", .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = 1},
    {.display_name = "戻って日本語オン", .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = 2},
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

static const struct behavior_driver_api am_api = {
    .binding_pressed = on_pressed,
    .binding_released = on_released,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .parameter_metadata = &metadata,
#endif
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &am_api);

#endif
