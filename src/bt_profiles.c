/*
 * nakano 設定モジュール：Bluetooth の接続先（ZMK のプロファイル）の管理（TailTune の Bluetooth のタブ）
 *
 *   btp                     ok btp <使用中の番号> <数> <この命令の通り道> <状態:アドレス> ...
 *                             通り道：u = USB、b<番号> = Bluetooth（その接続先の番号。分からなければ b-1）
 *                             状態：c = つながっている、p = ペアリング済み（つながっていない）、e = 空き
 *                             アドレス：12 桁の 16 進（空きは -）
 *   btp names               ok btp names <メモ（16 進 / ->> ...
 *   btp sel <番号>          その接続先に切り替える
 *   btp clr <番号>          その接続先の登録（ペアリング）を消す。メモも消す
 *   btp clrall              すべての登録を消す（番号 0 に戻る）。メモも消す
 *   btp addr                このキーボードの Bluetooth の住所（12 桁の 16 進）。版数 14 から
 *   btp name <番号> <16進|-> メモを付ける（UTF-8 で 15 バイトまで。キーボードに保存）
 *
 * 切り替え・登録の削除は ZMK 本体の関数（&bt と同じもの）を呼ぶだけ。ZMK は使用中の接続先の登録しか
 * 消せないので、ほかの番号を消すときは、いったんその番号に切り替えて消し、元の番号に戻す。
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

#include "cfg_channel.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#if IS_ENABLED(CONFIG_ZMK_BLE)

#include <zephyr/bluetooth/addr.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zmk/ble.h>

#define MEMO_MAX 15

static char memos[ZMK_BLE_PROFILE_COUNT][MEMO_MAX + 1];

static void save_memo(int i) {
#if IS_ENABLED(CONFIG_SETTINGS)
    char key[24];
    snprintf(key, sizeof(key), "nakano/btn/%d", i);
    int err = memos[i][0] ? settings_save_one(key, memos[i], strlen(memos[i]))
                          : settings_delete(key);
    if (err) {
        LOG_ERR("bt memo save failed: %d", err);
    }
#endif
}

#if IS_ENABLED(CONFIG_SETTINGS)
static int memo_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    int i = atoi(name);
    if (i < 0 || i >= ZMK_BLE_PROFILE_COUNT || len > MEMO_MAX) {
        return 0;
    }
    int n = read_cb(cb_arg, memos[i], len);
    memos[i][n > 0 ? n : 0] = '\0';
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(nakano_btn, "nakano/btn", NULL, memo_settings_set, NULL, NULL);
#endif

static char state_of(int i) {
    if (zmk_ble_profile_is_connected(i)) {
        return 'c';
    }
    return zmk_ble_profile_is_open(i) ? 'e' : 'p';
}

static int hexval(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* 使用中でない番号の登録を消す：その番号に切り替えて消し、元の番号に戻す */
static void clear_profile(int i) {
    int prev = zmk_ble_active_profile_index();
    if (i != prev) {
        zmk_ble_prof_select(i);
    }
    zmk_ble_clear_bonds();
    if (i != prev) {
        zmk_ble_prof_select(prev);
    }
    memos[i][0] = '\0';
    save_memo(i);
}

int nakano_bt_profiles_cmd(const char *args, char *reply, size_t size) {
    const int count = ZMK_BLE_PROFILE_COUNT;

    if (!*args) {
        int via = nakano_cfg_request_via_ble() ? nakano_cfg_hid_ble_profile() : -2;
        int w = via == -2 ? snprintf(reply, size, "ok btp %d %d u", zmk_ble_active_profile_index(), count)
                          : snprintf(reply, size, "ok btp %d %d b%d", zmk_ble_active_profile_index(),
                                     count, via);
        for (int i = 0; i < count && w + 16 < (int)size; i++) {
            char st = state_of(i);
            bt_addr_le_t *a = zmk_ble_profile_address(i);
            if (st == 'e' || !a) {
                w += snprintf(reply + w, size - w, " %c:-", st);
            } else {
                /* 表示する順（上位バイトから） */
                w += snprintf(reply + w, size - w, " %c:%02x%02x%02x%02x%02x%02x", st, a->a.val[5],
                              a->a.val[4], a->a.val[3], a->a.val[2], a->a.val[1], a->a.val[0]);
            }
        }
        return 0;
    }
    if (!strcmp(args, "names")) {
        int w = snprintf(reply, size, "ok btp names");
        for (int i = 0; i < count; i++) {
            if (!memos[i][0]) {
                w += snprintf(reply + w, size - w, " -");
                continue;
            }
            w += snprintf(reply + w, size - w, " ");
            for (const char *p = memos[i]; *p && w + 3 < (int)size; p++) {
                w += snprintf(reply + w, size - w, "%02x", (uint8_t)*p);
            }
        }
        return 0;
    }
    if (!strcmp(args, "addr")) {
        /* このキーボードの Bluetooth の住所（名前の候補を作るのに使う） */
        bt_addr_le_t ids[CONFIG_BT_ID_MAX];
        size_t n = ARRAY_SIZE(ids);
        bt_id_get(ids, &n);
        if (!n) {
            snprintf(reply, size, "err btp addr");
            return 0;
        }
        const uint8_t *v = ids[0].a.val;
        snprintf(reply, size, "ok btp addr %02x%02x%02x%02x%02x%02x", v[5], v[4], v[3], v[2], v[1], v[0]);
        return 0;
    }
    if (!strcmp(args, "clrall")) {
        zmk_ble_clear_all_bonds();
        for (int i = 0; i < count; i++) {
            if (memos[i][0]) {
                memos[i][0] = '\0';
                save_memo(i);
            }
        }
        snprintf(reply, size, "ok btp clrall");
        return 0;
    }

    char verb[8];
    int i = -1, n = 0;
    if (sscanf(args, "%7s %d %n", verb, &i, &n) < 2 || i < 0 || i >= count) {
        snprintf(reply, size, "err btp syntax");
        return 0;
    }
    if (!strcmp(verb, "sel")) {
        int err = zmk_ble_prof_select(i);
        snprintf(reply, size, err ? "err btp sel %d" : "ok btp sel %d", err ? err : i);
        return 0;
    }
    if (!strcmp(verb, "clr")) {
        clear_profile(i);
        snprintf(reply, size, "ok btp clr %d", i);
        return 0;
    }
    if (!strcmp(verb, "name")) {
        const char *hex = args + n;
        char buf[MEMO_MAX + 1] = {0};
        if (strcmp(hex, "-")) {
            size_t len = strlen(hex);
            if (len % 2 || len / 2 > MEMO_MAX) {
                snprintf(reply, size, "err btp name");
                return 0;
            }
            for (size_t k = 0; k < len / 2; k++) {
                int hi = hexval(hex[k * 2]), lo = hexval(hex[k * 2 + 1]);
                if (hi < 0 || lo < 0 || !(hi | lo)) {
                    snprintf(reply, size, "err btp name");
                    return 0;
                }
                buf[k] = (char)(hi << 4 | lo);
            }
        }
        memcpy(memos[i], buf, sizeof(buf));
        save_memo(i);
        snprintf(reply, size, "ok btp name %d", i);
        return 0;
    }
    snprintf(reply, size, "err btp syntax");
    return 0;
}

#else

int nakano_bt_profiles_cmd(const char *args, char *reply, size_t size) {
    snprintf(reply, size, "err btp no bluetooth");
    return 0;
}

#endif
