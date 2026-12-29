/*
 * nakano 設定モジュール：押しているキー・いまのレイヤーの表示と、キーを押した回数（TailTune の
 * キーマップのタブの「ライブ表示」「よく使うキー」）
 *
 *   live                        ok live <一番上のレイヤーの番号> <オンのレイヤー（16進のビット）> <押しているキー（16進のビット）>
 *                                 押しているキーは、キーの番号 0 が一番下のビット（4 ビットずつ、上の桁が大きい番号）
 *   heat <レイヤー> <開始>       ok heat <レイヤー> <開始> <回数（16進）> …（入りきらなければ最後に +<続き>）
 *   heat clr                    回数を 0 に戻す
 *
 * 押しているキーには、押してから LATCH_MS（150ms）以内のキーも含める。設定アプリは一定の間隔で live を
 * 読むので、それより短いタップ（タップと長押しで動作が変わるキーを軽くたたいたときなど）を見落とさないように。
 *
 * 回数は、キーを押したときに一番上にあったレイヤーごとに数える。数えるのはキーボードの電源が入っている間だけ
 * （フラッシュには書かない。書き込みの回数に上限があるため）。65535 で止まる。
 * 左手のキーも、右手（central）に届いたところで数える。
 *
 * このファイルは、モジュールの target_sources で ZMK 本体のファイルより先にリンクされるので、
 * hold-tap やコンボがキーの通知を受け取る前に、押したそのままのキーを見られる。
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include <zmk/event_manager.h>
#include <zmk/events/position_state_changed.h>
#include <zmk/keymap.h>
#include <zmk/matrix.h>

#include "cfg_channel.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#define KEYS ZMK_KEYMAP_LEN
#define LAYERS ZMK_KEYMAP_LAYERS_LEN
#define WORDS ((KEYS + 31) / 32)

#define LATCH_MS 150

static uint32_t down[WORDS];
static uint32_t pressed_at[KEYS]; /* 最後に押した時刻（ms。0 = まだ押していない） */
static uint16_t counts[LAYERS][KEYS];

static int live_listener(const zmk_event_t *eh) {
    const struct zmk_position_state_changed *ev = as_zmk_position_state_changed(eh);
    if (ev == NULL || ev->position >= KEYS) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    uint32_t bit = BIT(ev->position % 32);
    if (ev->state) {
        down[ev->position / 32] |= bit;
        pressed_at[ev->position] = k_uptime_get_32() | 1;
        int layer = zmk_keymap_highest_layer_active();
        if (layer >= 0 && layer < LAYERS && counts[layer][ev->position] < UINT16_MAX) {
            counts[layer][ev->position]++;
        }
    } else {
        down[ev->position / 32] &= ~bit;
    }
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(nakano_live, live_listener);
ZMK_SUBSCRIPTION(nakano_live, zmk_position_state_changed);

int nakano_live_cmd(const char *cmd, char *reply, size_t size) {
    if (!strcmp(cmd, "live")) {
        uint32_t active = 0;
        for (int i = 0; i < LAYERS && i < 32; i++) {
            if (zmk_keymap_layer_active(zmk_keymap_layer_index_to_id(i))) {
                active |= BIT(i);
            }
        }
        int w = snprintf(reply, size, "ok live %d %x ", (int)zmk_keymap_highest_layer_active(),
                         active);
        /* 押しているキー（離していても、押してから LATCH_MS 以内なら押していることにする） */
        uint32_t shown[WORDS], now = k_uptime_get_32();
        memcpy(shown, down, sizeof(shown));
        for (int i = 0; i < KEYS; i++) {
            if (pressed_at[i] && now - pressed_at[i] < LATCH_MS) {
                shown[i / 32] |= BIT(i % 32);
            }
        }
        /* 上の番号から 16 進で書く（先頭の 0 は省く） */
        bool started = false;
        for (int n = (KEYS + 3) / 4 - 1; n >= 0 && w + 2 < (int)size; n--) {
            int pos = n * 4;
            unsigned nib = (shown[pos / 32] >> (pos % 32)) & 0xF;
            if (nib || started || n == 0) {
                reply[w++] = "0123456789abcdef"[nib];
                started = true;
            }
        }
        reply[w] = '\0';
        return 0;
    }
    if (!strcmp(cmd, "heat clr")) {
        memset(counts, 0, sizeof(counts));
        snprintf(reply, size, "ok heat clr");
        return 0;
    }
    int layer = -1, start = 0;
    if (sscanf(cmd, "heat %d %d", &layer, &start) < 1 || layer < 0 || layer >= LAYERS || start < 0 ||
        start > KEYS) {
        snprintf(reply, size, "err heat syntax");
        return 0;
    }
    int w = snprintf(reply, size, "ok heat %d %d", layer, start);
    int i = start;
    for (; i < KEYS; i++) {
        if (w + 6 + 5 >= (int)size) {
            break; /* 続きの印（+番号）が入る分を残す */
        }
        w += snprintf(reply + w, size - w, " %x", counts[layer][i]);
    }
    if (i < KEYS) {
        snprintf(reply + w, size - w, " +%d", i);
    }
    return 0;
}
