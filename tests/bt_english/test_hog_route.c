/* SPDX-License-Identifier: MIT */
#include "mock.h"

#define CONFIG_ZMK_POINTING 1
#include <stddef.h>
#define CONFIG_ZMK_BLE_KEYBOARD_REPORT_QUEUE_SIZE 20
#define CONFIG_ZMK_BLE_MOUSE_REPORT_QUEUE_SIZE 20
#define CONFIG_ZMK_BLE_CONSUMER_REPORT_QUEUE_SIZE 5
#define CONTAINER_OF(ptr,type,member) ((type*)((char*)(ptr)-offsetof(type,member)))
#define k_work_delayable_from_work(w) CONTAINER_OF(w,struct k_work_delayable,work)
#define k_work_init_delayable(w,f) ((w)->handler=(f))
#define BT_ID_DEFAULT 0
#define BT_CONN_TYPE_LE 1
#define BT_CONN_ROLE_PERIPHERAL 1
#define BT_ADDR_LE_ANY (&empty_address)

typedef int bt_addr_le_t;
static const int empty_address = -1;
static int addresses[] = {0, 1, 2, 3, 4};
static struct { struct bt_gatt_attr attrs[14]; } hog_svc;
static struct k_work_q hog_work_q;
struct zmk_hid_consumer_report_body { uint16_t key; };
struct zmk_hid_mouse_report_body {
    uint8_t buttons;
    int16_t d_x, d_y, d_scroll_y, d_scroll_x;
} __attribute__((packed));
struct zmk_hid_keyboard_report { struct zmk_hid_keyboard_report_body body; };
static struct zmk_hid_keyboard_report physical;
static uint8_t explicit_mods;
static struct zmk_hid_keyboard_report *zmk_hid_get_keyboard_report(void) { return &physical; }
static uint8_t zmk_hid_get_explicit_mods(void) { return explicit_mods; }
static int send_err, unsupported_attr;
static int delivered[256], attribute[256], value[256], count;
static bt_addr_le_t *zmk_ble_profile_address(int n) { return &addresses[n]; }
static int bt_addr_le_cmp(const int *a, const int *b) { return *a - *b; }
static void bt_conn_foreach(int type, void (*visit)(struct bt_conn *, void *), void *data) {
    assert(type==BT_CONN_TYPE_LE);
    for(int i=0;i<CONFIG_BT_MAX_CONN;i++) {
        if (peers[i].state || peers[i].refs>1) {
            visit(bt_conn_ref(&peers[i]),data);
            bt_conn_unref(&peers[i]);
        }
    }
}
static int bt_gatt_notify_cb(struct bt_conn *c, struct bt_gatt_notify_params *p) {
    if (unsupported_attr && p->attr==&hog_svc.attrs[unsupported_attr]) return -EINVAL;
    if (send_err || !c->state) { return send_err ? send_err : -ENOTCONN; }
    assert(count < 256 && !spin_depth);
    delivered[count] = c->index;
    attribute[count] = p->attr - hog_svc.attrs;
    assert(p->len == (attribute[count] == 5 ? sizeof(struct zmk_hid_keyboard_report_body)
                          : attribute[count] == 9 ? sizeof(struct zmk_hid_consumer_report_body)
                                                  : sizeof(struct zmk_hid_mouse_report_body)));
    value[count++] = ((const uint8_t *)p->data)[0];
    return 0;
}

#include "../../src/hog_route.inc"

static void released(void) {
    for (int i=0; i<CONFIG_BT_MAX_CONN; i++) { assert(peers[i].refs==1); }
}

static void pump(int index) {
    struct report_route *r=&routes[index];
    assert(r->count && r->work.handler);
    r->work.handler(&r->work.work);
}

static void drain(int index) {
    int n=0;
    while (routes[index].count) { assert(++n<=ROUTE_DEPTH); pump(index); }
}

static void enqueue(int kind,int flags) {
    struct zmk_hid_keyboard_report_body kb={.modifiers=flags};
    struct zmk_hid_consumer_report_body media={.key=flags};
    struct zmk_hid_mouse_report_body mouse={.buttons=flags};
    if(kind==0) physical.body.modifiers=explicit_mods=flags;
    int err=kind==0?zmk_hog_send_keyboard_report(&kb)
                   :kind==1?zmk_hog_send_consumer_report(&media):zmk_hog_send_mouse_report(&mouse);
    assert(err==0);
}

