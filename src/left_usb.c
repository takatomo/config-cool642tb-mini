/*
 * nakano 設定モジュール：左右のつながりを直す（左手側）
 *
 * 左手は PC とはつながらない（キー入力は右手に送る）ので、設定アプリからの命令は届かない。
 * そこで、左手を USB で PC につないだときだけ、USB の仮想シリアル（ブラウザの Web Serial で開ける）で
 * 次の命令を受け付ける。USB をつないでいないとき（電池で使っているとき）は何もしない。
 *
 *   nkinfo         → ok left <版数> <記録している右手の数>
 *   nkreset split  → ok split reset。右手の記録（合言葉）をすべて消して、0.5 秒後に再起動する
 *
 * 再起動した左手は、右手を探して新しくつなぎ直せる状態で待つ。右手の記録も消しておく（split_forget.c）。
 * USB のケーブルを物理的につないだときしか使えないので、離れたところから消されることはない。
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include <string.h>

#include <zephyr/device.h>
#include <zephyr/devicetree.h>
#include <zephyr/drivers/uart.h>
#include <zephyr/init.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/reboot.h>
#include <zephyr/usb/usb_device.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>

#include "nakano_cfg.h"

LOG_MODULE_REGISTER(nakano_left, CONFIG_ZMK_LOG_LEVEL);

#define UART_NODE DT_NODELABEL(board_cdc_acm_uart)

#if DT_NODE_HAS_STATUS(UART_NODE, okay)

static const struct device *uart = DEVICE_DT_GET(UART_NODE);
static char line[32], cmd[32];
static size_t len;

static void send(const char *s) {
    for (; *s; s++) {
        uart_poll_out(uart, *s);
    }
}

static void count_bond(const struct bt_bond_info *info, void *data) { (*(int *)data)++; }

static void reboot_cb(struct k_work *work) { sys_reboot(SYS_REBOOT_COLD); }
static K_WORK_DELAYABLE_DEFINE(reboot_work, reboot_cb);

static void cmd_cb(struct k_work *work) {
    char out[48];
    if (!strcmp(cmd, "nkinfo")) {
        int bonds = 0;
        bt_foreach_bond(BT_ID_DEFAULT, count_bond, &bonds);
        snprintf(out, sizeof(out), "ok left %d %d\r\n", NAKANO_CFG_PROTOCOL_VERSION, bonds);
        send(out);
    } else if (!strcmp(cmd, "nkreset split")) {
        bt_unpair(BT_ID_DEFAULT, NULL); /* 記録している相手（右手）の合言葉をすべて消す */
        LOG_WRN("left: bonds cleared by USB command, rebooting");
        send("ok split reset\r\n");
        k_work_schedule(&reboot_work, K_MSEC(500));
    } else if (cmd[0]) {
        send("err left syntax\r\n");
    }
}
static K_WORK_DEFINE(cmd_work, cmd_cb);

static void uart_cb(const struct device *dev, void *user_data) {
    while (uart_irq_update(dev) && uart_irq_is_pending(dev)) {
        if (!uart_irq_rx_ready(dev)) {
            continue;
        }
        uint8_t buf[16];
        int n = uart_fifo_read(dev, buf, sizeof(buf));
        for (int i = 0; i < n; i++) {
            char c = buf[i];
            if (c == '\r' || c == '\n') {
                if (len && !k_work_is_pending(&cmd_work)) {
                    line[len] = 0;
                    strcpy(cmd, line);
                    k_work_submit(&cmd_work);
                }
                len = 0;
            } else if (len < sizeof(line) - 1) {
                line[len++] = c;
            }
        }
    }
}

static int left_usb_init(void) {
    if (!device_is_ready(uart)) {
        return 0;
    }
    int err = usb_enable(NULL);
    if (err && err != -EALREADY) {
        LOG_ERR("usb_enable failed: %d", err);
        return 0;
    }
    uart_irq_callback_set(uart, uart_cb);
    uart_irq_rx_enable(uart);
    return 0;
}

SYS_INIT(left_usb_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);

#endif
