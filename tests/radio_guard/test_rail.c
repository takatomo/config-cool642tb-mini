/* SPDX-License-Identifier: MIT */
/* Simulated supply, power IRQ, ADC and work queue. Does not access a keyboard. */
#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <stdio.h>
#include <errno.h>

#define __noinit
#define CONFIG_ADC_NRFX_SAADC 1
#define CONFIG_SOC_NRF52840 1
#define CONFIG_ZMK_LOW_PRIORITY_WORK_QUEUE 1
#define CONFIG_ZMK_SPLIT_ROLE_CENTRAL 1
#define BUILD_ASSERT(x) _Static_assert(x, #x)
#define IS_ENABLED(x) (x)
#define SYS_INIT(x,y,z)
#define BIT(n) (1u<<(n))
#define ARG_UNUSED(x) (void)(x)
#define K_MSEC(x) (x)
#define K_WORK_DEFINE(name,handler) struct k_work name={handler}
#define K_TIMER_DEFINE(name,handler,stop) struct k_timer name={handler}
#define DEVICE_DT_GET(node) (&mock_adc)
#define DT_NODELABEL(x) 1
#define ADC_GAIN_1_6 6
#define ADC_REF_INTERNAL 0
#define NRF_SAADC_INPUT_VDD 9
#define ADC_ACQ_TIME(a,b) b
#define NRF_CLOCK_DOMAIN_LFCLK 2
#define NRF_CLOCK_HFCLK_HIGH_ACCURACY 1
#define NRF_CLOCK_LFCLK_XTAL 1
#define CLOCK_POWER_IRQn 0
#define NRF_POWER (&nrf)
#define NRF_CLOCK (&nrf)

struct device { int channel; };
struct adc_sequence { unsigned channels; void *buffer; size_t buffer_size; int resolution; };
struct adc_channel_cfg { int channel_id, gain, reference, input_positive, acquisition_time; };
struct k_work { void (*fn)(struct k_work *); };
struct k_timer { void (*fn)(struct k_timer *); };
struct k_spinlock { int held; };
typedef int k_spinlock_key_t;
typedef int nrf_clock_lfclk_t;
struct hw { unsigned EVENTS_USBDETECTED, EVENTS_USBREMOVED, EVENTS_USBPWRRDY, EVENTS_HFCLKSTARTED; };
static struct hw nrf;
static struct device mock_adc;
static unsigned now, submitted, samples, pending_beat;
static bool block_adc;
static int isr, voltage=3300, hf=1, lf=1, running, irq=1, adc_error, adc_ready=1;
static bool usb=true, flip, return_at_stop;
static int NVIC_GetEnableIRQ(int n) { return irq; }
static int NVIC_GetPendingIRQ(int n) { return 0; }
static int NVIC_GetActive(int n) { return 0; }
static int k_spin_lock(struct k_spinlock *l) { assert(!l->held); l->held=1; return 1; }
static void k_spin_unlock(struct k_spinlock *l, int key) { assert(l->held && key); l->held=0; }
static unsigned k_uptime_get_32(void) { return now; }
static bool device_is_ready(const struct device *dev) { return adc_ready; }
static int adc_channel_setup(const struct device *dev, const struct adc_channel_cfg *cfg) {
    assert(cfg->channel_id==1 && cfg->input_positive==NRF_SAADC_INPUT_VDD);
    assert(cfg->gain==6 && cfg->acquisition_time==40 && cfg->reference==0);
    return 0;
}
static int adc_read(const struct device *dev, const struct adc_sequence *seq) {
    assert(!isr && dev==&mock_adc && seq->channels==BIT(1) && seq->resolution==12);
    assert(seq->buffer_size==sizeof(int16_t));
    if (flip) usb=!usb;
    samples++;
    *(int16_t *)seq->buffer=voltage;
    return adc_error;
}
static int adc_raw_to_millivolts(int ref, int gain, int bits, int32_t *mv) {
    assert(ref==600 && gain==6 && bits==12);
    return 0;
}
static int adc_ref_internal(const struct device *dev) { return 600; }
static int k_work_submit(struct k_work *w) {pending_beat++;return 0;}
static int low_queue;
static int *zmk_workqueue_lowprio_work_q(void) {return &low_queue;}
static int k_work_submit_to_queue(int *q, struct k_work *w) {
    assert(q==&low_queue); submitted++;return 0;
}
static void k_timer_stop(struct k_timer *t) {running=0; if(return_at_stop) usb=true;}
static void k_timer_start(struct k_timer *t,int delay,int period) {running=1;}
static bool nrf_power_usbregstatus_vbusdet_get(struct hw *p) {return usb;}
static bool nrf_clock_hf_is_running(struct hw *p,int source) {return hf;}
static bool nrf_clock_is_running(struct hw *p,int domain,int *src) { *src=lf; return lf>=0; }
static uint32_t crc32_ieee(const uint8_t *p,size_t n) {
    uint32_t v=~0u;
    while (n--) {
        v^=*p++;
        for (int i=0;i<8;i++) v=(v>>1)^((v&1u)?0xedb88320u:0);
    }
    return ~v;
}
#include "rail_trace.c"

