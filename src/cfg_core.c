/*
 * nakano 設定モジュール：コア（設定値の保持・保存・適用）
 *
 * 試作1で扱う設定：右手(メイン側)から PC への送信出力（dBm）
 *  - PCとの接続（このキーボードが周辺機器＝ペリフェラル側の接続）と、接続待ちの広告に適用する
 *  - 左手との接続（このキーボードが中心＝セントラル側の接続）には適用しない
 *  - 値はフラッシュに保存し、再起動後や再接続のたびに適用し直す
 *    （コントローラは新しい接続ごとに出力を既定値へ戻すため）
 *
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/byteorder.h>
#include <zephyr/bluetooth/bluetooth.h>
#include <zephyr/bluetooth/conn.h>
#include <zephyr/bluetooth/hci.h>
#include <zephyr/bluetooth/hci_vs.h>

#include "nakano_cfg.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

static int8_t requested_dbm = NAKANO_TX_POWER_UNSET;
static int8_t applied_conn_dbm = NAKANO_TX_POWER_UNSET;
static int8_t applied_adv_dbm = NAKANO_TX_POWER_UNSET;

/* ------------------------------------------------------------------------- */
/* コントローラへの命令（HCI ベンダー独自コマンド）                          */
/* ------------------------------------------------------------------------- */

static int hci_set_tx_power(uint8_t handle_type, uint16_t handle, int8_t dbm, int8_t *selected) {
    struct bt_hci_cp_vs_write_tx_power_level *cp;
    struct bt_hci_rp_vs_write_tx_power_level *rp;
    struct net_buf *buf, *rsp = NULL;

    buf = bt_hci_cmd_create(BT_HCI_OP_VS_WRITE_TX_POWER_LEVEL, sizeof(*cp));
    if (!buf) {
        return -ENOBUFS;
    }

    cp = net_buf_add(buf, sizeof(*cp));
    cp->handle = sys_cpu_to_le16(handle);
    cp->handle_type = handle_type;
    cp->tx_power_level = dbm;

    int err = bt_hci_cmd_send_sync(BT_HCI_OP_VS_WRITE_TX_POWER_LEVEL, buf, &rsp);
    if (err) {
        return err;
    }

    rp = (void *)rsp->data;
    if (rp->status) {
        err = -EIO;
    } else if (selected) {
        *selected = rp->selected_tx_power;
    }
    net_buf_unref(rsp);
    return err;
}

/* いまコントローラが実際に使っている強さを読む（覚えておいた値ではなく、その場で確かめる） */
static int hci_get_tx_power(uint8_t handle_type, uint16_t handle, int8_t *dbm) {
    struct bt_hci_cp_vs_read_tx_power_level *cp;
    struct bt_hci_rp_vs_read_tx_power_level *rp;
    struct net_buf *buf, *rsp = NULL;

    buf = bt_hci_cmd_create(BT_HCI_OP_VS_READ_TX_POWER_LEVEL, sizeof(*cp));
    if (!buf) {
        return -ENOBUFS;
    }
    cp = net_buf_add(buf, sizeof(*cp));
    cp->handle = sys_cpu_to_le16(handle);
    cp->handle_type = handle_type;

    int err = bt_hci_cmd_send_sync(BT_HCI_OP_VS_READ_TX_POWER_LEVEL, buf, &rsp);
    if (err) {
        return err;
    }
    rp = (void *)rsp->data;
    if (rp->status) {
        err = -EIO;
    } else {
        *dbm = rp->tx_power_level;
    }
    net_buf_unref(rsp);
    return err;
}

/* PC との接続（このキーボードがペリフェラル側）のうち最初の 1 つの、実際の強さ。なければ未設定の値 */
static void read_conn(struct bt_conn *conn, void *user_data) {
    int8_t *out = user_data;
    struct bt_conn_info info;
    uint16_t handle;
    int8_t dbm;
    if (*out != NAKANO_TX_POWER_UNSET || bt_conn_get_info(conn, &info) ||
        info.state != BT_CONN_STATE_CONNECTED || info.role != BT_CONN_ROLE_PERIPHERAL ||
        bt_hci_get_conn_handle(conn, &handle)) {
        return;
    }
    if (!hci_get_tx_power(BT_HCI_VS_LL_HANDLE_TYPE_CONN, handle, &dbm)) {
        *out = dbm;
    }
}

