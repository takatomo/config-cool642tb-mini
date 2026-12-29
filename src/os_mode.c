/*
 * nakano 設定モジュール：Mac / Windows の切り替え
 *
 * 設定 os.mac（0 = Windows、1 = Mac）を、キー &nkos <値> か設定アプリで切り替える。
 *   &nkos 0 … 切り替える（Windows ⇔ Mac）  &nkos 1 … Windows にする  &nkos 2 … Mac にする
 * Mac のとき：
 *   - os.swap = 1 なら、Ctrl と ⌘（Command）を入れ替えて PC に送る（キーマップの Ctrl+C が ⌘+C になる。逆も同じ）
 *   - os.layer に決めたレイヤーを重ねる（Mac 用に変えたいキーだけを、そのレイヤーに置いておく）
 * 日本語入力のオン・オフのキー（&nkam で使う）：
 *   Mac … かな（LANG1）/ 英数（LANG2）
 *   Windows … host.ime = 0 なら 変換 / 無変換、1 なら LANG1 / LANG2
 *   （Windows の IME の設定で、そのキーに「IME オン」「IME オフ」を割り当てておく必要がある場合がある）
 *
 * SPDX-License-Identifier: MIT
 */

#define DT_DRV_COMPAT nakano_behavior_os_mode

#include <zephyr/device.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <dt-bindings/zmk/hid_usage_pages.h>
#include <dt-bindings/zmk/keys.h>
#include <dt-bindings/zmk/modifiers.h>
#include <drivers/behavior.h>
#include <zmk/behavior.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/keymap.h>

#include "ball_rt.h"
#include "cfg_settings.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

uint32_t nakano_os_ime_key(bool on) {
    if (nakano_setting_get(NS_OS_MAC) || nakano_setting_get(NS_HOST_IME) == 1) {
        return on ? LANG1 : LANG2;
    }
    return on ? INT4 : INT5; /* 変換 / 無変換 */
}

/* ---- Ctrl と ⌘ の入れ替え ---- */

static uint8_t swapped[256 / 8]; /* 押したときに入れ替えたキー（離すときも同じように入れ替える） */

static uint8_t swap_code(uint8_t c) {
    switch (c) {
    case 0xE0: return 0xE3; /* 左 Ctrl → 左 ⌘ */
    case 0xE3: return 0xE0;
    case 0xE4: return 0xE7; /* 右 Ctrl → 右 ⌘ */
    case 0xE7: return 0xE4;
    default: return c;
    }
}

static uint8_t swap_mods(uint8_t m) {
    uint8_t out = m & ~(MOD_LCTL | MOD_LGUI | MOD_RCTL | MOD_RGUI);
    out |= (m & MOD_LCTL) ? MOD_LGUI : 0;
    out |= (m & MOD_LGUI) ? MOD_LCTL : 0;
    out |= (m & MOD_RCTL) ? MOD_RGUI : 0;
    out |= (m & MOD_RGUI) ? MOD_RCTL : 0;
    return out;
}

void nakano_os_apply(struct zmk_keycode_state_changed *ev) {
    if (ev->usage_page != HID_USAGE_KEY || ev->keycode > 0xFF) {
        return;
    }
    uint8_t code = ev->keycode, bit = BIT(code % 8);
    bool on;
    if (ev->state) {
        on = nakano_setting_get(NS_OS_MAC) && nakano_setting_get(NS_OS_SWAP);
        if (on) {
            swapped[code / 8] |= bit;
        } else {
            swapped[code / 8] &= ~bit;
        }
    } else {
        on = (swapped[code / 8] & bit) != 0;
        swapped[code / 8] &= ~bit;
    }
    if (on) {
        ev->keycode = swap_code(code);
        ev->implicit_modifiers = swap_mods(ev->implicit_modifiers);
    }
}

/* ---- Mac のときに重ねるレイヤー ---- */

static int on_layer; /* いま重ねているレイヤー（0 = なし） */

static void layer_work_cb(struct k_work *work) {
    int want = nakano_setting_get(NS_OS_MAC) ? nakano_setting_get(NS_OS_LAYER) : 0;
    if (want == on_layer) {
        return;
    }
    if (on_layer > 0) {
        zmk_keymap_layer_deactivate(on_layer, false);
    }
    if (want > 0) {
        zmk_keymap_layer_activate(want, false);
    }
    on_layer = want;
}

static K_WORK_DEFINE(layer_work, layer_work_cb);

void nakano_os_changed(void) { k_work_submit(&layer_work); }

/* ---- &nkos ---- */

#if DT_HAS_COMPAT_STATUS_OKAY(DT_DRV_COMPAT)

static int on_pressed(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    int32_t mac = binding->param1 == 0 ? !nakano_setting_get(NS_OS_MAC) : binding->param1 == 2;
    nakano_setting_set_key("os.mac", mac);
    LOG_INF("NKT os mac=%d", mac);
    return ZMK_BEHAVIOR_OPAQUE;
}

static int on_released(struct zmk_behavior_binding *binding, struct zmk_behavior_binding_event event) {
    return ZMK_BEHAVIOR_OPAQUE;
}

#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
static const struct behavior_parameter_value_metadata param1_values[] = {
    {.display_name = "切り替え", .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = 0},
    {.display_name = "Windows", .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = 1},
    {.display_name = "Mac", .type = BEHAVIOR_PARAMETER_VALUE_TYPE_VALUE, .value = 2},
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

static const struct behavior_driver_api os_api = {
    .binding_pressed = on_pressed,
    .binding_released = on_released,
#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_METADATA)
    .parameter_metadata = &metadata,
#endif
};

BEHAVIOR_DT_INST_DEFINE(0, NULL, NULL, NULL, NULL, POST_KERNEL, CONFIG_KERNEL_INIT_PRIORITY_DEFAULT,
                        &os_api);

#endif
