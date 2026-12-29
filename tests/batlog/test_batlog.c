/* 電池の減り方の記録（src/batlog_logic.h）の試験。PC の C コンパイラだけで動く：
 *   cc -std=gnu11 -Wall -Wextra -fsanitize=address,undefined -o /tmp/t tests/batlog/test_batlog.c && /tmp/t */
#include <stdio.h>
#include <stdlib.h>
#include "../../src/batlog_logic.h"
static int bad, all;
#define OK(c) do { all++; if (!(c)) { bad++; printf("NG %d: %s\n", __LINE__, #c); } } while (0)
static void valid(const struct bl_side *b, uint32_t total) { OK(bl_valid(&b->log, total)); OK(bl_valid(&b->prev, total)); }
int main(void) {
    static struct bl_side b;
    uint32_t min = 777;
    /* 1 分ごとに 200 日入れっぱなし：記録はいつも収まり、始めから終わりまで残る */
    bl_clear(&b.log, min / 10); bl_clear(&b.prev, 0);
    uint32_t born = min / 10;
    for (int i = 0; i < 200 * 1440; i++, min++) { bl_feed(&b, min / 10, 2700 - i / 480 + rand() % 7 - 3, false); if (i % 997 == 0) valid(&b, min / 10); }
    OK(b.log.n > BL_MAX / 2 && b.log.start == born); OK(b.log.s[0].t < 1500); OK(min / 10 - born - b.log.s[b.log.n - 1].t <= b.log.step * 3 / 2);
    for (int i = 0; i < b.log.n; i++) OK(abs(b.log.s[i].mv - (2700 - b.log.s[i].t * 10 / 480)) <= 4); /* 電圧も、その時刻の値のまま */
    /* 使い切った電池を休ませて、少し戻っただけ：替えたことにしない */
    int n = b.log.n; b.log.s[n - 1].mv = 2050; bl_restart(&b);
    for (int i = 0; i < 6; i++, min++) OK(bl_feed(&b, min / 10, 2380, false) != BL_CHANGED);
    OK(b.log.start == born);
    /* 新しい電池：気づいて、前の記録を残す */
    bl_restart(&b); int hit = 0;
    for (int i = 0; i < 30; i++, min++) hit += bl_feed(&b, min / 10, 2790, false) == BL_CHANGED;
    OK(hit == 1 && b.prev.start == born && b.prev.n >= n && b.log.n >= 1 && b.log.start > born); valid(&b, min / 10);
    /* つけたり消したり（1 回 25 分）：1 回に 3 回以上測れれば、時間が進んだ分だけ記録が増える */
    for (int s = 0; s < 40; s++) { b.sum = b.sum_t = b.count = 0; bl_restart(&b); for (int i = 0; i < 25; i++, min++) bl_feed(&b, min / 10, 2700 - s, false); }
    OK(b.log.n >= 14 && b.log.n <= 18); valid(&b, min / 10);
    /* ありえない電圧（USB など）は捨てる */
    n = b.log.n; for (int i = 0; i < 300; i++, min++) OK(bl_feed(&b, min / 10, i & 1 ? 4210 : 0, false) == BL_NONE); OK(b.log.n == n);
    /* こわれた保存 */
    struct bl_log l = b.log; l.n = 60; OK(!bl_valid(&l, min / 10)); l = b.log; l.s[1].t = 0; OK(!bl_valid(&l, min / 10)); l = b.log; OK(!bl_valid(&l, l.start - 1)); memset(&l, 0, sizeof(l)); OK(!bl_valid(&l, 5));
    /* でたらめな使い方 */
    srand(3);
    for (int k = 0; k < 300; k++) { bl_clear(&b.log, min / 10); bl_clear(&b.prev, 0); b.sum = b.sum_t = b.count = 0; bl_restart(&b);
        for (int i = rand() % 40000; i > 0; i--, min += rand() % 4) { if (rand() % 500 == 0) { bl_restart(&b); b.sum = b.sum_t = b.count = 0; } if (rand() % 9000 == 0) bl_new_battery(&b, min / 10); bl_feed(&b, min / 10, 1900 + rand() % 900, false); }
        valid(&b, min / 10); }
    /* リチウムイオン：3.4 V を超えても記録し、継ぎ足しの充電に気づく */
    bl_clear(&b.log, min / 10); bl_clear(&b.prev, 0); b.sum = b.sum_t = b.count = 0; bl_restart(&b); born = min / 10;
    for (int i = 0; i < 100 * 60; i++, min++) OK(bl_feed(&b, min / 10, 4180 - i / 15 + rand() % 7 - 3, true) != BL_CHANGED);
    OK(b.log.n > 20 && b.log.start == born && b.log.s[b.log.n - 1].mv < 3800); valid(&b, min / 10);
    bl_restart(&b); for (int i = 0; i < 60; i++, min++) OK(bl_feed(&b, min / 10, 3795, true) != BL_CHANGED); /* 抜き差ししただけ：続ける */
    bl_restart(&b); hit = 0; for (int i = 0; i < 120; i++, min++) hit += bl_feed(&b, min / 10, 3880, true) == BL_CHANGED; /* 少し充電した */
    OK(hit == 1 && b.log.n <= 2 && b.prev.n > 20 && b.prev.s[0].mv > 4100); valid(&b, min / 10);
    /* こまめに充電しても、大きく下がったときの記録を残す */
    for (int k = 0; k < 5; k++) { for (int i = 0; i < 12 * 60; i++, min++) bl_feed(&b, min / 10, 3880 - i / 60, true); bl_restart(&b); for (int i = 0; i < 20; i++, min++) bl_feed(&b, min / 10, 3920 + k, true); b.log.s[0].mv = 3880; }
    OK(b.prev.s[0].mv > 4100 && bl_drop(&b.prev) > 300); valid(&b, min / 10);
    /* USB のときの値・乾電池の電圧は、リチウムイオンの記録に入れない。種類を変えたら数え直す */
    n = b.log.n; OK(bl_feed(&b, min / 10, 0, true) == BL_NONE && bl_feed(&b, min / 10, 2600, true) == BL_NONE && bl_feed(&b, min / 10, 4600, true) == BL_NONE && b.log.n == n);
    hit = 0; for (int i = 0; i < 30; i++, min++) hit += bl_feed(&b, min / 10, 2650, false) == BL_CHANGED; OK(hit == 1 && b.log.n && b.log.s[0].mv == 2650);
    hit = 0; for (int i = 0; i < 30; i++, min++) hit += bl_feed(&b, min / 10, 4100, true) == BL_CHANGED; OK(hit == 1 && b.log.n && b.log.s[0].mv == 4100); valid(&b, min / 10);
    printf("%d 項目中 %d 失敗\n", all, bad); return bad > 0;
}