int main(void){
    for (int i=0; i<CONFIG_BT_MAX_CONN; i++) {
        peers[i]=(struct bt_conn){.refs=1, .state=1, .index=i, .profile=i, .role=BT_CONN_ROLE_PERIPHERAL};
    }
    selected_transport=ZMK_TRANSPORT_BLE;
    selected_profile=0;
    enqueue(0,3);enqueue(2,7);enqueue(1,99);
    active_profile=3; // 変更処理中。ここでは旧 endpoint に全解放する
    enqueue(2,0);enqueue(0,0);enqueue(1,0);
    selected_profile=3;
    assert(personal_keyboard_pending(&peers[0]));
    drain(0);
    assert(!personal_keyboard_pending(&peers[0]));
    assert(count==6 && value[0]==3 && value[1]==7 && value[2]==99);
    for (int i=0;i<6;i++) { assert(delivered[i]==0); if(i>=3)assert(!value[i]); }
    released();

    // 別のPCへの入力が64件滞留しても、最初のPCに送る全解放を消さない。
    selected_profile=1;
    enqueue(0,1);drain(1);enqueue(0,0);
    send_err=-ENOMEM;pump(1);
    assert(count==7 && scheduled_delay==10);
    send_err=0;
    selected_profile=2;
    enqueue(2,1);drain(2);
    for(int i=0;i<ROUTE_DEPTH;i++)enqueue(0,i+1);
    struct zmk_hid_keyboard_report_body kb={0};
    struct zmk_hid_mouse_report_body mouse={0};
    assert(zmk_hog_send_keyboard_report(&kb)==-ENOBUFS);
    assert(zmk_hog_send_mouse_report(&mouse)==-ENOBUFS);
    drain(2);assert(delivered[8]==2 && attribute[8]==13 && value[8]==0);
    selected_profile=1;
    enqueue(0,4);enqueue(0,0);drain(1);
    assert(count==12 && delivered[9]==1 && value[9]==0 && value[10]==4 && value[11]==0);
    released();

    // キーボードに先行入力があるときも、Ctrl/Alt → クリック → 解放の順を守る。
    for(int mod=1;mod<=4;mod+=3){
        count=0;enqueue(0,2);enqueue(0,0);enqueue(0,mod);enqueue(2,1);enqueue(2,0);enqueue(0,0);
        pump(1);pump(1);
        send_err=-ENOMEM;pump(1);pump(1);assert(count==2);
        send_err=0;drain(1);
        assert(count==6 && value[2]==mod && value[3]==1 && value[4]==0 && value[5]==0);
        assert(attribute[2]==5 && attribute[3]==13 && attribute[4]==13 && attribute[5]==5);
        count=0;enqueue(0,mod);enqueue(2,1);enqueue(2,0);enqueue(0,0);
        send_err=-EPERM;drain(1);send_err=0;
        assert(!count && !routes[1].held); // 修飾キーの通知が失敗し続けても単独クリックを出さない
    }
    released();

    // 通知に失敗し続けても、成功した押下の解放は保持する。
    for(int kind=0;kind<3;kind++){
        selected_profile=3;count=0;enqueue(kind,1);drain(3);enqueue(kind,0);
        send_err=-ENOMEM;
        for(int i=0;i<KEYBOARD_BUSY_RETRIES+2;i++)pump(3);
        assert(routes[3].count==1 && scheduled_delay==250);
        send_err=0;drain(3);
        assert(count==2 && value[1]==0 && delivered[1]==3);
        released();

        // 再試行を待つ途中で切断し、同一アドレスの別接続枠に接続。
        count=0;enqueue(kind,1);drain(3);enqueue(kind,0);
        send_err=-ENOMEM;
        for(int i=0;i<(kind==0 ? KEYBOARD_BUSY_RETRIES : ROUTE_RETRIES);i++)pump(3);
        assert(scheduled_delay==250);
        peers[3].state=0;
        personal_routes_disconnected(&peers[3]);
        assert(scheduled_delay==0);
        assert(zmk_hog_send_keyboard_report(&kb)==-ENOTCONN);
        peers[5].profile=3;
        peers[5].id=1;
        assert(zmk_hog_send_keyboard_report(&kb)==-ENOTCONN);
        peers[5].id=0;peers[5].role=0; // 左手との接続には送らない
        assert(zmk_hog_send_keyboard_report(&kb)==-ENOTCONN);
        peers[5].role=BT_CONN_ROLE_PERIPHERAL;
        int mod=kind==0 ? 1 : 4;
        enqueue(0,mod); // 古い接続の参照が残る間に新しい枠へ修飾キーを送る
        assert(routes[5].count==1 && routes[3].count==1);
        send_err=0;drain(3);assert(count==1 && peers[3].refs==1);
        enqueue(2,1);enqueue(2,0);enqueue(0,0);drain(5);
        assert(count==5 && attribute[1]==5 && value[1]==mod && attribute[2]==13 && value[2]==1);
        for(int i=1;i<5;i++)assert(delivered[i]==5);
        assert(value[3]==0 && value[4]==0);
        personal_routes_disconnected(&peers[5]);
        peers[3].state=1;peers[5].profile=5;
        released();
    }
    // 押下が無線切断中に起こったとき。押したままのボタンを後で復活させない。
    for (int mod=1;mod<=128;mod<<=1) {
        count=0;peers[3].state=0;personal_routes_disconnected(&peers[3]);
        physical.body.modifiers=explicit_mods=mod;
        assert(zmk_hog_send_keyboard_report(&physical.body)==-ENOTCONN);
        peers[3].state=1;
        physical.body.modifiers=0; // ZMK が接続時に report を消しても保持は残る
        enqueue(2,1);enqueue(0,0);enqueue(2,1);enqueue(2,0);enqueue(2,1);enqueue(2,0);
        drain(3);assert(count==6);
        for(int i=0;i<6;i++)assert(value[i]==(i==4));
        count=0;
        enqueue(0,mod);enqueue(2,1);enqueue(0,0);enqueue(2,1);enqueue(2,0);
        drain(3);assert(count==5 && value[1]==1 && value[3]==1 && !value[4]);
        assert(!routes[3].held);
    }
    // マウス・メディアのみ未購読でも、保持中の修飾キーと後続の打鍵は守る。
    for(int kind=1;kind<=2;kind++){
        count=0;unsupported_attr=kind==1 ? 9 : 13;
        enqueue(0,1);enqueue(kind,1);enqueue(kind,0);enqueue(0,3);enqueue(0,0);drain(3);
        assert(count==3 && value[0]==1 && value[1]==3 && value[2]==0);
        unsupported_attr=0;
        enqueue(kind,1);drain(3);
        unsupported_attr=kind==1 ? 9 : 13;
        enqueue(kind,0);for(int i=0;i<5;i++)pump(3);
        assert(routes[3].held==BIT(kind) && routes[3].count==1);
        unsupported_attr=0;drain(3);assert(count==5 && value[4]==0);
        released();
    }
    // 1種類だけの解放に繰り返し失敗しても、ほかの2種類の解放は止めない。
    for (int failed=0; failed<3; failed++) {
        const int attributes[] = {5, 9, 13};
        for (int mod=1; mod<=4; mod+=3) {
            count=0;
            enqueue(0,mod); enqueue(2,1); enqueue(1,1); drain(3);
            assert(count==3 && routes[3].held==7);
            unsupported_attr=attributes[failed];
            enqueue(failed,0);
            for (int j=0; j<3; j++) if (j!=failed) enqueue(j,0);
            for (int j=0; j<18; j++) pump(3);
            assert(count==5 && !value[3] && !value[4]);
            assert(routes[3].held==BIT(failed) && routes[3].count==1 && routes[3].recovering);
            if (failed==0) {
                assert(zmk_hog_send_keyboard_report(&kb)==-ENOBUFS);
            } else {
                enqueue(0,mod);enqueue(0,0);
                assert(!scheduled_delay);
                for (int j=0;j<4;j++)pump(3);
                assert(count==7 && value[5]==mod && !value[6]);
                assert(routes[3].held==BIT(failed) && routes[3].count==1);
            }
            int before=count;
            unsupported_attr=0;
            drain(3);
            assert(count==before+1 && !value[before] && attribute[before]==attributes[failed]);
            assert(!routes[3].held && !routes[3].recovering && !routes[3].wait_key_up);
            enqueue(0,mod); enqueue(0,0); drain(3);
            assert(count==before+3 && value[before+1]==mod && !value[before+2]);
            released();
        }
    }
    // マウス解除が停滞している間、待ち行列に入っていたキーとその後の入力を保つ。
    for (int aux=1;aux<=2;aux++) {
        count=0;enqueue(0,1);enqueue(aux,1);drain(3);
        unsupported_attr=aux==1?9:13;
        enqueue(aux,0);enqueue(0,0);enqueue(0,4);enqueue(0,0);
        for(int j=0;j<9;j++)pump(3);
        assert(count==5 && !value[2] && value[3]==4 && !value[4]);
        enqueue(0,2);enqueue(0,0);
        assert(!scheduled_delay);
        // 模擬的に、直前の処理が遅れて再試行を予約。
        schedule_route(&routes[3],250);
        assert(!scheduled_delay);
        for(int j=0;j<5;j++)pump(3);
        assert(count==7 && value[5]==2 && !value[6] && scheduled_delay==250);
        unsupported_attr=0;drain(3);assert(count==8 && !value[7]);
        released();
    }
    // 通常の動きは統合せず、滞留時にもボタン、修飾、ホイール、16bitの境を越えない。
    {
        count=0;
        struct report_route *r=&routes[3];
        struct zmk_hid_mouse_report_body m={.d_x=1,.d_y=-1};
        for(int j=0;j<8;j++)assert(!zmk_hog_send_mouse_report(&m));
        assert(r->count==8);
        for(int j=0;j<100;j++)assert(!zmk_hog_send_mouse_report(&m));
        assert(r->count==8 && r->ring[r->head].body.mouse.d_x==1);
        struct zmk_hid_mouse_report_body *p=&r->ring[(r->head+7)%ROUTE_DEPTH].body.mouse;
        assert(p->d_x==101 && p->d_y==-101);
        m.d_x=32666;m.d_y=-32666;
        assert(!zmk_hog_send_mouse_report(&m) && p->d_x==32767 && p->d_y==-32767);
        assert(!zmk_hog_send_mouse_report(&m) && r->count==9);
        m.d_x=m.d_y=0;m.d_scroll_x=10;m.d_scroll_y=-20;
        assert(!zmk_hog_send_mouse_report(&m) && r->count==10);
        assert(!zmk_hog_send_mouse_report(&m) && r->count==10);
        assert(r->ring[(r->head+9)%ROUTE_DEPTH].body.mouse.d_scroll_y==-40);
        m.buttons=1;
        assert(!zmk_hog_send_mouse_report(&m) && r->count==11);
        explicit_mods=1;
        assert(!zmk_hog_send_mouse_report(&m) && r->count==12);
        explicit_mods=0;enqueue(2,0);enqueue(0,0);
        assert(!zmk_hog_send_mouse_report(&m) && r->count==15);
        enqueue(2,0);drain(3);
        assert(!r->held && count==16);released();
    }
    // Short keyboard resource pressure must not discard the held modifier.
    for (int code=0;code<2;code++) {
        for (int n=4;n<KEYBOARD_BUSY_RETRIES;n++) {
            count=0;enqueue(0,2);enqueue(0,3);enqueue(0,2);
            send_err=code ? -EAGAIN : -ENOMEM;
            for(int i=0;i<n;i++)pump(3);
            assert(routes[3].count==3 && scheduled_delay==30);
            send_err=0;enqueue(0,6);enqueue(0,2);enqueue(0,0);drain(3);
            assert(count==6 && value[0]==2 && value[1]==3 && value[2]==2 &&
                   value[3]==6 && value[4]==2 && value[5]==0);
            released();
        }
    }
    // Near saturation compact the first buffered motion too, at every wrap.
    for(int head=0;head<ROUTE_DEPTH;head++) {
        struct report_route *r=&routes[3];
        assert(!r->count && !r->held);
        count=0;r->head=head;
        struct zmk_hid_mouse_report_body m={.d_x=1,.d_y=-2};
        for(int j=0;j<8;j++)assert(!zmk_hog_send_mouse_report(&m));
        for(int j=0;j<26;j++){enqueue(0,4);enqueue(0,0);}
        enqueue(0,2);enqueue(0,3);enqueue(0,2);enqueue(0,6);
        assert(r->count==64);
        enqueue(0,2);enqueue(0,0);
        assert(r->count==60 && r->head==head && r->ring[head].body.mouse.d_x==1);
        struct packet *p=&r->ring[(head+1)%ROUTE_DEPTH];
        assert(p->body.mouse.d_x==7 && p->body.mouse.d_y==-14);
        drain(3);
        assert(count==60 && !r->held && !r->wait_key_up);
        assert(attribute[0]==13 && attribute[1]==13);
        for (int j=2;j<54;j++)assert(attribute[j]==5 && value[j]==(j%2 ? 0 : 4));
        assert(value[54]==2 && value[55]==3 && value[56]==2 &&
               value[57]==6 && value[58]==2 && value[59]==0);
        released();
    }
    assert(security_calls==2);
    selected_transport=ZMK_TRANSPORT_USB;
    assert(zmk_hog_send_keyboard_report(&kb)==-ENOTCONN);
    selected_transport=ZMK_TRANSPORT_BLE;
    addresses[3]=-1;
    assert(zmk_hog_send_keyboard_report(&kb)==-ENOTCONN);
    released();
    puts("接続別送信・解放順序・満杯・Ctrl/Altクリック・再試行・切断後の別枠再接続が合格しました");
}
