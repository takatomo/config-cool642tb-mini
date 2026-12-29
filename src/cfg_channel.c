/*
 * nakano 設定モジュール：命令の解釈と、経路ごとの受信バッファの扱い
 *
 * SPDX-License-Identifier: MIT
 */

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "nakano_cfg.h"
#include "cfg_channel.h"
#ifdef TAKATOMO_RADIO_GUARD
#include "radio_guard.h"
#endif
#include "ball_rt.h"

int nakano_split_cmd(const char *args, char *reply, size_t size); /* split_forget.c */
#include "cfg_settings.h"
#include "combo_rt.h"
#include "hold_tap_rt.h"
#include "boot_led.h"
#include "split_cfg.h"
#include "batlog.h"
#include "enc_behavior.h"
#include "macro_rt.h"
#include "studio_tunnel.h"
#include "key_override.h"
#include <zmk/keymap.h>
#include <zmk/behavior.h>
#if DT_HAS_COMPAT_STATUS_OKAY(nakano_battery_voltage_divider)
#include "../drivers/battery/nakano_battery.h"
#endif
#if IS_ENABLED(CONFIG_ZMK_BLE)
#include <zephyr/bluetooth/bluetooth.h>
#include <zmk/ble.h>
#endif

static void handle_ht_cmd(char *args, char *reply, size_t size);

/* Bluetooth の名前の長さ（バイト）。ZMK の BT_DEVICE_NAME_MAX の説明：広告のデータに収まるのは 16 文字まで */
#define NAKANO_NAME_MAX 16

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

static void format_txpwr(char *reply, size_t size) {
    struct nakano_txpwr_state s;
    nakano_cfg_get_txpwr(&s);
    snprintf(reply, size, "ok txpwr %d %d %d", s.requested, s.applied_conn, s.applied_adv);
}

/* ---- 数値の設定：get <キー> / set <キー> <値> / range <キー> / list / defaults ---- */
static void handle_setting_cmd(char *cmd, char *reply, size_t size) {
    if (!strcmp(cmd, "list") || !strncmp(cmd, "list ", 5)) {
        /* 返事は1行 200 文字までなので、入りきらないときは最後に「+<続きの番号>」を付けて区切る。
         * 続きは「list <番号>」で読む（版数 6 から） */
        int start = cmd[4] == ' ' ? atoi(cmd + 5) : 0;
        int n = snprintf(reply, size, "ok list");
        for (int i = start; nakano_setting_key(i); i++) {
            const char *k = nakano_setting_key(i);
            if (n + 1 + (int)strlen(k) + 6 >= (int)size) {
                snprintf(reply + n, size - n, " +%d", i);
                return;
            }
            n += snprintf(reply + n, size - n, " %s", k);
        }
        return;
    }
    if (!strcmp(cmd, "defaults")) {
        nakano_settings_reset_all();
        snprintf(reply, size, "ok defaults");
        return;
    }

    char *saveptr;
    char *verb = strtok_r(cmd, " ", &saveptr);
    char *key = strtok_r(NULL, " ", &saveptr);
    char *val = strtok_r(NULL, " ", &saveptr);
    int idx = key ? nakano_setting_find(key) : -ENOENT;
    if (idx < 0) {
        snprintf(reply, size, "err unknown key");
        return;
    }

    if (!strcmp(verb, "get")) {
        snprintf(reply, size, "ok %s %d", key, (int)nakano_setting_get_by_index(idx));
        return;
    }
    if (!strcmp(verb, "range")) {
        int32_t mn, mx, df;
        nakano_setting_range(idx, &mn, &mx, &df);
        snprintf(reply, size, "ok range %s %d %d %d", key, (int)mn, (int)mx, (int)df);
        return;
    }
    /* set */
    char *end;
    long v = val ? strtol(val, &end, 10) : 0;
    if (!val || *end != '\0') {
        snprintf(reply, size, "err bad value");
        return;
    }
    int32_t applied;
    if (nakano_setting_set_by_index(idx, (int32_t)v, &applied)) {
        snprintf(reply, size, "err out of range");
        return;
    }
    snprintf(reply, size, "ok %s %d", key, (int)applied);
}

/* ---- コンボ ----
 *   combo max                → ok combo max <最大数> <最大キー数>
 *   combo get <番号>          → ok combo <番号> 0                 （未使用）
 *                              ok combo <番号> 1 <キー,キー> <判定ms> <レイヤーmask16進> <slow0/1> <idle> <動作名> <p1 16進> <p2 16進>
 *   combo set <番号> <キー,キー> <判定ms> <レイヤーmask> <slow> <idle> <動作名> <p1> <p2>
 *   combo del <番号>
 *   combo reset              （既定のコンボに戻す）
 */
