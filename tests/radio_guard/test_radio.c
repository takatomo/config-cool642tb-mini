/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <errno.h>

#define __noinit
#define CONFIG_SOC_NRF52840 1
#define CONFIG_ZMK_SPLIT_ROLE_CENTRAL 1
#define IS_ENABLED(x) (x)
#define BUILD_ASSERT(x) _Static_assert(x, #x)
#define MIN(x, y) ((x) < (y) ? (x) : (y))
#define ARRAY_SIZE(x) (sizeof(x)/sizeof((x)[0]))
#define ARG_UNUSED(x) (void)(x)
#define NRF_POWER 1
#define NRF_CLOCK 2
#define NRF_CLOCK_HFCLK_HIGH_ACCURACY 3
#define CLOCK_CONTROL_NRF_SUBSYS_HF 4
#define BT_SECURITY_L2 2
#define BT_CONN_ROLE_PERIPHERAL 1
#define ZMK_EV_EVENT_BUBBLE 0
#define ZMK_SUBSCRIPTION(x, y)
#define ZMK_LISTENER(x, y)
#define SYS_INIT(x,y,z)
#define BT_CONN_CB_DEFINE(name) struct connections name

struct bt_conn { int role, security; };
struct bt_conn_info { int role; };
typedef uint8_t bt_security_t;
enum bt_security_err { SECURITY_OK = 0, SECURITY_ERROR = 1 };
struct connections {
    void (*connected)(struct bt_conn *, uint8_t);
    void (*disconnected)(struct bt_conn *, uint8_t);
    void (*security_changed)(struct bt_conn *, bt_security_t, enum bt_security_err);
    void (*le_param_updated)(struct bt_conn *, uint16_t, uint16_t, uint16_t);
};
struct zmk_usb_conn_state_changed { int conn_state; };
typedef struct zmk_usb_conn_state_changed zmk_event_t;
struct k_spinlock { int held; };
typedef int k_spinlock_key_t;
struct onoff_client { int notify; };
struct onoff_manager { int references; };
static struct onoff_manager manager;
static unsigned ms;
static int scenario, requests, ready, hf, usb, streak, pending;
static struct { int transport; } endpoint = {1};
#define zmk_endpoint_get_selected() endpoint
static unsigned k_uptime_get_32(void) { return ms; }
static int k_spin_lock(struct k_spinlock *p) { assert(!p->held); p->held=1; return 1; }
static void k_spin_unlock(struct k_spinlock *p, int key) {
    assert(p->held && key==1);
    p->held=0;
}
static int nrf_clock_hf_is_running(int dev, int type) {
    assert(dev==NRF_CLOCK && type==NRF_CLOCK_HFCLK_HIGH_ACCURACY);
    return hf;
}
static int nrf_power_usbregstatus_vbusdet_get(int dev) { return usb; }
static int nrf_power_resetreas_get(int dev) { return 128; }
static int nrf_power_gpregret_get(int dev, int idx) { assert(idx==1); return streak; }
static struct onoff_manager *z_nrf_clock_control_get_onoff(int d) {
    assert(d==CLOCK_CONTROL_NRF_SUBSYS_HF);
    return scenario==2 ? NULL : &manager;
}
static void sys_notify_init_spinwait(int *n) { *n=9; }
static int onoff_request(struct onoff_manager *m, struct onoff_client *c) {
    assert(m==&manager && c->notify==9 && ++requests==1);
    if (scenario==3) return -EBUSY;
    m->references++;
    if (scenario==0) pending=1;
    else { ready=scenario==4 ? -EIO : 0; hf=!ready; }
    return 1;
}
static int sys_notify_fetch_result(const int *n, int *v) {
    assert(*n==9);
    if (pending) return -EAGAIN;
    *v=ready;
    return 0;
}
static int bt_conn_get_info(const struct bt_conn *c, struct bt_conn_info *i) {
    i->role=c->role;
    return c->role<0 ? -EINVAL : 0;
}
static int bt_conn_get_security(const struct bt_conn *c) { return c->security; }
static const zmk_event_t *as_zmk_usb_conn_state_changed(const zmk_event_t *e) { return e; }

#include "radio_guard.c"

static char reply[200];
static const char *read_radio(const char *cmd) {
    radio_guard_read(cmd, reply, sizeof(reply));
    assert(!history_lock.held && strlen(reply) < 199);
    return reply;
}
int main(int argc, char **argv) {
    assert(argc==2);
    scenario=atoi(argv[1]);
    usb=(scenario==0);
    streak=scenario==1 || scenario==5 ? 0xa2 : 0;
    radio_fault_word=RADIO_FAULT_ENCODE(4);
    if (scenario==5) radio_fault_word^=0x100;
    assert(radio_init()==0);
    assert(requests==(scenario==2 ? 0 : 1));
    assert(boot_streak==(streak ? 2 : 0));
    assert(prior_fault==(scenario==1 ? 4 : -1));
    assert(!strcmp(read_radio("radio first"),"err radio"));
    int ack, result, active, bus;
    assert(sscanf(read_radio("radio"),"ok radio 1 %d %d %d %d",&ack,&result,&active,&bus)==4);
    assert(bus==usb && active==hf);
    if (scenario==2 || scenario==3 || scenario==4) {
        assert(result==(scenario==2 ? -ENODEV : (scenario==3 ? -EBUSY : -EIO)));
        return 0;
    }
    assert(result==(pending ? -EAGAIN : 0));
    hf=1; pending=0;
    assert(sscanf(read_radio("radio"),"ok radio 1 %d %d %d %d",&ack,&result,&active,&bus)==4);
    assert(!result && active==1);
    struct bt_conn host={1,2}, left={0,2}, other={-1,0};
    on_connect(&host,0);
    on_security(&host,2,SECURITY_OK);
    ms=10; usb=0;
    zmk_event_t state={0};
    assert(!on_usb(&state));
    assert(!strcmp(read_radio("radio 0"),"ok radio event 10 U 0 0 0 0 1"));
    on_disconnect(&left,8);
    assert(!strcmp(read_radio("radio 0"),"ok radio event 10 D 2 8 2 0 1"));
    on_connect(&other,62);
    on_security(&host,2,SECURITY_OK);
    assert(!strcmp(read_radio("radio first"),"err radio"));
    ms=110;
    on_disconnect(&host,8);
    assert(!strcmp(read_radio("radio first"),"ok radio event 110 D 1 8 2 0 1"));
    on_connect(&host,62);
    on_security(&host,1,SECURITY_ERROR);
    usb=1;
    for (ms=200;ms<240;ms++) on_interval(&left,24,300,400);
    assert(count==16 && requests==1 && manager.references==1);
    assert(!strcmp(read_radio("radio first"),"ok radio event 110 D 1 8 2 0 1"));
    assert(!strcmp(read_radio("radio 0"),"ok radio event 239 I 2 24 255 1 1"));
    assert(!strcmp(read_radio("radio f"),"ok radio event 224 I 2 24 255 1 1"));
    const char *invalid[]={"radio -1","radio ","radio g","radio 10","radio FIRST","radio -","x"};
    for (unsigned i=0;i<ARRAY_SIZE(invalid);i++) assert(!strcmp(read_radio(invalid[i]),"err radio"));
    char tiny[3]={'x','x','x'};
    radio_guard_read("radio",tiny,sizeof(tiny));
    assert(tiny[2]==0);
    return 0;
}
