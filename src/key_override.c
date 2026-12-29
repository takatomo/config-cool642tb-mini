/*
 * nakano 設定モジュール：キーの置き換え（例：Shift を押しながら BackSpace → Delete）
 *
 * 決めた修飾キー（Shift・Ctrl・Alt・Win のどれか。左右どちらでも）を押しながら決めたキーを押したとき、
 * 別のキー（修飾キー込み）を送る。そのとき押している修飾キーは、PC には押していないことにする。
 * 置き換えは 8 個まで。保存：nakano/ko（まとめて 1 つ）
 *
 * 処理は jis.c のリスナーの最初で呼ぶ（置き換えたあとのキーを、JIS 配列の変換にかけるため）。
 *
 * 設定アプリの命令（ko …。版数 11 から）：
 *   ko                       → ok ko <決めたキー:修飾キー:送るキー> …（8 個。なしは -。すべて 16 進）
 *                               決めたキー = キーの番号（キーボードのページ）、修飾キー = ビット（左右を両方立てる。例 Shift = 22）
 *                               送るキー = &kp と同じ値（修飾キー込み）
 *   ko set <番号 0〜7> <決めたキー> <修飾キー> <送るキー>
 *   ko clr <番号>
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include <dt-bindings/zmk/hid_usage_pages.h>
#include <zmk/events/keycode_state_changed.h>
#include <zmk/hid.h>

#include "key_override.h"

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#define RULES 8

struct ko_rule {
    uint8_t trig; /* 0 = 使っていない */
    uint8_t mods;
    uint32_t repl;
} __packed;

static struct ko_rule rules[RULES];
static uint8_t active[256]; /* 押したときに使った置き換え（番号 + 1）。離すときに同じものを使う */
static uint8_t masked;      /* いま隠している修飾キー */

uint8_t nakano_ko_masked_mods(void) { return masked; }

static bool repl_ok(uint32_t r) { return ((r >> 16) & 0xFF) == HID_USAGE_KEY && (r & 0xFFFF) && (r & 0xFFFF) <= 0xFF; }

void nakano_ko_apply(struct zmk_keycode_state_changed *ev) {
    if (ev->usage_page != HID_USAGE_KEY || ev->keycode > 0xFF) {
        return;
    }
    uint8_t code = ev->keycode;
    if (ev->state) {
        active[code] = 0;
        uint8_t held = zmk_hid_get_explicit_mods();
        for (int i = 0; i < RULES; i++) {
            const struct ko_rule *r = &rules[i];
            if (!r->trig || r->trig != code || !(held & r->mods) || !repl_ok(r->repl)) {
                continue;
            }
            active[code] = i + 1;
            ev->keycode = r->repl & 0xFF;
            ev->implicit_modifiers = (ev->implicit_modifiers & ~r->mods) | (r->repl >> 24);
            masked = r->mods;
            zmk_hid_masked_modifiers_set(masked);
            return;
        }
        return;
    }
    if (active[code]) {
        const struct ko_rule *r = &rules[active[code] - 1];
        ev->keycode = r->repl & 0xFF;
        ev->implicit_modifiers = (ev->implicit_modifiers & ~r->mods) | (r->repl >> 24);
        active[code] = 0;
        if (masked) {
            masked = 0;
            zmk_hid_masked_modifiers_clear();
        }
    }
}

static int ko_test_init(void) {
    unsigned int t = 0, m = 0;
    unsigned long r = 0;
    if (CONFIG_NAKANO_KO_TEST_RULE[0] &&
        sscanf(CONFIG_NAKANO_KO_TEST_RULE, "%x,%x,%lx", &t, &m, &r) == 3) {
        rules[0] = (struct ko_rule){.trig = t, .mods = m, .repl = r};
    }
    return 0;
}
SYS_INIT(ko_test_init, APPLICATION, 99);

#if IS_ENABLED(CONFIG_SETTINGS)
static int ko_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *cb_arg) {
    if (len == sizeof(rules) && read_cb(cb_arg, rules, sizeof(rules)) != sizeof(rules)) {
        memset(rules, 0, sizeof(rules));
    }
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(nakano_ko, "nakano/ko", NULL, ko_settings_set, NULL, NULL);
#endif

static void save(void) {
#if IS_ENABLED(CONFIG_SETTINGS)
    settings_save_one("nakano/ko", rules, sizeof(rules));
#endif
}

int nakano_ko_cmd(const char *args, char *reply, size_t size) {
    if (!*args) {
        int w = snprintf(reply, size, "ok ko");
        for (int i = 0; i < RULES; i++) {
            if (rules[i].trig) {
                w += snprintf(reply + w, size - w, " %x:%x:%x", rules[i].trig, rules[i].mods,
                              rules[i].repl);
            } else {
                w += snprintf(reply + w, size - w, " -");
            }
        }
        return 0;
    }
    int i = -1;
    unsigned int t = 0, m = 0;
    unsigned long r = 0;
    if (sscanf(args, "clr %d", &i) == 1 && i >= 0 && i < RULES) {
        memset(&rules[i], 0, sizeof(rules[i]));
        save();
        snprintf(reply, size, "ok ko clr %d", i);
        return 0;
    }
    if (sscanf(args, "set %d %x %x %lx", &i, &t, &m, &r) == 4 && i >= 0 && i < RULES && t &&
        t <= 0xFF && m && m <= 0xFF && repl_ok(r)) {
        rules[i].trig = t;
        rules[i].mods = m;
        rules[i].repl = r;
        save();
        snprintf(reply, size, "ok ko set %d", i);
        return 0;
    }
    snprintf(reply, size, "err ko syntax");
    return 0;
}