static void format_combo(int i, char *reply, size_t size) {
    const struct nakano_combo *c = nakano_combo_get(i);
    if (!c->used) {
        snprintf(reply, size, "ok combo %d 0", i);
        return;
    }
    char keys[24];
    int n = 0;
    for (int k = 0; k < c->key_count; k++) {
        n += snprintf(keys + n, sizeof(keys) - n, k ? ",%u" : "%u", c->keys[k]);
    }
    snprintf(reply, size, "ok combo %d 1 %s %u 0x%x %u %d %s 0x%x 0x%x", i, keys, c->timeout_ms,
             (unsigned)c->layer_mask, c->slow_release, c->prior_idle_ms, c->behavior,
             (unsigned)c->param1, (unsigned)c->param2);
}

static void handle_combo_cmd(char *args, char *reply, size_t size) {
    char *saveptr;
    char *verb = strtok_r(args, " ", &saveptr);
    if (!verb) {
        snprintf(reply, size, "err combo usage");
        return;
    }
    if (!strcmp(verb, "max")) {
        snprintf(reply, size, "ok combo max %d %d", NAKANO_COMBO_MAX, NAKANO_COMBO_MAX_KEYS);
        return;
    }
    if (!strcmp(verb, "reset")) {
        if (nakano_combo_reset()) {
            snprintf(reply, size, "err combo save");
            return;
        }
        snprintf(reply, size, "ok combo reset");
        return;
    }

    char *idx_s = strtok_r(NULL, " ", &saveptr);
    char *end;
    long idx = idx_s ? strtol(idx_s, &end, 10) : -1;
    if (!idx_s || *end != '\0' || idx < 0 || idx >= NAKANO_COMBO_MAX) {
        snprintf(reply, size, "err combo index");
        return;
    }

    if (!strcmp(verb, "get")) {
        format_combo(idx, reply, size);
        return;
    }
    if (!strcmp(verb, "del")) {
        if (nakano_combo_delete(idx)) {
            snprintf(reply, size, "err combo save");
            return;
        }
        snprintf(reply, size, "ok combo %ld 0", idx);
        return;
    }
    if (strcmp(verb, "set")) {
        snprintf(reply, size, "err combo usage");
        return;
    }

    char *f[8];
    for (int i = 0; i < 8; i++) {
        f[i] = strtok_r(NULL, " ", &saveptr);
        if (!f[i]) {
            snprintf(reply, size, "err combo set needs 8 fields");
            return;
        }
    }

    struct nakano_combo c = {0};
    /* キー位置（カンマ区切り） */
    char *kp_save;
    for (char *k = strtok_r(f[0], ",", &kp_save); k; k = strtok_r(NULL, ",", &kp_save)) {
        if (c.key_count >= NAKANO_COMBO_MAX_KEYS) {
            snprintf(reply, size, "err combo too many keys");
            return;
        }
        long p = strtol(k, &end, 10);
        if (*end != '\0' || p < 0 || p > 255) {
            snprintf(reply, size, "err combo key");
            return;
        }
        c.keys[c.key_count++] = (uint8_t)p;
    }
    c.timeout_ms = (uint16_t)strtoul(f[1], NULL, 0);
    c.layer_mask = (uint32_t)strtoul(f[2], NULL, 0);
    c.slow_release = strtoul(f[3], NULL, 0) ? 1 : 0;
    c.prior_idle_ms = (int16_t)strtol(f[4], NULL, 0);
    if (strlen(f[5]) >= sizeof(c.behavior)) {
        snprintf(reply, size, "err combo behavior name too long");
        return;
    }
    strcpy(c.behavior, f[5]);
    c.param1 = (uint32_t)strtoul(f[6], NULL, 0);
    c.param2 = (uint32_t)strtoul(f[7], NULL, 0);

    int err = nakano_combo_set(idx, &c);
    if (err == -EIO) {
        snprintf(reply, size, "err combo save");
        return;
    }
    if (err == -ENODEV) {
        snprintf(reply, size, "err combo unknown behavior");
        return;
    } else if (err) {
        snprintf(reply, size, "err combo invalid");
        return;
    }
    format_combo(idx, reply, size);
}

