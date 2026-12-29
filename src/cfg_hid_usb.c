/*
 * nakano 設定モジュール：USB の設定用 HID インターフェース（HID_1）
 *
 * ZMK のキーボード（HID_0）とは別の HID インターフェースを1つ追加する。
 * ブラウザの WebHID から、ベンダー定義の用途ページ 0xFF4E で見つけて読み書きする。
 * 必要な設定: CONFIG_USB_HID_DEVICE_COUNT=2（右手の .conf に書く）
 *
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>
#include <zephyr/usb/usb_device.h>
#include <zephyr/usb/class/usb_hid.h>

#include <zmk/usb.h>

#include "cfg_channel.h"
#include "cfg_hid_desc.h"
#include "studio_tunnel.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

BUILD_ASSERT(CONFIG_USB_HID_DEVICE_COUNT >= 2,
             "設定用HIDにはCONFIG_USB_HID_DEVICE_COUNT=2以上が必要です");
BUILD_ASSERT(CONFIG_HID_INTERRUPT_EP_MPS >= NAKANO_CFG_REPORT_SIZE,
             "設定用HIDのレポートが1回の送信に収まるよう、CONFIG_HID_INTERRUPT_EP_MPS=32以上にしてください");

/* SET_REPORT の wValue 上位バイト = レポートの種類（HID仕様: 1=入力, 2=出力, 3=機能） */
#define CFG_HID_REPORT_TYPE_OUTPUT 0x02

static const struct device *hid_dev;
static K_SEM_DEFINE(in_sem, 1, 1);

/*
 * 送信中のレポートを置いておく場所。
 * nRF の USB ドライバーは、渡したバッファをコピーせず、PC が受け取りに来たときに直接読み出す
 * （drivers/usb/device/usb_dc_nrfx.c の usb_dc_ep_write）。呼び出し側の一時的なバッファを渡すと、
 * 送り終わる前に次の内容で上書きされて、PC には途中から 0 や別の中身が届いてしまう。
 * 送信は in_sem で1つずつなので、送り終わる（in_ready_cb）までここは書き換えない。
 */
static uint8_t tx_buf[NAKANO_CFG_REPORT_SIZE];

static void usb_send(const char *text, size_t len);
NAKANO_CFG_CHANNEL_DEFINE(usb_channel, usb_send);

/* 32 バイトのレポートを1つ送る（テキストの返事と Studio の通信の両方が使う） */
int nakano_cfg_hid_usb_write(const uint8_t *report) {
    switch (zmk_usb_get_status()) {
    case USB_DC_CONFIGURED:
    case USB_DC_SOF:
    case USB_DC_RESUME:
        break;
    default:
        return -ENOTCONN; /* USB がつながっていない */
    }

    if (k_sem_take(&in_sem, K_MSEC(100)) != 0) {
        LOG_WRN("config HID IN busy, report dropped");
        return -EBUSY;
    }
    memcpy(tx_buf, report, NAKANO_CFG_REPORT_SIZE);
    int err = hid_int_ep_write(hid_dev, tx_buf, NAKANO_CFG_REPORT_SIZE, NULL);
    if (err) {
        k_sem_give(&in_sem);
        LOG_WRN("config HID write failed: %d", err);
    }
    return err;
}

static void usb_send(const char *text, size_t len) {
    while (len > 0) {
        uint8_t report[NAKANO_CFG_REPORT_SIZE] = {0};
        size_t n = MIN(len, NAKANO_CFG_REPORT_SIZE - 1);
        report[0] = n;
        memcpy(&report[1], text, n);
        if (nakano_cfg_hid_usb_write(report)) {
            return;
        }
        text += n;
        len -= n;
    }
}

static void in_ready_cb(const struct device *dev) { k_sem_give(&in_sem); }

/* PC から出力レポートが届いた（コントロール転送の SET_REPORT） */
static int set_report_cb(const struct device *dev, struct usb_setup_packet *setup, int32_t *len,
                         uint8_t **data) {
    uint8_t type = setup->wValue >> 8;
    if (type != CFG_HID_REPORT_TYPE_OUTPUT) {
        return -ENOTSUP;
    }
    if (*len >= 1 && ((*data)[0] & NAKANO_TUNNEL_FLAG)) {
        if (IS_ENABLED(CONFIG_NAKANO_STUDIO_TUNNEL)) {
            nakano_studio_tunnel_rx(NAKANO_TUNNEL_USB, &(*data)[1],
                                    MIN((size_t)((*data)[0] & ~NAKANO_TUNNEL_FLAG),
                                        (size_t)*len - 1));
        }
        return 0;
    }
    nakano_cfg_channel_rx_report(&usb_channel, *data, *len);
    return 0;
}

/* PC から入力レポートを直接要求された（GET_REPORT）。空のレポートを返す */
static uint8_t empty_report[NAKANO_CFG_REPORT_SIZE];

static int get_report_cb(const struct device *dev, struct usb_setup_packet *setup, int32_t *len,
                         uint8_t **data) {
    *data = empty_report;
    *len = sizeof(empty_report);
    return 0;
}

static const struct hid_ops ops = {
    .int_in_ready = in_ready_cb,
    .get_report = get_report_cb,
    .set_report = set_report_cb,
};

static int cfg_hid_usb_init(void) {
    hid_dev = device_get_binding("HID_1");
    if (hid_dev == NULL) {
        LOG_ERR("Unable to locate HID_1 for config interface");
        return -EINVAL;
    }
    nakano_cfg_channel_init(&usb_channel);
    usb_hid_register_device(hid_dev, nakano_cfg_hid_report_desc,
                            sizeof(nakano_cfg_hid_report_desc), &ops);
    usb_hid_init(hid_dev);
    return 0;
}

/* ZMK が USB を有効にする（CONFIG_ZMK_USB_INIT_PRIORITY）より前に登録する */
SYS_INIT(cfg_hid_usb_init, APPLICATION, CONFIG_ZMK_USB_HID_INIT_PRIORITY);