static void apply_to_conn(struct bt_conn *conn, void *user_data) {
    int8_t dbm = *(int8_t *)user_data;
    struct bt_conn_info info;
    uint16_t handle;

    if (bt_conn_get_info(conn, &info) || info.state != BT_CONN_STATE_CONNECTED) {
        return;
    }
    /* PC との接続だけ（このキーボードがペリフェラル側）。左手との接続は対象外 */
    if (info.role != BT_CONN_ROLE_PERIPHERAL) {
        return;
    }
    if (bt_hci_get_conn_handle(conn, &handle)) {
        return;
    }

    int8_t selected;
    int err = hci_set_tx_power(BT_HCI_VS_LL_HANDLE_TYPE_CONN, handle, dbm, &selected);
    if (err) {
        LOG_WRN("set conn tx power failed: %d", err);
        return;
    }
    applied_conn_dbm = selected;
    LOG_INF("conn %u tx power: requested %d dBm, selected %d dBm", handle, dbm, selected);
}

static void apply_work_handler(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(apply_work, apply_work_handler);

static void apply_all(void) {
    /* 未設定なら、ファームの既定値（CONFIG_BT_CTLR_TX_PWR_DBM）を明示的に入れ直す */
    int8_t dbm =
        (requested_dbm == NAKANO_TX_POWER_UNSET) ? CONFIG_BT_CTLR_TX_PWR_DBM : requested_dbm;

    int8_t selected;
    int err = hci_set_tx_power(BT_HCI_VS_LL_HANDLE_TYPE_ADV, 0, dbm, &selected);
    if (err) {
        LOG_WRN("set adv tx power failed: %d", err);
    } else {
        applied_adv_dbm = selected;
    }

    bt_conn_foreach(BT_CONN_TYPE_LE, apply_to_conn, &dbm);
}

static void apply_work_handler(struct k_work *work) { apply_all(); }

static void schedule_apply(void) { k_work_reschedule(&apply_work, K_MSEC(50)); }

void nakano_cfg_apply_now(void) {
    k_work_cancel_delayable(&apply_work);
    apply_all();
}

/* 新しい接続ができたら適用し直す（コントローラが接続ごとに既定値へ戻すため） */
static void on_connected(struct bt_conn *conn, uint8_t err) {
    if (!err) {
        schedule_apply();
    }
}

BT_CONN_CB_DEFINE(nakano_cfg_conn_cb) = {
    .connected = on_connected,
};

/* ------------------------------------------------------------------------- */
/* 外向けの関数                                                              */
/* ------------------------------------------------------------------------- */

void nakano_cfg_get_txpwr(struct nakano_txpwr_state *out) {
    out->requested = requested_dbm;
    /* 覚えておいた値は、接続が切れたり適用に失敗したりすると古くなるので、その場で読み直す。
     * PC と Bluetooth でつながっていなければ未設定の値（127）を返す */
    int8_t conn = NAKANO_TX_POWER_UNSET;
    bt_conn_foreach(BT_CONN_TYPE_LE, read_conn, &conn);
    out->applied_conn = conn;
    int8_t adv;
    out->applied_adv = hci_get_tx_power(BT_HCI_VS_LL_HANDLE_TYPE_ADV, 0, &adv) ? applied_adv_dbm : adv;
}

int nakano_cfg_set_txpwr(int8_t dbm) {
    if (dbm != NAKANO_TX_POWER_UNSET &&
        (dbm < NAKANO_TX_POWER_MIN_DBM || dbm > NAKANO_TX_POWER_MAX_DBM)) {
        return -EINVAL;
    }

    /* 同じ値なら保存しない（フラッシュの消耗を避ける） */
    if (dbm != requested_dbm) {
        requested_dbm = dbm;
        int err = settings_save_one("nakano/txpwr", &requested_dbm, sizeof(requested_dbm));
        if (err) {
            LOG_WRN("failed to save tx power: %d", err);
        }
    }
    schedule_apply();
    return 0;
}

/* ------------------------------------------------------------------------- */
/* 保存（Zephyr の settings。フラッシュに書かれ、再起動後に読み戻される）    */
/* ------------------------------------------------------------------------- */

static int cfg_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    if (!strcmp(name, "txpwr")) {
        int8_t v;
        if (len != sizeof(v) || read_cb(cb_arg, &v, sizeof(v)) != sizeof(v)) {
            return -EINVAL;
        }
        requested_dbm = v;
        return 0;
    }
    return -ENOENT;
}

static int cfg_settings_commit(void) {
    schedule_apply();
    return 0;
}

SETTINGS_STATIC_HANDLER_DEFINE(nakano_cfg, "nakano", NULL, cfg_settings_set, cfg_settings_commit,
                               NULL);