void nakano_cfg_handle_line(char *cmd, char *reply, size_t reply_size) {
    reply[0] = '\0';

    /* 前後の空白と CR を落とす */
    while (*cmd == ' ' || *cmd == '\t') {
        cmd++;
    }
    size_t n = strlen(cmd);
    while (n > 0 && (cmd[n - 1] == ' ' || cmd[n - 1] == '\r' || cmd[n - 1] == '\t')) {
        cmd[--n] = '\0';
    }
    if (n == 0) {
        return;
    }

    if (!strcmp(cmd, "info")) {
        /* 名前は Bluetooth の名前（設定アプリで変えられる方）。USB だけの構成ではファームの名前 */
#if IS_ENABLED(CONFIG_ZMK_BLE)
        snprintf(reply, reply_size, "ok info %d %s", NAKANO_CFG_PROTOCOL_VERSION, bt_get_name());
#else
        snprintf(reply, reply_size, "ok info %d %s", NAKANO_CFG_PROTOCOL_VERSION,
                 CONFIG_ZMK_KEYBOARD_NAME);
#endif
        return;
    }

    if (!strcmp(cmd, "txpwr")) {
        format_txpwr(reply, reply_size);
        return;
    }

    if (nakano_cfg_trackball_cmd(cmd, reply, reply_size) == 0) {
        return;
    }

    if (!strncmp(cmd, "txpwr ", 6)) {
        const char *arg = cmd + 6;
        while (*arg == ' ' || *arg == '\t') {
            arg++;
        }
        int8_t value;
        if (!strcmp(arg, "default")) {
            value = NAKANO_TX_POWER_UNSET;
        } else {
            char *end;
            long v = strtol(arg, &end, 10);
            if (*arg == '\0' || *end != '\0' || v < NAKANO_TX_POWER_MIN_DBM ||
                v > NAKANO_TX_POWER_MAX_DBM) {
                snprintf(reply, reply_size, "err txpwr out of range (-40..8 or default)");
                return;
            }
            value = (int8_t)v;
        }
        if (nakano_cfg_set_txpwr(value)) {
            snprintf(reply, reply_size, "err txpwr invalid");
            return;
        }
        /* ワークキューの中なので、その場で適用してから実際の値を返す */
        nakano_cfg_apply_now();
        format_txpwr(reply, reply_size);
        return;
    }

    if (!strncmp(cmd, "get ", 4) || !strncmp(cmd, "set ", 4) || !strcmp(cmd, "list") ||
        !strncmp(cmd, "list ", 5) ||
        !strcmp(cmd, "defaults") || !strncmp(cmd, "range ", 6)) {
        handle_setting_cmd(cmd, reply, reply_size);
        return;
    }

    if (!strcmp(cmd, "live") || !strncmp(cmd, "heat ", 5)) {
        nakano_live_cmd(cmd, reply, reply_size);
        return;
    }
    if (!strcmp(cmd, "ko") || !strncmp(cmd, "ko ", 3)) {
        nakano_ko_cmd(cmd[2] ? cmd + 3 : "", reply, reply_size);
        return;
    }
    if (!strcmp(cmd, "htk") || !strncmp(cmd, "htk ", 4)) {
        nakano_htk_cmd(cmd[3] ? cmd + 4 : "", reply, reply_size);
        return;
    }
    if (!strncmp(cmd, "td ", 3)) {
        nakano_td_cmd(cmd + 3, reply, reply_size);
        return;
    }
    if (!strcmp(cmd, "bm") || !strncmp(cmd, "bm ", 3)) {
        nakano_bm_cmd(cmd + 2, reply, reply_size);
        return;
    }
    if (!strncmp(cmd, "gs ", 3)) {
        nakano_gs_cmd(cmd + 3, reply, reply_size);
        return;
    }
    if (!strcmp(cmd, "split") || !strncmp(cmd, "split ", 6)) {
        nakano_split_cmd(cmd + 5, reply, reply_size);
        return;
    }
    if (!strcmp(cmd, "btp") || !strncmp(cmd, "btp ", 4)) {
        nakano_bt_profiles_cmd(cmd[3] ? cmd + 4 : "", reply, reply_size);
        return;
    }

#if IS_ENABLED(CONFIG_NAKANO_BATLOG)
    if (!strcmp(cmd, "batlog") || !strncmp(cmd, "batlog ", 7)) {
        nakano_batlog_cmd(cmd + 6, reply, reply_size);
        return;
    }
#endif
    if (!strcmp(cmd, "bat")) {
#if DT_HAS_COMPAT_STATUS_OKAY(nakano_battery_voltage_divider)
        struct nakano_battery_reading r;
        if (nakano_battery_get(&r)) {
            snprintf(reply, reply_size, "err bat no data");
        } else {
            /* 右手の電圧・平均・残量・測定の数、左手の残量（-1 = 不明）、PC に知らせている残量 */
            snprintf(reply, reply_size, "ok bat %d %d %d %d %d %d", r.mv, r.avg_mv, r.pct, r.samples,
                     nakano_pcfg_peripheral_pct(), nakano_battery_report_pct(r.pct));
        }
#else
        snprintf(reply, reply_size, "err bat not supported");
#endif
        return;
    }

    if (!strcmp(cmd, "led show") || !strncmp(cmd, "led show ", 9)) {
        int style = cmd[8] == ' ' ? atoi(cmd + 9) : nakano_setting_get(NS_LED_BOOT);
        int err = nakano_boot_led_show(style < 1 || style > 2 ? 1 : style);
        snprintf(reply, reply_size, err ? "err led %d" : "ok led", err);
        return;
    }

#if IS_ENABLED(CONFIG_ZMK_BLE)
    if (!strcmp(cmd, "name")) {
        snprintf(reply, reply_size, "ok name %s", bt_get_name());
        return;
    }
    if (!strcmp(cmd, "name reset") || !strncmp(cmd, "name set ", 9)) {
        /* Bluetooth の名前（ZMK の zmk_ble_set_device_name。Zephyr がフラッシュに保存する）。
         * 広告のデータに入るよう 16 バイトまで（ZMK の Kconfig の説明どおり） */
        static char name[NAKANO_NAME_MAX + 1];
        const char *src = cmd[5] == 'r' ? CONFIG_BT_DEVICE_NAME : cmd + 9;
        size_t len = strlen(src);
        if (len == 0 || len > NAKANO_NAME_MAX) {
            snprintf(reply, reply_size, "err name length 1-%d bytes", NAKANO_NAME_MAX);
            return;
        }
        for (size_t i = 0; i < len; i++) {
            if ((unsigned char)src[i] < 0x20 || src[i] == 0x7f) {
                snprintf(reply, reply_size, "err name bad char");
                return;
            }
        }
        memcpy(name, src, len + 1);
        int err = zmk_ble_set_device_name(name);
        if (err) {
            snprintf(reply, reply_size, "err name %d", err);
            return;
        }
        snprintf(reply, reply_size, "ok name %s", bt_get_name());
        return;
    }
#endif

#if IS_ENABLED(CONFIG_NAKANO_STUDIO_TUNNEL)
    if (!strcmp(cmd, "tunnel")) {
        nakano_studio_tunnel_diag(reply, reply_size);
        return;
    }
#endif

    if (!strncmp(cmd, "mac ", 4)) {
        nakano_macro_cmd(cmd + 4, reply, reply_size);
        return;
    }

    if (!strncmp(cmd, "encb ", 5)) {
        nakano_encb_cmd(cmd + 5, reply, reply_size);
        return;
    }

#if IS_ENABLED(CONFIG_ZMK_BEHAVIOR_LOCAL_IDS)
    if (!strncmp(cmd, "kmset ", 6)) {
        /* キーの割り当てを直接書く。ZMK Studio は「値の説明（metadata）」のない behavior
         * （Mouse Move・Mouse Scroll・External Power）と、番号が 0x68〜0xDF のキー（F13〜F24、かな・英数など。
         * ZMK の behavior.c の validate_hid_usage）を受け付けないので、その分だけここから書く。
         * 保存は ZMK Studio の「保存」と同じ（ZMK の keymap の変更として扱われる） */
        unsigned long layer, pos, id, p1, p2;
        if (sscanf(cmd + 6, "%lu %lu %lu %lu %lu", &layer, &pos, &id, &p1, &p2) != 5) {
            snprintf(reply, reply_size, "err kmset syntax");
            return;
        }
        const char *name = zmk_behavior_find_behavior_name_from_local_id(id);
        if (!name) {
            snprintf(reply, reply_size, "err kmset behavior");
            return;
        }
        struct zmk_behavior_binding b = {.behavior_dev = name, .param1 = p1, .param2 = p2};
        int err = zmk_keymap_set_layer_binding_at_idx(layer, pos, b);
        snprintf(reply, reply_size, err ? "err kmset %d" : "ok kmset", err);
        return;
    }
#endif

    if (!strncmp(cmd, "ht ", 3)) {
        handle_ht_cmd(cmd + 3, reply, reply_size);
        return;
    }

    if (!strncmp(cmd, "combo ", 6)) {
        handle_combo_cmd(cmd + 6, reply, reply_size);
        return;
    }

    snprintf(reply, reply_size, "err unknown command");
}

