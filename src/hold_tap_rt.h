/*
 * nakano 設定モジュール：実行中に変えられる hold-tap（hold_tap_rt.c）
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdint.h>

#define NAKANO_HT_TERM_MIN 10
#define NAKANO_HT_TERM_MAX 2000

/* 値はキーマップ（devicetree）の同じ名前の設定と同じ意味。-1 は「使わない」 */
struct nakano_ht_params {
    int32_t tapping_term_ms;       /* 長押しとみなすまでの時間 */
    int32_t quick_tap_ms;          /* 同じキーをこの時間内に押し直したら必ずタップ */
    int32_t require_prior_idle_ms; /* 直前の入力からこの時間内に押したら必ずタップ */
    int32_t flavor;                /* 判定の方式 0:hold-preferred 1:balanced 2:tap-preferred 3:tap-unless-interrupted */
};

/* nakano,behavior-hold-tap の数（キーマップで使っているものだけ） */
int nakano_ht_count(void);
int nakano_ht_get(int i, struct nakano_ht_params *now, struct nakano_ht_params *def,
                  const char **name, const char **display);
/* 変えて保存する。範囲外なら -EINVAL */
int nakano_ht_set(int i, const struct nakano_ht_params *p);
/* すべてキーマップの既定値に戻す */
void nakano_ht_reset_all(void);
/* キーごとの長押しの時間（htk 命令）。position にキーごとの設定がなければ def を返す */
int32_t nakano_htk_term(int32_t position, int32_t def);
int nakano_htk_cmd(const char *args, char *reply, size_t size);
