/*
 * nakano 設定モジュール：起動時の電池残量の LED（boot_led.c）
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

/* 今すぐ表示する（style: 1 = 色、2 = 点滅の回数）。LED か電池がない構成では -ENOTSUP */
int nakano_boot_led_show(int style);