static void step(unsigned advance,bool work) {
    assert(running);
    now+=advance;
    isr=1;
    rail_timer.fn(&rail_timer);
    isr=0;
    if (pending_beat && work) {pending_beat=0;heartbeat_work.fn(&heartbeat_work);}
    if (submitted && work && !block_adc) {submitted=0;probe_work.fn(&probe_work);}
    assert(!lock.held);
}
static void restart(void) {
    ready=false; live=(struct rail_sample){0}; prior=live; prior_valid=false;
    serial=0; submitted=0; pending_beat=0; next_read=0; channel_status=-ENODEV;
    baseline=prior_serial=0;
    now=0; rail_boot(4,1,2); assert(!init_rail());
}
static void drop_next(void) {
    usb=true; rail_note('U',0,2,0,usb);
    step(100,true);
    usb=false; step(100,true);
}
int main(void) {
    char line[200];
    rail_boot(1,0,-1);
    init_rail();
    rail_report(true,line,sizeof(line));assert(!strcmp(line,"err radio"));
    step(20,true);
    assert(live.usb_mv==3300 && !live.samples && samples==1);
    step(100,true);
    assert(samples==1);
    voltage=2240;
    usb=false;hf=0;lf=1;
    /* No USB event. Timer alone detects the change. */
    step(100,true);
    assert(live.samples==1 && live.low_mv==2240 && (live.clocks&RAIL_NO_USB));
    voltage=2065; hf=1;
    step(100,true);
    assert(live.samples==2 && live.low_mv==2065 && live.irq_ms==100);
    rail_note('D',1,8,2,false); uint32_t first=live.host;
    rail_note('D',1,19,2,false);assert(live.host==first && first);
    rail_note('S',2,2,0,false);assert(!live.left);
    rail_note('S',2,1,3,false);assert(live.left);
    rail_note('C',0,62,0,false);assert(live.other);
    rail_note('I',2,24,7,false);assert(live.left_interval==24);
    nrf.EVENTS_USBREMOVED=1;
    step(100,false);
    assert(live.work_ms==100 && live.irq_ms==200 && live.power_irq==33);
    adc_error=-EIO;
    step(100,true);
    assert(live.samples==2 && live.adc_error==EIO && live.low_mv==2065);
    adc_error=0;lf=-1;
    assert(rail_lf_source()==-1);
    for(int i=0;i<117;i++) step(100,true);
    assert(!running && live.irq_ms==12000 && live.samples<40);
    uint32_t seq_after=serial;
    now+=24000;
    rail_note('D',2,8,2,false);
    assert(seq_after==serial && live.last_event<12000);
    assert((live.clocks&(RAIL_HF_IDLE|RAIL_HF_SEEN))==(RAIL_HF_IDLE|RAIL_HF_SEEN));
    /* Last commit interrupted. The preceding slot survives a warm reset. */
    saved[serial&1].magic=0;
    restart();assert(prior_valid && prior.host==first && prior.low_mv==2065);
    assert(prior.first_reset==4 && prior.first_streak==1 && prior.fault_plus_one==3);
    assert(prior.restarts==1 && prior.host_ms==100 && prior.left_ms==100);
    rail_meta(true,line,sizeof(line));assert(!strncmp(line,"ok meta 1 ",10));
    rail_report(true,line,sizeof(line));assert(!strncmp(line,"ok rail 1 ",10) && strlen(line)<150);
    uint32_t seq=serial;step(100,true);assert(serial==seq);
    /* A second warm reset without USB cannot replace a useful prior sample. */
    restart();assert(prior_valid && prior.host==first && prior.restarts==2);
    seq=serial;
    step(100,true);usb=true;step(100,true);assert(serial==seq);
    restart();assert(prior_valid && prior.host==first);
    usb=false;
    saved[0].crc^=1; saved[1].crc^=1;restart();assert(!prior_valid);
    usb=true;voltage=3190;step(20,true);
    now=UINT32_MAX-40;usb=false;lf=1;voltage=2470;step(20,true);step(100,true);
    assert(live.irq_ms==100 && live.samples==2);
    flip=true;step(100,true);flip=false;
    assert(usb && live.samples==2);
    rail_note('U',0,2,0,true);assert(live.clocks&RAIL_RETURNED);
    uint32_t safe=live.edge;
    rail_note('D',1,8,2,false);
    assert(live.edge==safe && !live.host && (live.clocks&RAIL_RETURNED));
    voltage=3290;
    drop_next();assert(live.samples==1 && !live.host);
    assert(live.usb_mv==3290);
    /* Reject invalid voltages, do not treat missing ADC as a zero voltage. */
    voltage=0;step(100,true);assert(live.adc_error && live.samples==1);
    return_at_stop=true;step(12000,true);return_at_stop=false;
    assert(running && usb);
    step(20,true);assert(live.clocks&RAIL_RETURNED);
    usb=false;rail_note('U',0,0,0,false);step(20,true);
    assert(live.irq_ms==20 && !(live.clocks&RAIL_RETURNED));
    block_adc=true;unsigned before=samples;
    step(100,true);step(100,true);
    assert(live.work_ms==220 && samples==before && submitted);
    block_adc=false;
    adc_ready=0; restart();step(100,true);
    assert(live.adc_error==ENODEV && live.samples==0);
    usb=true;adc_ready=1;restart();adc_error=-EIO;step(20,true);
    adc_error=0;voltage=3280;step(100,true);
    assert(live.usb_mv==3280 && !live.adc_error);
    rail_report(false,line,3);assert(!line[2]);
    printf("Rail trace OK: VBUS without USB events, no ADC in IRQ, delayed work, 12s limit, "
           "retained records, warm boot, wrap, ADC errors and repeated unplug\n");
    return 0;
}
