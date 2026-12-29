/*
 * nakano 設定モジュール：電池の減り方を記録する
 *
 * 右手が、左右それぞれの「電源が入っていた時間」と「電圧」を記録して保存する（記録のしかたは batlog_logic.h）。
 * 予測の計算は設定アプリでする。電池の減り方の決まりを直したいときに、ファームを書き直さなくてよいように。
 *
 *   - 右手の電圧：1 分ごとに、ZMK が測った値を使う（測る回数は増えない）。USB から給電されている間は、電池は減らず、
 *     電圧も電池の値ではなくなるので、時間も電圧も数えない
 *   - 左手の電圧：10 分ごとに右手から聞く。左手は、ホイールと同じ通り道（sensor の通知）に「電圧」という印を付けて返す。
 *     聞かれたときだけ返すので、前のファームの右手に、知らない通知が届くことはない。右手は、キーマップや節電の処理より先に
 *     受け取って止めるので、ホイールが動いたことにも、操作したことにもならない
 *   - 保存：時間は 10 分ごと、電圧は記録が増えたとき（始めは 1 時間ごと。だんだん長くなる）。打っている最中は避ける
 *   - キーボードには時計がないので、設定アプリがつながったときに日時を受け取って、1 日に何時間使っているかの手がかりにする
 *
 * SPDX-License-Identifier: MIT
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/settings/settings.h>

#include <zmk/activity.h>
#include <zmk/event_manager.h>
#include <zmk/events/sensor_event.h>

#include "batlog.h"
#include "batlog_logic.h"
#include "split_cfg.h"
#include "../drivers/battery/nakano_battery.h"

#if IS_ENABLED(CONFIG_ZMK_USB)
#include <zmk/usb.h>
static bool on_usb(void) { return zmk_usb_is_powered(); }
#else
static bool on_usb(void) { return false; }
#endif

LOG_MODULE_DECLARE(nakano_cfg, CONFIG_ZMK_LOG_LEVEL);

#define MV_CHANNEL SENSOR_CHAN_GAUGE_VOLTAGE /* ホイールの通知（SENSOR_CHAN_ROTATION）と見分ける印 */

#if !IS_ENABLED(CONFIG_NAKANO_SETTINGS)
/* ---------------- 左手 ---------------- */
#include <zmk/split/peripheral.h>

void nakano_batlog_answer(void) {
    struct nakano_battery_reading r;
    int mv = -1;
    if (on_usb()) {
        mv = 0; /* 電池は減っていない */
    } else if (!nakano_battery_get(&r)) {
        mv = r.avg_mv;
    }
    if (mv < 0) {
        return;
    }
    const struct zmk_split_transport_peripheral_event ev = {
        .type = ZMK_SPLIT_TRANSPORT_PERIPHERAL_EVENT_TYPE_SENSOR_EVENT,
        .data = {.sensor_event = {.channel_data = {.value = {.val1 = mv}, .channel = MV_CHANNEL},
                                  .sensor_index = 0}}};
    zmk_split_peripheral_report_event(&ev);
}

#else
/* ---------------- 右手 ---------------- */

#define ASK_MIN 10      /* 左手に聞く間隔（分） */
#define ASK_FAST 8      /* つながった直後は、この回数だけ 1 分ごとに聞く（電池が替わったかを早く知るため） */
#define SAVE_MIN 10     /* 時間を保存する間隔（分）。打っている最中なら、もう SAVE_MIN まで待つ */
#define TICK K_SECONDS(CONFIG_NAKANO_BATLOG_TICK_SEC)

enum { R, L };
static struct bl_side side[2];
static struct {
    uint32_t min[2]; /* 電源が入っていた時間の通算（分） */
} total;

/* 設定アプリから受け取った日時と、そのときの通算の時間 */
#define DAYS 8
static struct {
    uint32_t hour; /* 1970 年からの時間（0 = なし） */
    uint32_t min[2];
} days[DAYS];

static bool linked;
static int asked;    /* つながってから聞いた回数 */
static int ask_wait; /* 次に聞くまで（分） */
static int left_mv = -1; /* 左手から最後に受け取った電圧。-1 = まだ（前のファームの左手は返事をしない） */
static bool left_usb, was_usb;
static bool dirty[2], dirty_prev[2];
static int unsaved; /* 時間を保存していない分数 */

static uint32_t ten(int s) { return total.min[s] / 10; }

