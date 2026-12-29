/*
 * US 配列の「キー番号 + Shift の有無」→ JIS 配列で同じ文字を出す「キー番号 + Shift の有無」
 * （キー番号は USB HID の Keyboard/Keypad ページの番号）
 *
 * 表にないキー（文字・数字・Shift+数字のうち同じもの・矢印など）は変えない。
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct nakano_jis_map {
    uint8_t us_code;
    bool us_shift;
    uint8_t jis_code;
    bool jis_shift;
};

/* JIS 配列でのキー番号の呼び名 */
#define JIS_AT 0x2F      /* @ ` */
#define JIS_LBKT 0x30    /* [ { */
#define JIS_RBKT 0x32    /* ] } */
#define JIS_CARET 0x2E   /* ^ ~ */
#define JIS_MINUS 0x2D   /* - = */
#define JIS_SEMI 0x33    /* ; + */
#define JIS_COLON 0x34   /* : * */
#define JIS_RO 0x87      /* \ _ （ろ） */
#define JIS_YEN 0x89     /* ¥ | */

static const struct nakano_jis_map nakano_jis_table[] = {
    /* US の文字        US番号 Shift  → JIS番号   Shift */
    /* `  */ {0x35, false, JIS_AT, true},
    /* ~  */ {0x35, true, JIS_CARET, true},
    /* @  */ {0x1F, true, JIS_AT, false},
    /* ^  */ {0x23, true, JIS_CARET, false},
    /* &  */ {0x24, true, 0x23, true},
    /* *  */ {0x25, true, JIS_COLON, true},
    /* (  */ {0x26, true, 0x25, true},
    /* )  */ {0x27, true, 0x26, true},
    /* _  */ {0x2D, true, JIS_RO, true},
    /* =  */ {0x2E, false, JIS_MINUS, true},
    /* +  */ {0x2E, true, JIS_SEMI, true},
    /* [  */ {0x2F, false, JIS_LBKT, false},
    /* {  */ {0x2F, true, JIS_LBKT, true},
    /* ]  */ {0x30, false, JIS_RBKT, false},
    /* }  */ {0x30, true, JIS_RBKT, true},
    /* \  */ {0x31, false, JIS_RO, false},
    /* |  */ {0x31, true, JIS_YEN, true},
    /* :  */ {0x33, true, JIS_COLON, false},
    /* '  */ {0x34, false, 0x24, true},
    /* "  */ {0x34, true, 0x1F, true},
};

static inline const struct nakano_jis_map *nakano_jis_lookup(uint8_t code, bool shift) {
    for (size_t i = 0; i < sizeof(nakano_jis_table) / sizeof(nakano_jis_table[0]); i++) {
        if (nakano_jis_table[i].us_code == code && nakano_jis_table[i].us_shift == shift) {
            return &nakano_jis_table[i];
        }
    }
    return NULL;
}
