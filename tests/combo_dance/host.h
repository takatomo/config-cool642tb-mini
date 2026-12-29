/* SPDX-License-Identifier: MIT */
/* Zephyr shims: deterministic wall time, layout layer and binding injection. */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <limits.h>
#include <assert.h>
#include <string.h>
#include <errno.h>
#include <stdio.h>
#include "combo_rt.h"
#define ZMK_KEYMAP_LEN 43
#define MIN(a,b) ((a)<(b)?(a):(b))
#define ARRAY_SIZE(a) (sizeof(a)/sizeof(a[0]))
#define BIT(i) (1U<<(i))
#define IS_ENABLED(x) x
#define CONFIG_SETTINGS 0
#define CONFIG_ZMK_SPLIT 1
#define ZMK_POSITION_STATE_CHANGE_SOURCE_LOCAL 255
#define BUILD_ASSERT(x,msg) _Static_assert(x,msg)
#define LOG_DBG(...)
#define LOG_ERR(...)
#define LOG_INF(...)
#define LOG_WRN(...)
#define K_MSEC(x) (x)
#define K_NO_WAIT 0
#define k_sched_lock() do {} while(0)
#define k_sched_unlock() do {} while(0)
#define ZMK_EV_EVENT_BUBBLE 0
#define ZMK_EV_EVENT_CAPTURED 1
#define ZMK_EV_EVENT_HANDLED 2
#define ZMK_BEHAVIOR_OPAQUE 0
#define ZMK_VIRTUAL_KEY_POSITION_COMBO(i) (43+1+(i))
#define ZMK_EVENT_RELEASE(ev) resume_after_combo((ev).data)
#define ZMK_EVENT_RAISE(ev) replay((ev).data)
#define ZMK_LISTENER(...)
#define ZMK_SUBSCRIPTION(...)
#define SETTINGS_STATIC_HANDLER_DEFINE(...)
#define SYS_INIT(...)
struct zmk_behavior_binding {const char *behavior_dev; uint32_t param1,param2;};
struct zmk_behavior_binding_event {uint32_t position;int64_t timestamp;uint8_t source;};
struct zmk_position_state_changed {uint32_t position;int64_t timestamp;bool state;};
typedef struct zmk_position_state_changed zmk_event_t;
struct zmk_position_state_changed_event {zmk_event_t data;};
struct zmk_keycode_state_changed {int state,usage_page,keycode;int64_t timestamp;};
#define as_zmk_position_state_changed(e) ((zmk_event_t*)(e))
#define as_zmk_keycode_state_changed(e) NULL
#define copy_raised_zmk_position_state_changed(e) ((struct zmk_position_state_changed_event){*(e)})
#define is_mod(a,b) 0
struct device {const void *config;};
struct k_work {int dummy;};
struct k_work_delayable {struct k_work work; void (*fn)(struct k_work*); int64_t due;};
static int64_t now;
static int layer;
static int k_work_cancel_delayable(struct k_work_delayable *t){t->due=-1;return 0;}
static int k_work_reschedule(struct k_work_delayable *t,int64_t delay){t->due=now+delay;return 1;}
static int k_work_schedule(struct k_work_delayable *t,int64_t delay){
    return t->due<0?k_work_reschedule(t,delay):0;
}
static int64_t k_uptime_get(void){return now;}
#define K_WORK_DELAYABLE_DEFINE(n,f) struct k_work_delayable n={.fn=f,.due=-1}
#define k_work_init_delayable(a,b) (*(a)=(struct k_work_delayable){.fn=b,.due=-1})
#define CONTAINER_OF(ptr,t,m) ((t*)((char*)(ptr)-offsetof(t,m)))
#define k_work_delayable_from_work(p) CONTAINER_OF(p,struct k_work_delayable,work)
#define zmk_keymap_highest_layer_active() (layer)
static const struct device dance_device;
#define zmk_behavior_get_binding(x) (&dance_device)
static void replay(zmk_event_t ev);
static void resume_after_combo(zmk_event_t ev);
static int zmk_behavior_invoke_binding(const struct zmk_behavior_binding *b,
                                      struct zmk_behavior_binding_event e,bool down);