static void save(const char *key, const void *p, size_t len) {
    int err = settings_save_one(key, p, len);
    if (err) {
        LOG_ERR("batlog: failed to save %s (%d)", key, err);
    }
}

static void save_due(bool now) {
    if (!now && unsaved < 2 * SAVE_MIN && zmk_activity_get_state() == ZMK_ACTIVITY_ACTIVE) {
        return;
    }
    static const char *const names[2] = {"nakano/bl/r", "nakano/bl/l"};
    static const char *const prevs[2] = {"nakano/bl/rp", "nakano/bl/lp"};
    if (unsaved >= SAVE_MIN || now) { /* 記録より先に時間を保存する（逆だと、途中で電源が切れたときに記録のほうが先に進む） */
        save("nakano/bl/t", &total, sizeof(total));
        unsaved = 0;
    }
    for (int s = 0; s < 2; s++) {
        if (dirty_prev[s]) {
            save(prevs[s], &side[s].prev, sizeof(side[s].prev));
            dirty_prev[s] = false;
        }
        if (dirty[s]) {
            save(names[s], &side[s].log, sizeof(side[s].log));
            dirty[s] = false;
        }
    }
}

/* リチウムイオンか。「残量の計算のしかた」で選ぶ（自分で決めた電圧のときは、満タンの電圧で見分ける） */
static bool lithium(void) {
    const int mode = nakano_battery_cfg_mode();
    return mode == 2 || (mode == 1 && nakano_battery_cfg_max_mv() > BL_MV_MAX);
}

static void feed(int s, int mv) {
    enum bl_result r = bl_feed(&side[s], ten(s), mv, lithium());
    if (r != BL_NONE) {
        dirty[s] = true;
        unsaved = MAX(unsaved, SAVE_MIN);
    }
    if (r == BL_CHANGED) {
        dirty_prev[s] = true;
        LOG_INF("batlog: new battery (%s), %d mV", s == R ? "right" : "left", mv);
    }
}

