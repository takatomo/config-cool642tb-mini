/*
 * Copyright (c) 2020 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 *
 * ZMK 603bc3c の hog.c の送信キュー部分。接続ごとに一列に並べ、
 * 修飾キー、マウスボタン、解放の順番をまたいで追い越させない。
 */
#include <zmk/endpoints.h>

/* Zephyr では、切断後も参照が残っている枠がアドレス検索で先に見つかり得る。
 * profile の接続判定・英数・全 HID 送信で、同じ接続済みの PC を探す。 */
struct host_search {
    const bt_addr_le_t *addr;
    struct bt_conn *found;
};

static void match_connected_host(struct bt_conn *conn, void *data) {
    struct host_search *search = data;
    struct bt_conn_info info;
    if (!search->found && !bt_addr_le_cmp(bt_conn_get_dst(conn), search->addr) &&
        !bt_conn_get_info(conn, &info) && info.id == BT_ID_DEFAULT &&
        info.role == BT_CONN_ROLE_PERIPHERAL && info.state == BT_CONN_STATE_CONNECTED) {
        search->found = bt_conn_ref(conn);
    }
}

struct bt_conn *personal_connected_host(const bt_addr_le_t *addr) {
    struct host_search search = {.addr = addr};
    bt_conn_foreach(BT_CONN_TYPE_LE, match_connected_host, &search);
    return search.found;
}

enum report_kind { KEYBOARD_REPORT, CONSUMER_REPORT, MOUSE_REPORT, REPORT_KINDS };

union report_body {
    struct zmk_hid_keyboard_report_body keyboard;
    struct zmk_hid_consumer_report_body consumer;
    struct zmk_hid_mouse_report_body mouse;
};

struct packet {
    union report_body body;
    uint8_t kind, expected_mods, relative;
};

/* GATT の属性は原本の hog.c と同じ。CMake 側でファイルの版を検証する。 */
static const struct {
    uint8_t attr;
    uint8_t size;
} report_types[REPORT_KINDS] = {
    {5, sizeof(struct zmk_hid_keyboard_report_body)},
    {9, sizeof(struct zmk_hid_consumer_report_body)},
    {13, sizeof(struct zmk_hid_mouse_report_body)},
};

#define ROUTE_DEPTH 64
#define ROUTE_RETRIES 4
#define KEYBOARD_BUSY_RETRIES 12
struct report_route {
    struct k_work_delayable work;
    struct bt_conn *conn; /* キューが空になるまで参照を1個保持 */
    struct packet ring[ROUTE_DEPTH];
    uint8_t head, count, failures;
    uint8_t held; /* この接続で最後に通知できた各種の押下状態 */
    uint8_t input; /* この接続に対する最新の入力状態 */
    uint8_t sent_mods, sent_buttons, blocked_buttons;
    uint8_t wait_key_up, recovering; /* report_kind ごとのビット */
    bool initialized, lost, overflowing;
};

static struct k_spinlock route_lock;
static struct report_route routes[CONFIG_BT_MAX_CONN];

static void clear_route_input(struct report_route *r) {
    r->input = r->held = 0;
    r->sent_mods = r->sent_buttons = r->blocked_buttons = 0;
    r->wait_key_up = r->recovering = 0;
    r->overflowing = false;
}

bool personal_keyboard_pending(struct bt_conn *conn) {
    struct report_route *r = &routes[bt_conn_index(conn)];
    k_spinlock_key_t key = k_spin_lock(&route_lock);
    bool busy = r->conn == conn && r->count > 0;
    k_spin_unlock(&route_lock, key);
    return busy;
}

/* 参照を送信中に奪わない。250ms の再試行待ちでも、切断時にすぐ後始末をする。 */
void personal_routes_disconnected(struct bt_conn *conn) {
    struct report_route *r = &routes[bt_conn_index(conn)];
    k_spinlock_key_t key = k_spin_lock(&route_lock);
    bool mine = r->conn == conn;
    r->lost = true;
    clear_route_input(r);
    k_spin_unlock(&route_lock, key);
    if (mine) {
        k_work_reschedule_for_queue(&hog_work_q, &r->work, K_NO_WAIT);
    }
}

static uint8_t update_held(uint8_t mask, uint8_t kind, const void *body) {
    static const union report_body empty;
    bool down = kind == MOUSE_REPORT
                    ? ((const struct zmk_hid_mouse_report_body *)body)->buttons != 0
                    : memcmp(body, &empty, report_types[kind].size) != 0;
    return down ? mask | BIT(kind) : mask & ~BIT(kind);
}

/* 失敗を繰り返した場合や満杯時は古い入力を捨て、実際に送信した押下を解放する。
 * 送信に成功していない修飾キーを前提としたクリックだけを取り出して送らない。 */
