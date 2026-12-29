/*
 * nakano,battery-voltage-divider：設定アプリ用の読み出し
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdint.h>

struct nakano_battery_reading {
    int mv;      /* 最後に測った電圧 */
    int avg_mv;  /* 残量の計算に使った平均の電圧 */
    int pct;     /* この半分の残量（%）。PC に知らせる値とは違うことがある */
    int samples; /* 平均に使える測定の数 */
};

/* 最後の測定の値（測る処理はしない）。まだ測っていなければ -ENODATA */
int nakano_battery_get(struct nakano_battery_reading *r);
/* 計算のしかたを変えたあと、測り直さずに残量を計算し直す（PC への通知は ZMK の次の定期の測定で） */
void nakano_battery_recompute(void);
/* 計算のしかたの設定（設定モジュールが上書きする。なければ今までの式） */
int nakano_battery_cfg_mode(void);
int nakano_battery_cfg_min_mv(void);
int nakano_battery_cfg_max_mv(void);
int nakano_battery_cfg_avg(void);
/* ZMK に渡す（PC に知らせる）残量。この半分の残量から決める（設定モジュールが上書きする） */
uint8_t nakano_battery_report_pct(uint8_t own_pct);
