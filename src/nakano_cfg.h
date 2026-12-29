/*
 * nakano 設定モジュール：設定の中身（コア）と、それを読み書きする経路（USB / Bluetooth）の間の取り決め
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdint.h>

/* 設定アプリとの取り決めの版数。中身を変えたら上げる。
 * 8 以下のファームは、コンボを保存すると次の起動で止まる（9 で直した）ので、設定アプリは 8 以下にはコンボを書き込まない */
#define NAKANO_CFG_PROTOCOL_VERSION 18

/* 「送信出力を指定しない（ファームの既定値のまま）」／「まだ適用されていない」を表す値 */
#define NAKANO_TX_POWER_UNSET 0x7F
#define NAKANO_TX_POWER_MIN_DBM (-40)
#define NAKANO_TX_POWER_MAX_DBM (8)

struct nakano_txpwr_state {
    int8_t requested;    /* 要求値（保存されている値）。UNSET なら既定値 */
    int8_t applied_conn; /* PC との接続で実際に選ばれた値 */
    int8_t applied_adv;  /* 接続待ち（広告）で実際に選ばれた値 */
};

void nakano_cfg_get_txpwr(struct nakano_txpwr_state *out);

/*
 * 要求値を変えて保存し、適用を予約する。
 * 範囲外なら -EINVAL。どのスレッドから呼んでもよい（Bluetooth のコールバック内も可）。
 */
int nakano_cfg_set_txpwr(int8_t dbm);

/*
 * 予約されている適用を今すぐ行う。Bluetooth のコールバック内からは呼ばないこと
 * （コントローラへの同期命令が固まる可能性があるため）。ワークキューやスレッドから呼ぶ。
 */
void nakano_cfg_apply_now(void);
