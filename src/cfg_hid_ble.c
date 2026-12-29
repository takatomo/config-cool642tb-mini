/*
 * nakano 設定モジュール：Bluetooth の設定用 HID サービス
 *
 * ZMK のキーボード用 HID サービスとは別に、2つ目の HID サービス（HID over GATT）を公開する。
 * Windows はこれを独立した HID 機器として扱うので、ブラウザの WebHID から、
 * PC と無線でつながったままのキーボードに読み書きできる（はず：試作で確認する点）。
 *
 * 中身は USB 版と同じ：ベンダー定義の用途ページ 0xFF4E、32バイトの入力／出力レポート。
 * 読み書きはペアリング済み（暗号化された）接続からのみ。
 *
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/init.h>
#include <zephyr/logging/log.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/gatt.h>
#include <zephyr/bluetooth/uuid.h>

#include <zmk/ble.h>

#include "cfg_channel.h"
#include "cfg_hid_desc.h"
#include "studio_tunnel.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

/* HID サービスの決まった形（Bluetooth の HID over GATT Profile） */
struct hids_info {
    uint16_t bcd_hid;
    uint8_t country_code;
    uint8_t flags;
} __packed;

struct hids_report_ref {
    uint8_t id;
    uint8_t type;
} __packed;

#define HIDS_REMOTE_WAKE BIT(0)
#define HIDS_NORMALLY_CONNECTABLE BIT(1)
#define HIDS_REPORT_TYPE_INPUT 0x01
#define HIDS_REPORT_TYPE_OUTPUT 0x02

static const struct hids_info info = {
    .bcd_hid = 0x0111,
    .country_code = 0x00,
    .flags = HIDS_NORMALLY_CONNECTABLE,
};

static const struct hids_report_ref input_ref = {.id = 0, .type = HIDS_REPORT_TYPE_INPUT};
static const struct hids_report_ref output_ref = {.id = 0, .type = HIDS_REPORT_TYPE_OUTPUT};

static uint8_t input_value[NAKANO_CFG_REPORT_SIZE];
static uint8_t ctrl_point;

/* 返信の送り先（最後に命令を書き込んできた接続） */
static struct bt_conn *reply_conn;
static struct k_mutex reply_conn_lock;

static void ble_send(const char *text, size_t len);
NAKANO_CFG_CHANNEL_DEFINE(ble_channel, ble_send);

static ssize_t read_info(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                         uint16_t len, uint16_t offset) {
    return bt_gatt_attr_read(conn, attr, buf, len, offset, &info, sizeof(info));
}

static ssize_t read_report_map(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                               uint16_t len, uint16_t offset) {
    return bt_gatt_attr_read(conn, attr, buf, len, offset, nakano_cfg_hid_report_desc,
                             sizeof(nakano_cfg_hid_report_desc));
}

static ssize_t read_report_ref(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                               uint16_t len, uint16_t offset) {
    return bt_gatt_attr_read(conn, attr, buf, len, offset, attr->user_data,
                             sizeof(struct hids_report_ref));
}

static ssize_t read_input_report(struct bt_conn *conn, const struct bt_gatt_attr *attr, void *buf,
                                 uint16_t len, uint16_t offset) {
    return bt_gatt_attr_read(conn, attr, buf, len, offset, input_value, sizeof(input_value));
}

/* PC から出力レポートが届いた（Bluetooth のコールバック内なので、受信バッファに入れるだけ） */
static ssize_t write_output_report(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                   const void *buf, uint16_t len, uint16_t offset,
                                   uint8_t flags) {
    if (offset != 0) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_OFFSET);
    }

    k_mutex_lock(&reply_conn_lock, K_FOREVER);
    if (reply_conn != conn) {
        if (reply_conn) {
            bt_conn_unref(reply_conn);
        }
        reply_conn = bt_conn_ref(conn);
    }
    k_mutex_unlock(&reply_conn_lock);

    const uint8_t *rep = buf;
    if (len >= 1 && (rep[0] & NAKANO_TUNNEL_FLAG)) {
        if (IS_ENABLED(CONFIG_NAKANO_STUDIO_TUNNEL)) {
            nakano_studio_tunnel_rx(NAKANO_TUNNEL_BLE, &rep[1],
                                    MIN((size_t)(rep[0] & ~NAKANO_TUNNEL_FLAG), (size_t)len - 1));
        }
        return len;
    }
    nakano_cfg_channel_rx_report(&ble_channel, buf, len);
    return len;
}

static ssize_t write_ctrl_point(struct bt_conn *conn, const struct bt_gatt_attr *attr,
                                const void *buf, uint16_t len, uint16_t offset, uint8_t flags) {
    if (offset != 0 || len != 1) {
        return BT_GATT_ERR(BT_ATT_ERR_INVALID_ATTRIBUTE_LEN);
    }
    ctrl_point = ((const uint8_t *)buf)[0];
    return len;
}

