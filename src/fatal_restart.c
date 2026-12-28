/*
 * nakano 設定モジュール：異常終了したとき、止まったままにせず起動し直す（左右とも）
 *
 * Zephyr の既定では、異常（スタックのあふれ、不正なメモリの読み書きなど）が起きると、割り込みを止めて
 * 無限ループに入る（kernel/fatal.c の arch_system_halt）。キーボードは電源を入れ直すまで動かず、
 * その間も CPU が休まず動き続けるので、電池も減っていく。ここでは代わりに再起動する。
 *
 * 起動するたびに異常が起きる場合は、CRASH_LIMIT 回続いたところで再起動をやめて電源を切る
 * （チップの System OFF。電池はほとんど減らない）。電源スイッチの入れ直し、USB の抜き差し、
 * リセットボタンで、また起動を試みる。リセットボタンの 2 回押し（ファームの書き込み）はいつでも使える。
 *
 * 続けて起きた回数は GPREGRET2 に置く。再起動や System OFF では消えず、電源が切れると消える 8 ビットの
 * レジスタで、ZMK もブートローダーも使っていない（ブートローダーへの合図は GPREGRET のほう）。
 *
 * SPDX-License-Identifier: MIT
 */

#include <zephyr/fatal.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/sys/reboot.h>

#include <hal/nrf_power.h>
#ifdef TAKATOMO_RADIO_GUARD
#include "radio_guard.h"
#endif

#define CRASH_LIMIT 5
/* この時間動き続けたら、続けて起きているのではないとみなして数え直す */
#define STABLE_TIME K_SECONDS(30)

#define GPREGRET2 1
#define MARK 0xA0 /* 上位 4 ビット：この用途で書いた値の印 */
#define MARK_MASK 0xF0
#define COUNT_MASK 0x0F

/* Zephyr の弱い定義（__weak）を置き換える。異常を処理する割り込みの中から呼ばれる */
void k_sys_fatal_error_handler(unsigned int reason, const struct arch_esf *esf) {
#ifdef TAKATOMO_RADIO_GUARD
    radio_fault_word = RADIO_FAULT_ENCODE(reason);
#else
    ARG_UNUSED(reason);
#endif
    ARG_UNUSED(esf);

    uint32_t v = nrf_power_gpregret_get(NRF_POWER, GPREGRET2);
    uint32_t count = (v & MARK_MASK) == MARK ? (v & COUNT_MASK) : 0;
    if (count < CRASH_LIMIT) {
        count++;
    }
    nrf_power_gpregret_set(NRF_POWER, GPREGRET2, MARK | count);

    if (count >= CRASH_LIMIT) {
        nrf_power_system_off(NRF_POWER);
    }
    sys_reboot(SYS_REBOOT_WARM);
    CODE_UNREACHABLE;
}

static void clear_count(struct k_work *work) { nrf_power_gpregret_set(NRF_POWER, GPREGRET2, 0); }
static K_WORK_DELAYABLE_DEFINE(clear_count_work, clear_count);

static int fatal_restart_init(void) {
    k_work_schedule(&clear_count_work, STABLE_TIME);
    return 0;
}

SYS_INIT(fatal_restart_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
