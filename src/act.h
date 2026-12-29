/*
 * nakano 設定モジュール：「動作」（何を動かすか＋値）の共通の扱い
 *
 * タップダンス（tap_dance_rt.c）と同じ形。種類は nktd ノードの behaviors の並び（0 = キー）。
 * ジェスチャー（gesture_rt.c）もこれを使う。
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <zmk/behavior.h>

/* kind: 0 = なし、1 から = 種類の番号 + 1。動かせるなら b に入れて true */
bool nakano_act_binding(uint8_t kind, uint32_t val, struct zmk_behavior_binding *b);
/* 「種類:16進の値」または「-」を読む。成功で 0 */
int nakano_act_parse(const char *t, uint8_t *kind, uint32_t *val);
/* 先頭に空白を 1 つ付けて書く（「 種類:値」または「 -」） */
int nakano_act_format(char *buf, size_t size, uint8_t kind, uint32_t val);
