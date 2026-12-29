/*
 * nakano 設定モジュール：キーの置き換え（key_override.c）
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

struct zmk_keycode_state_changed;

/* jis.c のリスナーの最初で呼ぶ。決めた組み合わせなら ev を書き換える */
void nakano_ko_apply(struct zmk_keycode_state_changed *ev);
/* 置き換えのためにいま隠している修飾キー（JIS の変換で、押していない扱いにする） */
uint8_t nakano_ko_masked_mods(void);
int nakano_ko_cmd(const char *args, char *reply, size_t size);