BT_GATT_SERVICE_DEFINE(
    nakano_hid_svc, BT_GATT_PRIMARY_SERVICE(BT_UUID_HIDS),
    BT_GATT_CHARACTERISTIC(BT_UUID_HIDS_INFO, BT_GATT_CHRC_READ, BT_GATT_PERM_READ, read_info,
                           NULL, NULL),
    BT_GATT_CHARACTERISTIC(BT_UUID_HIDS_REPORT_MAP, BT_GATT_CHRC_READ, BT_GATT_PERM_READ_ENCRYPT,
                           read_report_map, NULL, NULL),
    /* 入力レポート（キーボード → PC、通知で送る） */
    BT_GATT_CHARACTERISTIC(BT_UUID_HIDS_REPORT, BT_GATT_CHRC_READ | BT_GATT_CHRC_NOTIFY,
                           BT_GATT_PERM_READ_ENCRYPT, read_input_report, NULL, NULL),
    BT_GATT_CCC(NULL, BT_GATT_PERM_READ_ENCRYPT | BT_GATT_PERM_WRITE_ENCRYPT),
    BT_GATT_DESCRIPTOR(BT_UUID_HIDS_REPORT_REF, BT_GATT_PERM_READ_ENCRYPT, read_report_ref, NULL,
                       (void *)&input_ref),
    /* 出力レポート（PC → キーボード） */
    BT_GATT_CHARACTERISTIC(BT_UUID_HIDS_REPORT,
                           BT_GATT_CHRC_READ | BT_GATT_CHRC_WRITE |
                               BT_GATT_CHRC_WRITE_WITHOUT_RESP,
                           BT_GATT_PERM_READ_ENCRYPT | BT_GATT_PERM_WRITE_ENCRYPT, NULL,
                           write_output_report, NULL),
    BT_GATT_DESCRIPTOR(BT_UUID_HIDS_REPORT_REF, BT_GATT_PERM_READ_ENCRYPT, read_report_ref, NULL,
                       (void *)&output_ref),
    BT_GATT_CHARACTERISTIC(BT_UUID_HIDS_CTRL_POINT, BT_GATT_CHRC_WRITE_WITHOUT_RESP,
                           BT_GATT_PERM_WRITE, NULL, write_ctrl_point, NULL));

/* 入力レポートの値の属性（サービス内で最初に出てくる HID Report の値） */
static const struct bt_gatt_attr *input_attr;

/* 32 バイトのレポートを1つ、最後に書き込んできた接続に通知で送る
 * （テキストの返事と Studio の通信の両方が使う。別々のスレッドから呼ばれるので、送る中身は呼び出し側の領域） */
int nakano_cfg_hid_ble_write(const uint8_t *report) {
    k_mutex_lock(&reply_conn_lock, K_FOREVER);
    struct bt_conn *conn = reply_conn ? bt_conn_ref(reply_conn) : NULL;
    k_mutex_unlock(&reply_conn_lock);

    if (!conn) {
        return -ENOTCONN;
    }

    int err;
    /* 送信の空きがないとき（-ENOMEM）は少し待って送り直す */
    for (int tries = 0; tries < 50; tries++) {
        err = bt_gatt_notify(conn, input_attr, report, NAKANO_CFG_REPORT_SIZE);
        if (err != -ENOMEM) {
            break;
        }
        k_sleep(K_MSEC(10));
    }
    if (err) {
        LOG_WRN("config HID notify failed: %d", err);
    }
    bt_conn_unref(conn);
    return err;
}

static void ble_send(const char *text, size_t len) {
    while (len > 0) {
        uint8_t report[NAKANO_CFG_REPORT_SIZE] = {0};
        size_t n = MIN(len, NAKANO_CFG_REPORT_SIZE - 1);
        report[0] = n;
        memcpy(&report[1], text, n);
        if (nakano_cfg_hid_ble_write(report)) {
            break;
        }
        text += n;
        len -= n;
    }
}

static void on_disconnected(struct bt_conn *conn, uint8_t reason) {
    k_mutex_lock(&reply_conn_lock, K_FOREVER);
    if (reply_conn == conn) {
        bt_conn_unref(reply_conn);
        reply_conn = NULL;
    }
    k_mutex_unlock(&reply_conn_lock);
}

BT_CONN_CB_DEFINE(nakano_cfg_hid_conn_cb) = {
    .disconnected = on_disconnected,
};

int nakano_cfg_hid_ble_profile(void) {
    int idx = -1;
    k_mutex_lock(&reply_conn_lock, K_FOREVER);
    if (reply_conn) {
        idx = zmk_ble_profile_index(bt_conn_get_dst(reply_conn));
        if (idx < 0) {
            idx = -1;
        }
    }
    k_mutex_unlock(&reply_conn_lock);
    return idx;
}

static int cfg_hid_ble_init(void) {
    k_mutex_init(&reply_conn_lock);
    nakano_cfg_channel_init(&ble_channel);
    ble_channel.via_ble = true;
    input_attr = bt_gatt_find_by_uuid(nakano_hid_svc.attrs, nakano_hid_svc.attr_count,
                                      BT_UUID_HIDS_REPORT);
    return input_attr ? 0 : -EINVAL;
}

SYS_INIT(cfg_hid_ble_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
