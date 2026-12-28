/*
 * Copyright (c) 2020 The ZMK Contributors
 * SPDX-License-Identifier: MIT
 *
 * ZMK 603bc3c の hog.c の送信キュー部分。接続ごとに一列に並べ、
 * 修飾キー、マウスボタン、解放の順番をまたいで追い越させない。
 */
#include <zmk/endpoints.h>

enum report_kind { KEYBOARD_REPORT, CONSUMER_REPORT, MOUSE_REPORT, REPORT_KINDS };

union report_body {
    struct zmk_hid_keyboard_report_body keyboard;
    struct zmk_hid_consumer_report_body consumer;
    struct zmk_hid_mouse_report_body mouse;
};

struct packet {
    union report_body body;
    uint8_t kind;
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
struct report_route {
    struct k_work_delayable work;
    struct bt_conn *conn; /* キューが空になるまで参照を1個保持 */
    struct packet ring[ROUTE_DEPTH];
    uint8_t head, count, failures;
    uint8_t held; /* この接続で最後に通知できた各種の押下状態 */
    uint8_t input; /* この接続に対する最新の入力状態 */
    bool initialized, lost, overflowing, wait_key_up;
};

static struct k_spinlock route_lock;
static struct report_route routes[CONFIG_BT_MAX_CONN];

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
    r->held = r->input = 0;
    r->wait_key_up = false;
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
    r->overflowing = false;
    r->wait_key_up = r->input != 0;
    for (int i = 0; i < ARRAY_SIZE(order); i++) {
        if (r->held & BIT(order[i])) {
            r->ring[r->count++] = (struct packet){.kind = order[i]};
        }
    }
}

static int schedule_route(struct report_route *r, int delay_ms) {
    int rc = k_work_reschedule_for_queue(&hog_work_q, &r->work, K_MSEC(delay_ms));
    k_spinlock_key_t key = k_spin_lock(&route_lock);
    bool expedite = delay_ms && r->lost && r->conn;
    struct bt_conn *drop = NULL;
    if (rc < 0) {
        /* 送信スレッドが停止しているときに接続参照を残さない。 */
        drop = r->conn;
        r->conn = NULL;
        r->count = r->failures = 0;
        r->overflowing = false;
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
        r->count = r->failures = 0;
        r->conn = NULL;
        k_spin_unlock(&route_lock, key);
        bt_conn_unref(conn);
        return;
    }
    struct packet msg = r->ring[r->head];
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
        r->count = r->input = r->held = 0;
        r->overflowing = r->wait_key_up = false;
    } else {
        if (!err) {
            r->held = update_held(r->held, msg.kind, &msg.body);
            r->head = (r->head + 1) % ROUTE_DEPTH;
            r->count--;
            r->failures = 0;
        } else {
            if (r->failures < 4) {
                r->failures++;
            }
            delay = r->failures >= 4 ? 250 : 10;
        }
        if (r->overflowing || r->failures >= 4) {
            recover_releases(r);
        }
    }
    bool more = r->count > 0;
    if (!more) {
        r->conn = NULL;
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
    struct bt_conn *conn = bt_conn_lookup_addr_le(BT_ID_DEFAULT, &addr);
    if (!conn) {
        return -ENOTCONN;
    }
    struct report_route *r = &routes[bt_conn_index(conn)];
    struct bt_conn_info info;
    if (bt_conn_get_info(conn, &info) || info.state != BT_CONN_STATE_CONNECTED) {
        bt_conn_unref(conn);
        return -ENOTCONN;
    }
    k_spinlock_key_t key = k_spin_lock(&route_lock);
    r->input = update_held(r->input, kind, body);
    if (r->wait_key_up || r->count == ROUTE_DEPTH) {
        r->wait_key_up = r->input != 0;
        r->overflowing |= r->count == ROUTE_DEPTH;
        k_spin_unlock(&route_lock, key);
        bt_conn_unref(conn);
        return -ENOBUFS;
    }
    bool first = !r->count;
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
    memcpy(&item->body, body, report_types[kind].size);
    r->count++;
    k_spin_unlock(&route_lock, key);
    if (first) {
        return schedule_route(r, 0);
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
