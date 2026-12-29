/*
 * nakano 設定モジュール：エンコーダーのレイヤーごとの動作（enc_behavior.c）
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

struct zmk_behavior_binding;

/* 今有効なレイヤーで、回したときに使う動作（dir 0 = 上に回す（時計回り）、1 = 下に回す（反時計回り））。なければ false */
bool nakano_encb_resolve(int dir, struct zmk_behavior_binding *out);

/* 設定アプリの命令（"encb " の後ろ）:
 *   get <レイヤーID>   → ok encb <ID> <u=設定アプリ|d=既定|n=なし> <時計回りの behavior 番号> <p1> <p2> <反時計回り…>
 *   set <レイヤーID> <時計回り番号> <p1> <p2> <反時計回り番号> <p1> <p2>（番号は ZMK Studio と同じ）
 *   clear <レイヤーID> → 既定に戻す */
int nakano_encb_cmd(char *args, char *reply, size_t size);
