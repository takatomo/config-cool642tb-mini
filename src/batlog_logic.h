/*
 * nakano 設定モジュール：電池の減り方の記録（計算の部分だけ。PC でも試験できるよう、Zephyr には頼らない）
 *
 * 片手ごとに、「電池を入れてから電源が入っていた時間」と「電圧の平均」の組を、最大 BL_MAX 個まで残す。
 * いっぱいになったら、隣どうしを 1 つにまとめて（平均）、間隔を 2 倍にする。だから、電池が何か月もっても、
 * 始めから今までの減り方が同じ大きさの記録に収まる。
 *
 * 時間の単位は 10 分（時計がないので、電源が切れている間は数えない）。
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define BL_MAX 48
#define BL_STEP0 6       /* 始めの間隔：60 分 */
#define BL_MV_MIN 1000   /* 単4電池 2 本として、ありえる範囲。USB で充電の回路が動いているときの値などを捨てる */
#define BL_MV_MAX 3400
#define BL_LI_MIN 3000   /* リチウムイオン 1 本として、ありえる範囲 */
#define BL_LI_MAX 4400
#define BL_MIN_COUNT 3   /* 1 つの記録にするのに必要な測定の数 */
#define BL_CHECK_COUNT 4 /* 電源が入ってから、電池が替わったかを見るまでの測定の数 */
#define BL_NEW_JUMP 120  /* 前の記録よりこれだけ高く、 */
#define BL_LI_JUMP 40    /* リチウムイオンは、入れたまま継ぎ足して充電する。前の記録よりこれだけ高ければ、充電したとみなす */
#define BL_LI_DROP 60    /* 充電までにこれだけ下がっていない記録は、手がかりが少ない */
#define BL_NEW_MV 2480   /* しかもこれ以上なら、電池を替えたとみなす（使い切った電池も、休ませると少し戻るため） */

struct bl_sample {
    uint16_t t;  /* 電池を入れてからの時間（10 分単位）。測っていた間の平均の時刻 */
    uint16_t mv; /* その間の電圧の平均 */
};

struct bl_log {
    uint32_t start; /* 電池を入れたときの、通算の時間 */
    uint16_t n;
    uint16_t step; /* 記録の間隔（10 分単位） */
    struct bl_sample s[BL_MAX];
};

/* 片手ぶん。log と prev（前の電池）は保存する。残りは電源を入れるたびに 0 から */
struct bl_side {
    struct bl_log log, prev;
    uint32_t sum, sum_t;
    uint16_t count;
    uint32_t check_sum;
    uint8_t check_n; /* BL_CHECK_COUNT になったら、確かめ終わり */
};

enum bl_result { BL_NONE, BL_SAVED, BL_CHANGED }; /* 何もなし、記録が増えた、電池が替わった */

static inline void bl_clear(struct bl_log *l, uint32_t total) {
    memset(l, 0, sizeof(*l));
    l->start = total;
    l->step = BL_STEP0;
}

/* 保存から読んだものがおかしければ、始めからにする */
static inline bool bl_valid(const struct bl_log *l, uint32_t total) {
    if (l->n > BL_MAX || l->step < BL_STEP0 || l->start > total) {
        return false;
    }
    for (int i = 0; i < l->n; i++) {
        if (l->s[i].mv < BL_MV_MIN || l->s[i].mv > BL_LI_MAX || (i && l->s[i].t <= l->s[i - 1].t)) {
            return false;
        }
    }
    return true;
}

/* 記録の始めから終わりまでに下がった電圧 */
static inline int bl_drop(const struct bl_log *l) { return l->n ? l->s[0].mv - l->s[l->n - 1].mv : 0; }

/* 電池を替えた・充電した（自動で気づいたとき・設定アプリで押したとき） */
static inline void bl_new_battery(struct bl_side *b, uint32_t total) {
    const bool li = b->log.n && b->log.s[0].mv >= BL_LI_MIN, li_prev = b->prev.n && b->prev.s[0].mv >= BL_LI_MIN;
    /* すぐに替えた分は、手がかりにならない。こまめに充電したときは、大きく下がった前の記録のほうを残す */
    if (b->log.n >= 6 && !(li && li_prev && bl_drop(&b->log) < BL_LI_DROP && bl_drop(&b->log) < bl_drop(&b->prev))) {
        b->prev = b->log;
    }
    bl_clear(&b->log, total);
    b->sum = b->sum_t = b->count = 0;
}

static inline void bl_halve(struct bl_log *l) {
    int n = 0;
    for (int i = 0; i + 1 < l->n; i += 2) {
        l->s[n].t = (l->s[i].t + l->s[i + 1].t) / 2;
        l->s[n].mv = (l->s[i].mv + l->s[i + 1].mv + 1) / 2;
        n++;
    }
    if (l->n & 1) {
        l->s[n++] = l->s[l->n - 1];
    }
    memset(&l->s[n], 0, sizeof(l->s[0]) * (BL_MAX - n));
    l->n = n;
    l->step *= 2;
}

/* 電源が入った（左手は、つながり直した）ので、次の何回かで、電池が替わったかを確かめる */
static inline void bl_restart(struct bl_side *b) {
    b->check_n = 0;
    b->check_sum = 0;
}

/* 測った電圧を 1 つ渡す。total は通算の時間、li はリチウムイオンか（設定で選んだ「残量の計算のしかた」から） */
static inline enum bl_result bl_feed(struct bl_side *b, uint32_t total, int mv, bool li) {
    struct bl_log *l = &b->log;
    if (mv < (li ? BL_LI_MIN : BL_MV_MIN) || mv > (li ? BL_LI_MAX : BL_MV_MAX)) {
        return BL_NONE;
    }
    enum bl_result r = BL_NONE;
    if (l->n && (l->s[0].mv >= BL_LI_MIN) != li) { /* 電池の種類が変わった */
        bl_new_battery(b, total);
        r = BL_CHANGED;
    }
    if (b->check_n < BL_CHECK_COUNT) {
        b->check_sum += mv;
        if (++b->check_n < BL_CHECK_COUNT) {
            return r; /* 入れた直後の値は、休んで少し高く出るので、記録にも使わない */
        }
        const int avg = b->check_sum / BL_CHECK_COUNT;
        if (l->n && avg >= BL_NEW_MV && avg - l->s[l->n - 1].mv >= (li ? BL_LI_JUMP : BL_NEW_JUMP)) {
            bl_new_battery(b, total);
            r = BL_CHANGED;
        }
    }
    b->sum += mv;
    b->sum_t += total - l->start;
    b->count++;
    const uint32_t now = total - l->start, last = l->n ? l->s[l->n - 1].t : 0;
    /* 前の記録の時刻は「測っていた間の真ん中」なので、1.5 倍たったら次にする（間隔がちょうど step になる） */
    if (b->count < BL_MIN_COUNT || (l->n && now < last + l->step * 3 / 2)) {
        return r;
    }
    const uint32_t t = b->sum_t / b->count;
    if (t > UINT16_MAX || (l->n && t <= last)) {
        return r;
    }
    if (l->n == BL_MAX) {
        bl_halve(l);
    }
    l->s[l->n].t = t;
    l->s[l->n].mv = b->sum / b->count;
    l->n++;
    b->sum = b->sum_t = b->count = 0;
    return r == BL_CHANGED ? r : BL_SAVED;
}