/* ---- 長押し（hold-tap）：ht count / ht get <i> / ht set <i> <時間> <連打> <直前> <方式> / ht reset ---- */
static void format_ht(int i, char *reply, size_t size) {
    struct nakano_ht_params now, def;
    const char *name, *display;
    if (nakano_ht_get(i, &now, &def, &name, &display)) {
        snprintf(reply, size, "err ht index");
        return;
    }
    snprintf(reply, size, "ok ht %d %d %d %d %d %d %d %d %d %s %s", i, (int)now.tapping_term_ms,
             (int)now.quick_tap_ms, (int)now.require_prior_idle_ms, (int)now.flavor,
             (int)def.tapping_term_ms, (int)def.quick_tap_ms, (int)def.require_prior_idle_ms,
             (int)def.flavor, name, display);
}

static void handle_ht_cmd(char *args, char *reply, size_t size) {
    if (!strcmp(args, "count")) {
        snprintf(reply, size, "ok ht count %d", nakano_ht_count());
        return;
    }
    if (!strcmp(args, "reset")) {
        nakano_ht_reset_all();
        snprintf(reply, size, "ok ht reset");
        return;
    }
    char *saveptr;
    char *verb = strtok_r(args, " ", &saveptr);
    char *idx = strtok_r(NULL, " ", &saveptr);
    if (!verb || !idx) {
        snprintf(reply, size, "err ht syntax");
        return;
    }
    int i = atoi(idx);
    if (!strcmp(verb, "get")) {
        format_ht(i, reply, size);
        return;
    }
    if (!strcmp(verb, "set")) {
        long v[4];
        for (int k = 0; k < 4; k++) {
            char *t = strtok_r(NULL, " ", &saveptr);
            char *end;
            if (!t) {
                snprintf(reply, size, "err ht set needs 4 values");
                return;
            }
            v[k] = strtol(t, &end, 10);
            if (*end) {
                snprintf(reply, size, "err ht bad number");
                return;
            }
        }
        struct nakano_ht_params p = {.tapping_term_ms = v[0], .quick_tap_ms = v[1],
                                     .require_prior_idle_ms = v[2], .flavor = v[3]};
        if (nakano_ht_set(i, &p)) {
            snprintf(reply, size, "err ht out of range");
            return;
        }
        format_ht(i, reply, size);
        return;
    }
    snprintf(reply, size, "err ht syntax");
}

