/*
 * nakano 設定モジュール：マクロ（src/macro_rt.c）
 *
 * 設定アプリの命令（mac …）：
 *   mac info                       → ok mac info <マクロの数> <手順の上限> <名前の上限バイト> <待つの上限ms>
 *   mac kinds [開始]               → ok mac kinds <behavior の名前> …（手順で動かせるもの。0 番から順。
 *                                    入りきらなければ最後に +<続きの番号>。版数 8 から）
 *   mac get <番号>                 → ok mac <番号> <押している時間ms> <間隔ms> <手順の数> <名前（16進 / ->）
 *   mac steps <番号> [開始位置]    → ok mac steps <番号> <開始位置> <種類:16進の値> …（続きがあれば最後に +<位置>）
 *   mac begin                      … 書き込み用の手順を空にする
 *   mac put <開始位置> <種類:値> … … 書き込み用の手順に入れる
 *   mac commit <番号> <押している時間> <間隔> <手順の数> <名前> … 書き込み用の手順で確定して保存
 *   mac clear <番号>               … 空にする
 *   mac run <番号>                 … いま流す（アプリの「試す」）
 * 種類（10 進）＝ 動かし方 ＋ 16 × 動かすもの（mac kinds の番号。0 = キー）
 *   動かし方：1 = タップ、2 = 押したまま、3 = 離す、4 = 待つ（値はミリ秒。動かすものは 0）
 *   例：1:70004 = A をタップ、17:1 = マウスの左クリック（mac kinds の 1 番が mouse_key_press のとき）
 *   値の詰め方は macro_rt.c の先頭の説明を参照
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stddef.h>

int nakano_macro_cmd(char *args, char *reply, size_t size);