static void recover_releases(struct report_route *r) {
    static const uint8_t order[] = {MOUSE_REPORT, KEYBOARD_REPORT, CONSUMER_REPORT};
    r->head = r->count = 0;
    r->failures = 0;
    r->recovering = r->held;
    r->overflowing = false;
    r->wait_key_up = r->input;
    for (int i = 0; i < ARRAY_SIZE(order); i++) {
        if (r->held & BIT(order[i])) {
            r->ring[r->count++] = (struct packet){.kind = order[i]};
        }
    }
}

/* Recover a failed auxiliary channel without discarding unrelated typing.
 * Keep the order of all other packets, including any pending Ctrl release.
 * A failed keyboard notification still uses full recovery so a click can
 * never be sent without its intended modifier. Called under route_lock. */
static void recover_auxiliary(struct report_route *r, uint8_t kind) {
    uint8_t keep = 0;
    for (int i = 0; i < r->count; i++) {
        struct packet *source = &r->ring[(r->head + i) % ROUTE_DEPTH];
        if (source->kind != kind) {
            r->ring[(r->head + keep++) % ROUTE_DEPTH] = *source;
        }
    }
    r->count = keep;
    r->failures = 0;
    r->wait_key_up |= r->input & BIT(kind);
    if (r->held & BIT(kind)) {
        r->recovering |= BIT(kind);
        r->ring[(r->head + r->count++) % ROUTE_DEPTH] = (struct packet){.kind = kind};
    }
}

/* Accumulate only *adjacent* motion when falling behind. Do not change a
 * packet already in flight, the position of a button edge, keyboard or
 * wheel vs. cursor order, or any modifier boundary. Do not clip a sum.
 * Both a movement and an opposed movement can harmlessly add up to zero. */
static uint8_t relative_kind(const struct zmk_hid_mouse_report_body *body) {
    return ((body->d_x || body->d_y) ? 1 : 0) |
           ((body->d_scroll_x || body->d_scroll_y) ? 2 : 0);
}

static bool fits_axis(int32_t v) { return v >= -32767 && v <= 32767; }

static bool merge_motion(struct packet *last, const struct zmk_hid_mouse_report_body *body,
                         uint8_t mods, uint8_t relative) {
    if (!relative || last->kind != MOUSE_REPORT || last->relative != relative ||
        last->expected_mods != mods ||
        last->body.mouse.buttons != body->buttons) {
        return false;
    }
    struct zmk_hid_mouse_report_body *prev = &last->body.mouse;
    int32_t x = prev->d_x + body->d_x;
    int32_t y = prev->d_y + body->d_y;
    int32_t sx = prev->d_scroll_x + body->d_scroll_x;
    int32_t sy = prev->d_scroll_y + body->d_scroll_y;
    if (!fits_axis(x) || !fits_axis(y) || !fits_axis(sx) || !fits_axis(sy)) {
        return false;
    }
    prev->d_x = x;
    prev->d_y = y;
    prev->d_scroll_x = sx;
    prev->d_scroll_y = sy;
    return true;
}

/* Normally leave the first few samples as separate reports. If the queue
 * fills up later, recover that capacity before dropping a single key.
 * The head might be inside bt_gatt_notify_cb; leave it entirely alone.
 * Forward compaction is safe even when the ring wraps. Held under route_lock. */
static void compact_motion(struct report_route *r) {
    uint8_t keep = 1;
    for (int i = 1; i < r->count; i++) {
        struct packet *p = &r->ring[(r->head + i) % ROUTE_DEPTH];
        if (keep > 1 && p->kind == MOUSE_REPORT &&
            merge_motion(&r->ring[(r->head + keep - 1) % ROUTE_DEPTH],
                         &p->body.mouse, p->expected_mods, p->relative)) {
            continue;
        }
        if (keep != i) {
            r->ring[(r->head + keep) % ROUTE_DEPTH] = *p;
        }
        keep++;
    }
    r->count = keep;
}

static int schedule_route(struct report_route *r, int delay_ms) {
    int rc = k_work_reschedule_for_queue(&hog_work_q, &r->work, K_MSEC(delay_ms));
    k_spinlock_key_t key = k_spin_lock(&route_lock);
    /* A new key can arrive between deciding to sleep on a failed mouse
     * release and actually scheduling the retry. Recheck under the lock. */
    bool expedite = delay_ms && r->lost && r->conn;
    if (delay_ms >= 40 && r->recovering && r->conn) {
        for (int i = 0; i < r->count; i++) {
            if (!(r->recovering & BIT(r->ring[(r->head + i) % ROUTE_DEPTH].kind))) {
                expedite = true;
                break;
            }
        }
    }
    struct bt_conn *drop = NULL;
    if (rc < 0) {
        /* 送信スレッドが停止しているときに接続参照を残さない。 */
        drop = r->conn;
        r->conn = NULL;
        r->count = r->failures = 0;
        r->overflowing = false;
        r->recovering = 0;
    }
    k_spin_unlock(&route_lock, key);
    if (drop) {
        bt_conn_unref(drop);
    } else if (expedite) {
        k_work_reschedule_for_queue(&hog_work_q, &r->work, K_NO_WAIT);
    }
    return rc < 0 ? rc : 0;
}

