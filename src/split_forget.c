/*
 * nakano 設定モジュール：左右のつながりを直す（右手側）
 *
 * 右手は、つないだ左手の住所（Bluetooth のアドレス）を "ble/peripheral_addresses/<番号>" に、
 * 合言葉（ペアリングの鍵）を Bluetooth の部品の記録に保存している（ZMK 本体の ble.c / split/bluetooth/central.c）。
 * 片方だけ記録が消えたり古くなったりすると、左右がつながらなくなる。
 *
 * 設定アプリの命令（版数 13 から）：
 *   split          → ok split <記録している左手の数>
 *   split forget   → ok split forget <消した数>。そのあと 0.5 秒で再起動する
 *                    （ZMK 本体は左手の住所を起動時に読み込んで覚えているので、消したあとは再起動が必要）
 * 再起動すると右手は、近くで待っている左手を探して、新しくつなぎ直す。
 * 左手の記録は、左手を USB でつないで消す（left_usb.c）。
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>
#include <zephyr/sys/reboot.h>

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

/* 0.5 秒後に再起動する（設定アプリへの返事を送り終えてから） */
static void reboot_cb(struct k_work *work) { sys_reboot(SYS_REBOOT_COLD); }
static K_WORK_DELAYABLE_DEFINE(reboot_work, reboot_cb);
void nakano_reboot_soon(void) { k_work_schedule(&reboot_work, K_MSEC(500)); }

#if IS_ENABLED(CONFIG_ZMK_SPLIT_BLE) && IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL) && IS_ENABLED(CONFIG_SETTINGS)

#include <zephyr/bluetooth/addr.h>
#include <zephyr/bluetooth/conn.h>

#define MAX_PERIPHERALS 8

static struct {
    int n;
    int idx[MAX_PERIPHERALS];
    bt_addr_le_t addr[MAX_PERIPHERALS];
} found;

static int each_addr(const char *key, size_t len, settings_read_cb read_cb, void *cb_arg, void *param) {
    if (found.n >= MAX_PERIPHERALS || key == NULL || len != sizeof(bt_addr_le_t)) {
        return 0;
    }
    if (read_cb(cb_arg, &found.addr[found.n], sizeof(bt_addr_le_t)) == sizeof(bt_addr_le_t)) {
        found.idx[found.n] = atoi(key);
        found.n++;
    }
    return 0;
}

static void load(void) {
    found.n = 0;
    settings_load_subtree_direct("ble/peripheral_addresses", each_addr, NULL);
}

/* 左手の住所と合言葉を消す。消した数を返す（再起動はしない） */
int nakano_split_forget_all(void) {
    load();
    int n = 0;
    for (int i = 0; i < found.n; i++) {
        char key[40];
        bt_unpair(BT_ID_DEFAULT, &found.addr[i]);
        snprintf(key, sizeof(key), "ble/peripheral_addresses/%d", found.idx[i]);
        if (!settings_delete(key)) {
            n++;
        }
    }
    return n;
}

int nakano_split_cmd(const char *args, char *reply, size_t size) {
    while (*args == ' ') {
        args++;
    }
    load();
    if (!*args) {
        snprintf(reply, size, "ok split %d", found.n);
        return 0;
    }
    if (!strcmp(args, "forget")) {
        int n = nakano_split_forget_all();
        LOG_WRN("split: forgot %d peripheral(s), rebooting", n);
        snprintf(reply, size, "ok split forget %d", n);
        nakano_reboot_soon(); /* 返事を送ってから再起動する */
        return 0;
    }
    snprintf(reply, size, "err split syntax");
    return 0;
}

#else

int nakano_split_forget_all(void) { return 0; }

int nakano_split_cmd(const char *args, char *reply, size_t size) {
    snprintf(reply, size, "err split none");
    return 0;
}

#endif
