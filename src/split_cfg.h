/*
 * nakano 設定モジュール：左右で共通の設定（split_cfg.c）
 *
 * 電池の計算のしかたと起動時の LED の設定は、右手の設定アプリで決め、左手にも送って同じにする。
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

enum nakano_pcfg {
    NPC_BAT_MODE, /* 電池の計算のしかた */
    NPC_BAT_MIN,  /* 直線のときの空の電圧 */
    NPC_BAT_MAX,  /* 直線のときの満タンの電圧 */
    NPC_BAT_AVG,  /* 平均する回数 */
    NPC_LED,      /* 起動時の LED */
    NPC_COUNT
};

/* 右手：設定アプリの設定から。左手：右手から送られて保存された値（なければ既定値） */
int nakano_pcfg_get(enum nakano_pcfg k);

/* 右手：左手の残量（%）。まだ受け取っていなければ -1 */
int nakano_pcfg_peripheral_pct(void);

#include <stdbool.h>
#include <stdint.h>
/* 右手：左手とつながっているか */
bool nakano_pcfg_left_linked(void);
/* 右手：左手の nkcfg を 1 回動かす */
void nakano_split_cfg_send(uint32_t p1, uint32_t p2);

/* 右手：左手に設定を送る（つながっていなければ何もしない） */
void nakano_pcfg_sync(void);