static void flush_reports(struct k_work *work) {
    struct report_route *r = CONTAINER_OF(k_work_delayable_from_work(work), struct report_route, work);
    k_spinlock_key_t key = k_spin_lock(&route_lock);
    struct bt_conn *conn = r->conn;
    if (!conn || !r->count) {
        k_spin_unlock(&route_lock, key);
        return;
    }
    if (r->overflowing) {
        recover_releases(r);
    }
    if (r->lost || !r->count) {
        if (r->lost) {
            clear_route_input(r);
        }
        r->count = r->failures = 0;
        r->conn = NULL;
        k_spin_unlock(&route_lock, key);
        bt_conn_unref(conn);
        return;
    }
    struct packet msg = r->ring[r->head];
    if (msg.kind == MOUSE_REPORT) {
        /* 切断中に修飾キーを押した場合も、クリック単独にはしない。移動や既に
         * 送ったボタンの解放は止めず、抑えたボタンは離すまで再送しない。 */
        uint8_t buttons = msg.body.mouse.buttons;
        r->blocked_buttons &= buttons;
        if (msg.expected_mods != r->sent_mods) {
            r->blocked_buttons |= buttons & ~r->sent_buttons;
        }
        msg.body.mouse.buttons &= ~r->blocked_buttons;
    }
    k_spin_unlock(&route_lock, key);

    struct bt_gatt_notify_params params = {
        .attr = &hog_svc.attrs[report_types[msg.kind].attr],
        .data = &msg.body,
        .len = report_types[msg.kind].size,
    };
    struct bt_conn_info info;
    bool connected = bt_conn_get_info(conn, &info) == 0 && info.state == BT_CONN_STATE_CONNECTED;
    int err = connected ? bt_gatt_notify_cb(conn, &params) : -ENOTCONN;
    if (err == -EPERM && !r->failures) {
        bt_conn_set_security(conn, BT_SECURITY_L2);
    }

    int delay = 0;
    key = k_spin_lock(&route_lock);
    if (r->lost || !connected) {
        r->count = 0;
        clear_route_input(r);
    } else {
        /* 未購読のポインター・メディアで全打鍵を失わない。送信済みの
         * 押下がある間は、解放の再試行を優先する。 */
        bool unsupported = err == -EINVAL && msg.kind != KEYBOARD_REPORT &&
                           !(r->held & BIT(msg.kind));
        /* A busy controller can refuse several consecutive notifications.
         * Preserve the entire keystroke sequence during brief pressure, but
         * never move it to another connection or retry an invalid packet
         * indefinitely. Auxiliary failures still yield to other classes. */
        bool busy_keyboard = msg.kind == KEYBOARD_REPORT && (err == -ENOMEM || err == -EAGAIN);
        uint8_t limit = busy_keyboard ? KEYBOARD_BUSY_RETRIES : ROUTE_RETRIES;
        if (!err || unsupported) {
            if (!err) {
                r->held = update_held(r->held, msg.kind, &msg.body);
                if (msg.kind == KEYBOARD_REPORT) {
                    r->sent_mods = msg.body.keyboard.modifiers;
                } else if (msg.kind == MOUSE_REPORT) {
                    r->sent_buttons = msg.body.mouse.buttons;
                }
            } else if (msg.kind == MOUSE_REPORT) {
                r->blocked_buttons |= msg.body.mouse.buttons;
            }
            r->recovering &= ~BIT(msg.kind);
            r->head = (r->head + 1) % ROUTE_DEPTH;
            r->count--;
            r->failures = 0;
        } else if (r->recovering & BIT(msg.kind)) {
            /* この種類は解放の再試行中。ほかの種類を先送りしない。 */
            if (r->count > 1) {
                r->ring[(r->head + r->count) % ROUTE_DEPTH] = r->ring[r->head];
                r->head = (r->head + 1) % ROUTE_DEPTH;
            }
            delay = r->count == 1 ? 250 : (r->recovering & BIT(r->ring[r->head].kind)) ? 40 : 0;
        } else {
            if (r->failures < limit) {
                r->failures++;
            }
            delay = r->failures >= limit ? 250 : r->failures >= ROUTE_RETRIES ? 30 : 10;
        }
        if (!r->overflowing && r->failures >= limit && msg.kind != KEYBOARD_REPORT) {
            recover_auxiliary(r, msg.kind);
            delay = r->count == 1 && (r->recovering & BIT(r->ring[r->head].kind)) ? 250 : 0;
        } else if (r->overflowing || r->failures >= limit) {
            recover_releases(r);
            if (r->count > 1) {
                delay = 10;
            }
        }
    }
    bool more = r->count > 0;
    if (!more) {
        r->conn = NULL;
        r->recovering = 0;
        r->failures = 0;
    }
    k_spin_unlock(&route_lock, key);
    if (more) {
        schedule_route(r, delay);
    } else {
        bt_conn_unref(conn);
    }
}

