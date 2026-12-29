/*
 * nakano 設定モジュール：設定用 HID インターフェースの「レポート記述子」
 * （このインターフェースがどんな形のデータをやり取りするかを PC に伝える表）
 *
 * ベンダー定義の用途ページ（0xFF4E）を使う。キーボードやマウスとしては扱われないため、
 * ブラウザの WebHID から読み書きできる（キーボード・マウスの用途はブラウザが保護していて触れない）。
 *
 * 入力レポート（キーボード → PC）32バイト、出力レポート（PC → キーボード）32バイト。レポートIDなし。
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdint.h>

#define NAKANO_CFG_HID_USAGE_PAGE 0xFF4E
#define NAKANO_CFG_HID_USAGE 0x01

static const uint8_t nakano_cfg_hid_report_desc[] = {
    0x06, 0x4E, 0xFF,       /* Usage Page (Vendor Defined 0xFF4E) */
    0x09, 0x01,             /* Usage (0x01) */
    0xA1, 0x01,             /* Collection (Application) */
    0x09, 0x02,             /*   Usage (0x02) */
    0x15, 0x00,             /*   Logical Minimum (0) */
    0x26, 0xFF, 0x00,       /*   Logical Maximum (255) */
    0x75, 0x08,             /*   Report Size (8) */
    0x95, 0x20,             /*   Report Count (32) */
    0x81, 0x02,             /*   Input (Data, Var, Abs) */
    0x09, 0x03,             /*   Usage (0x03) */
    0x15, 0x00,             /*   Logical Minimum (0) */
    0x26, 0xFF, 0x00,       /*   Logical Maximum (255) */
    0x75, 0x08,             /*   Report Size (8) */
    0x95, 0x20,             /*   Report Count (32) */
    0x91, 0x02,             /*   Output (Data, Var, Abs) */
    0xC0,                   /* End Collection */
};
