/*
 * nakano 設定モジュール：設定アプリから変更できるコンボ
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdint.h>

#define NAKANO_COMBO_MAX 20
#define NAKANO_COMBO_MAX_KEYS 4

/* 1つのコンボ（この形のままフラッシュに保存される） */
struct nakano_combo {
    uint8_t used;           /* 1 = 使っている */
    uint8_t key_count;      /* 1〜4（1つのときは、そのキーの動作の置き換えになる） */
    uint8_t keys[NAKANO_COMBO_MAX_KEYS]; /* キーの位置番号（キーマップの並び順で 0 から） */
    uint8_t slow_release;   /* 1 = 全部のキーを離したときに離す（0 = どれか1つを離したとき） */
    uint8_t reserved;
    uint16_t timeout_ms;    /* 同時押しとみなす時間 */
    int16_t prior_idle_ms;  /* 直前にキーを打ってからこの時間内ならコンボにしない（-1 = 使わない） */
    uint32_t layer_mask;    /* 有効なレイヤー（ビットの集まり。0 = すべて） */
    char behavior[20];      /* 動作（behavior）の名前。例: key_press（&kp）, momentary_layer（&mo） */
    uint32_t param1;
    uint32_t param2;
};

const struct nakano_combo *nakano_combo_get(int idx);
int nakano_combo_set(int idx, const struct nakano_combo *c);
int nakano_combo_delete(int idx);
int nakano_combo_reset(void);
