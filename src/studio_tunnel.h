/*
 * nakano 設定モジュール：ZMK Studio の通信を設定用 HID に通す（studio_tunnel.c）
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stddef.h>
#include <stdint.h>

/* レポートの [0] の最上位ビットが 1 なら Studio のバイト列（下位 5 ビットが長さ） */
#define NAKANO_TUNNEL_FLAG 0x80

enum nakano_tunnel_src {
    NAKANO_TUNNEL_USB = 1,
    NAKANO_TUNNEL_BLE = 2,
};

/* 設定用 HID で Studio のバイト列を受け取った。どの文脈から呼んでもよい（待たない） */
void nakano_studio_tunnel_rx(enum nakano_tunnel_src src, const uint8_t *data, size_t len);

/* 設定用 HID に 32 バイトのレポートを1つ送る（待つことがある）。0 = 送れた */
int nakano_cfg_hid_usb_write(const uint8_t *report);
int nakano_cfg_hid_ble_write(const uint8_t *report);

/* 診断用：受け取り・返事・送り先・送信の数（設定アプリの tunnel 命令） */
int nakano_studio_tunnel_diag(char *reply, size_t size);