static int enqueue_report(uint8_t kind, const void *body) {
    /* active_profile はすでに新しい番号でも、全解放はまだ元の endpoint 宛。 */
    struct zmk_endpoint_instance out = zmk_endpoint_get_selected();
    if (out.transport != ZMK_TRANSPORT_BLE || out.ble.profile_index < 0 ||
        out.ble.profile_index >= ZMK_BLE_PROFILE_COUNT) {
        return -ENOTCONN;
    }
    bt_addr_le_t addr = *zmk_ble_profile_address(out.ble.profile_index);
    if (!bt_addr_le_cmp(&addr, BT_ADDR_LE_ANY)) {
        return -ENOTCONN;
    }
    struct bt_conn *conn = personal_connected_host(&addr);
    if (!conn) {
        return -ENOTCONN;
    }
    struct report_route *r = &routes[bt_conn_index(conn)];
    k_spinlock_key_t key = k_spin_lock(&route_lock);
    if (r->lost && r->count) {
        k_spin_unlock(&route_lock, key);
        bt_conn_unref(conn);
        return -ENOTCONN;
    }
    r->input = update_held(r->input, kind, body);
    if ((r->recovering & (BIT(kind) | BIT(KEYBOARD_REPORT))) || (r->wait_key_up & BIT(kind))) {
        r->wait_key_up = (r->wait_key_up & ~BIT(kind)) | (r->input & BIT(kind));
        k_spin_unlock(&route_lock, key);
        bt_conn_unref(conn);
        return -ENOBUFS;
    }
    uint8_t mods = 0, relative = 0;
    if (kind == MOUSE_REPORT) {
        /* Include physical modifiers even when a new endpoint just cleared the report. */
        mods = zmk_hid_get_keyboard_report()->body.modifiers | zmk_hid_get_explicit_mods();
        relative = relative_kind(body);
        if (!r->overflowing && r->count >= 8 &&
            merge_motion(&r->ring[(r->head + r->count - 1) % ROUTE_DEPTH], body, mods, relative)) {
            k_spin_unlock(&route_lock, key);
            bt_conn_unref(conn);
            return 0;
        }
    }
    if (!r->overflowing && r->count == ROUTE_DEPTH) {
        compact_motion(r);
    }
    if (r->overflowing || r->count == ROUTE_DEPTH) {
        r->overflowing = true;
        k_spin_unlock(&route_lock, key);
        bt_conn_unref(conn);
        return -ENOBUFS;
    }
    bool first = !r->count;
    bool retry_wait = r->recovering != 0;
    if (!r->initialized) {
        k_work_init_delayable(&r->work, flush_reports);
        r->initialized = true;
    }
    if (first) {
        r->conn = conn;
        r->lost = false;
    }
    struct packet *item = &r->ring[(r->head + r->count) % ROUTE_DEPTH];
    item->kind = kind;
    item->expected_mods = mods;
    item->relative = relative;
    memcpy(&item->body, body, report_types[kind].size);
    r->count++;
    k_spin_unlock(&route_lock, key);
    if (first) {
        return schedule_route(r, 0);
    }
    if (retry_wait) {
        /* A new keyboard report needn't wait for a 250 ms mouse retry. */
        k_work_reschedule_for_queue(&hog_work_q, &r->work, K_NO_WAIT);
    }
    bt_conn_unref(conn);
    return 0;
}

int zmk_hog_send_keyboard_report(struct zmk_hid_keyboard_report_body *report) {
    return enqueue_report(KEYBOARD_REPORT, report);
}
int zmk_hog_send_consumer_report(struct zmk_hid_consumer_report_body *report) {
    return enqueue_report(CONSUMER_REPORT, report);
}
int zmk_hog_send_mouse_report(struct zmk_hid_mouse_report_body *report) {
    return enqueue_report(MOUSE_REPORT, report);
}