static void send_reply(struct nakano_cfg_channel *ch, const char *reply) {
    char buf[NAKANO_CFG_REPLY_MAX + 2];
    int n = snprintf(buf, sizeof(buf), "%s\n", reply);
    if (n > 0) {
        ch->send(buf, MIN((size_t)n, sizeof(buf) - 1));
    }
}

static bool cur_via_ble;
bool nakano_cfg_request_via_ble(void) { return cur_via_ble; }

/* Bluetooth の設定用 HID がないファームでは、相手の番号は分からない */
__weak int nakano_cfg_hid_ble_profile(void) { return -1; }

static void channel_work_handler(struct k_work *work) {
    struct nakano_cfg_channel *ch = CONTAINER_OF(work, struct nakano_cfg_channel, work);
    uint8_t c;

    while (ring_buf_get(ch->rx, &c, 1) == 1) {
        if (c == '\n') {
            if (ch->overflow) {
                send_reply(ch, "err line too long");
            } else {
                char reply[NAKANO_CFG_REPLY_MAX];
                ch->line[ch->line_len] = '\0';
                cur_via_ble = ch->via_ble;
#ifdef TAKATOMO_RADIO_GUARD
                if (!ch->via_ble && (!strcmp(ch->line, "radio") || !strncmp(ch->line, "radio ", 6))) {
                    radio_guard_read(ch->line, reply, sizeof(reply));
                } else
#endif
                {
                    nakano_cfg_handle_line(ch->line, reply, sizeof(reply));
                }
                if (reply[0]) {
                    send_reply(ch, reply);
                }
            }
            ch->line_len = 0;
            ch->overflow = false;
        } else if (ch->line_len < NAKANO_CFG_LINE_MAX - 1) {
            ch->line[ch->line_len++] = c;
        } else {
            ch->overflow = true;
        }
    }
}

void nakano_cfg_channel_init(struct nakano_cfg_channel *ch) {
    k_work_init(&ch->work, channel_work_handler);
}

void nakano_cfg_channel_rx(struct nakano_cfg_channel *ch, const uint8_t *data, size_t len) {
    if (ring_buf_put(ch->rx, data, len) < len) {
        LOG_WRN("config rx buffer full, data dropped");
    }
    k_work_submit(&ch->work);
}

void nakano_cfg_channel_rx_report(struct nakano_cfg_channel *ch, const uint8_t *report,
                                  size_t len) {
    if (len < 1) {
        return;
    }
    size_t n = MIN((size_t)report[0], len - 1);
    nakano_cfg_channel_rx(ch, &report[1], n);
}