static void tick(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(tick_work, tick);

static void tick(struct k_work *work) {
    k_work_schedule(&tick_work, TICK);
    const bool usb = on_usb();
    if (!usb) {
        struct nakano_battery_reading r;
        if (was_usb) {
            bl_restart(&side[R]);
        }
        total.min[R]++;
        if (!was_usb && !nakano_battery_get(&r)) { /* 抜いた直後の 1 回は、まだ USB のときの値かもしれない */
            feed(R, r.mv);
        }
    }
    was_usb = usb;

    const bool now = nakano_pcfg_left_linked();
    if (now && !linked) {
        asked = ask_wait = 0;
        left_mv = -1;
        left_usb = false;
        bl_restart(&side[L]);
    }
    linked = now;
    if (linked) {
        if (!left_usb) {
            total.min[L]++;
        }
        if (--ask_wait <= 0) {
            nakano_split_cfg_send(NPC_ASK_MV, 0);
            asked++;
            ask_wait = asked < ASK_FAST ? 1 : ASK_MIN;
        }
    }
    if (++unsaved >= SAVE_MIN || dirty[R] || dirty[L]) {
        save_due(false);
    }
}

/* 左手の返事。キーマップ・節電・ZMK の「操作中」の判定より先に受け取る（CMakeLists.txt で、いちばん先に置く） */
static int batlog_listener(const zmk_event_t *eh) {
    const struct zmk_sensor_event *ev = as_zmk_sensor_event(eh);
    if (!ev || !ev->channel_data_size || ev->channel_data[0].channel != MV_CHANNEL) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    left_mv = ev->channel_data[0].value.val1;
    if (left_usb && left_mv) { /* 左手の USB を抜いた：充電されたかを確かめる */
        bl_restart(&side[L]);
        asked = ask_wait = 0; /* しばらく 1 分ごとに聞く */
    }
    left_usb = left_mv == 0;
    feed(L, left_mv);
    return ZMK_EV_EVENT_HANDLED;
}
ZMK_LISTENER(nakano_batlog, batlog_listener);
ZMK_SUBSCRIPTION(nakano_batlog, zmk_sensor_event);

static int bl_settings_set(const char *name, size_t len, settings_read_cb read_cb, void *arg) {
    void *to = NULL;
    size_t want = sizeof(struct bl_log);
    if (!strcmp(name, "r")) {
        to = &side[R].log;
    } else if (!strcmp(name, "l")) {
        to = &side[L].log;
    } else if (!strcmp(name, "rp")) {
        to = &side[R].prev;
    } else if (!strcmp(name, "lp")) {
        to = &side[L].prev;
    } else if (!strcmp(name, "t")) {
        to = &total;
        want = sizeof(total);
    } else if (!strcmp(name, "d")) {
        to = days;
        want = sizeof(days);
    }
    if (to && len == want && read_cb(arg, to, len) != (ssize_t)len) {
        memset(to, 0, want);
    }
    return 0;
}
static int bl_settings_commit(void) {
    static bool started;
    if (started) {
        return 0;
    }
    started = true;
    for (int s = 0; s < 2; s++) {
        if (!bl_valid(&side[s].log, ten(s))) {
            bl_clear(&side[s].log, ten(s));
        }
        if (!bl_valid(&side[s].prev, ten(s))) {
            bl_clear(&side[s].prev, 0);
        }
    }
    k_work_schedule(&tick_work, TICK);
    return 0;
}
SETTINGS_STATIC_HANDLER_DEFINE(nakano_batlog, "nakano/bl", NULL, bl_settings_set, bl_settings_commit, NULL);

/* 日時を受け取った。前から 20 時間以上たっていたら残す */
static void note_day(uint32_t hour) {
    int n = 0;
    while (n < DAYS && days[n].hour) {
        n++;
    }
    if (n && hour + 24 < days[n - 1].hour) { /* 前の PC の時計が進んでいた：やり直す */
        memset(days, 0, sizeof(days));
        n = 0;
    }
    if (n && hour < days[n - 1].hour + 20) {
        return;
    }
    if (n == DAYS) {
        memmove(&days[0], &days[1], sizeof(days[0]) * (DAYS - 1));
        n--;
    }
    days[n].hour = hour;
    days[n].min[R] = total.min[R];
    days[n].min[L] = total.min[L];
    save("nakano/bl/d", days, sizeof(days));
}

/*
 *   batlog                   → ok batlog 1 <右の通算（分）> <左の通算> <左手とつながっているか> <左の電圧（-1=不明 0=USB 給電中）> <USB 給電中か>
 *   batlog r|l|rp|lp <先頭>  → ok batlog r <数> <間隔> <電池を入れたときの通算（10 分単位）> <先頭> <時間>:<電圧> …（12 個まで。p は前の電池）
 *   batlog day <時間>        → ok batlog day <時間>:<右の通算>:<左の通算> …（日時を渡す。0 なら読むだけ）
 *   batlog new r|l           → ok batlog new r（電池を替えた）
 */
void nakano_batlog_cmd(char *args, char *reply, size_t size) {
    char *rest = NULL, *w = strtok_r(args, " ", &rest), *a = strtok_r(NULL, " ", &rest);
    if (!w) {
        snprintf(reply, size, "ok batlog 1 %u %u %d %d %d", total.min[R], total.min[L], linked, left_mv, on_usb());
        return;
    }
    if (!strcmp(w, "day") && a) {
        uint32_t h = strtoul(a, NULL, 10);
        if (h) {
            note_day(h);
        }
        int n = snprintf(reply, size, "ok batlog day");
        for (int i = 0; i < DAYS && days[i].hour && n < (int)size; i++) {
            n += snprintf(reply + n, size - n, " %u:%u:%u", days[i].hour, days[i].min[R], days[i].min[L]);
        }
        return;
    }
    if (!strcmp(w, "new") && a && (a[0] == 'r' || a[0] == 'l') && !a[1]) {
        int s = a[0] == 'r' ? R : L;
        dirty_prev[s] = side[s].log.n > 0;
        bl_new_battery(&side[s], ten(s));
        dirty[s] = true;
        save_due(true);
        snprintf(reply, size, "ok batlog new %s", a);
        return;
    }
    const int s = w[0] == 'r' ? R : w[0] == 'l' ? L : -1;
    if (s < 0 || (w[1] && strcmp(w + 1, "p"))) {
        snprintf(reply, size, "err batlog");
        return;
    }
    const struct bl_log *l = w[1] ? &side[s].prev : &side[s].log;
    int from = a ? atoi(a) : 0;
    from = CLAMP(from, 0, l->n);
    int n = snprintf(reply, size, "ok batlog %s %u %u %u %d", w, l->n, l->step, l->start, from);
    for (int i = from; i < l->n && i < from + 12 && n < (int)size; i++) {
        n += snprintf(reply + n, size - n, " %u:%u", l->s[i].t, l->s[i].mv);
    }
}
#endif
