/*
 * nakano 設定モジュール：ボールの動きの使い道・オートマウスの戻り方・Mac/Windows の切り替え
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct zmk_keycode_state_changed;

/* ball_rt.c：センサーの動きを PC に送る前に見る。true = 使ったので送らない */
bool nakano_ball_motion(int16_t *x, int16_t *y, bool pointer);
int nakano_bm_cmd(char *args, char *reply, size_t size);

/* gesture_rt.c：ジェスチャーのキーを押している間の動き。true = 使った */
bool nakano_gs_motion(int16_t x, int16_t y);
int nakano_gs_cmd(char *args, char *reply, size_t size);

/* am_exit.c：オートマウスレイヤー */
bool nakano_am_active(void);
void nakano_am_exit(void);
void nakano_am_test_moved(void); /* 試験用（ドライバのない PC 上の試験で、オートマウスに入ったことにする） */

/* os_mode.c：Mac / Windows */
uint32_t nakano_os_ime_key(bool on);
void nakano_os_apply(struct zmk_keycode_state_changed *ev);

/* tb_settings.c */
bool nakano_tb_precision_active(void);
