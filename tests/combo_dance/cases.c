/* SPDX-License-Identifier: MIT */
/* Linked ZMK listener order. Capture generated usages only, never real input. */
static int downs[10],ups[10],nd,nu,passed,released,steps;
static const struct zmk_behavior_binding codes[]={{"key_press",ENGLISH,0},{"key_press",KANA,0}};
static const struct behavior_tap_dance_config jk={TERM,2,codes};
static const struct device dance_device={&jk};
static int zmk_behavior_invoke_binding(const struct zmk_behavior_binding *b,
                                      struct zmk_behavior_binding_event e,bool down) {
    if(!strcmp(b->behavior_dev,"lang_jk_tap")) {
        struct zmk_behavior_binding binding=*b;
        assert(e.position==COMBO_VIRTUAL_POSITION(0));
        return down?on_tap_dance_binding_pressed(&binding,e):on_tap_dance_binding_released(&binding,e);
    }
    assert(!strcmp(b->behavior_dev,"key_press"));
    assert(b->param1==ENGLISH || b->param1==KANA);
    assert(nd<10 && nu<10);
    if(down) downs[nd++]=b->param1; else ups[nu++]=b->param1;
    return 0;
}
static void resume_after_combo(zmk_event_t ev) {
    if(COMBO_FIRST) tap_dance_position_state_changed_listener(&ev);
    if(ev.state) passed++; else released++;
}
static void replay(zmk_event_t ev) {
    if(!COMBO_FIRST) tap_dance_position_state_changed_listener(&ev);
    if(combo_listener(&ev)==ZMK_EV_EVENT_BUBBLE) resume_after_combo(ev);
}
static void tick(int64_t t) {
    assert(t>=now);
    for(;;) {
        struct k_work_delayable *next=timeout_task.due>=0?&timeout_task:NULL;
        for(int i=0;i<ZMK_BHV_TAP_DANCE_MAX_HELD;i++){
            struct k_work_delayable *timer=&active_tap_dances[i].release_timer;
            if(timer->due>=0 && (!next || timer->due<next->due))next=timer;
        }
        if(!next || next->due>t) break;
        assert(next->due>=now);now=next->due;next->due=-1;next->fn(&next->work);
    }
    now=t;
}
static void key(int64_t t,int pos,bool down){
    tick(t);replay((zmk_event_t){pos,t,down});
}
static void chord(int64_t t,int order,int gap,int up_order){
    key(t,18+order,true);key(t+gap,19-order,true);
    key(t+gap+15,18+up_order,false);key(t+gap+25,19-up_order,false);
}
static int64_t start(int l) {
    tick(now+500);assert(idle());
    for(int i=0;i<ZMK_BHV_TAP_DANCE_MAX_HELD;i++)
        assert(active_tap_dances[i].position==ZMK_BHV_TAP_DANCE_POSITION_FREE);
    layer=l;nd=nu=passed=released=0;steps++;return now+1;
}
static void finish(int count,int usage,int raw){
    tick(now+500);
    assert(nd==count && nu==count && passed==raw && released==raw && idle());
    for(int i=0;i<count;i++)assert(downs[i]==usage && ups[i]==usage);
}
int main(void){
    assert(combo_rt_init()==0 && combo_count==18);
    assert(behavior_tap_dance_init(NULL)==0);
    int64_t t=start(0);chord(t,0,10,0);chord(t+125,0,10,0);
    tick(t+500);
    printf("J+K twice at 0/125 ms, 10 ms skew ->");
    for(int i=0;i<nd;i++)printf(" %s",downs[i]==KANA?"LANG1":"LANG2");
    puts("");fflush(stdout);
    finish(COMBO_FIRST?1:2,COMBO_FIRST?KANA:ENGLISH,0);
    for(int l=0;l<2;l++)for(int a=0;a<2;a++)for(int b=0;b<2;b++)
    for(int r=0;r<2;r++)for(int s=0;s<2;s++)for(int gap=0;gap<=49;gap+=7){
        t=start(l);chord(t,a,gap,r);finish(1,ENGLISH,0);
        for(int delta=100;delta+gap<TERM;delta+=11){
            t=start(l);chord(t,a,gap,r);chord(t+delta,b,gap,s);
            finish(COMBO_FIRST?1:2,COMBO_FIRST?KANA:ENGLISH,0);
        }
        t=start(l);chord(t,a,gap,r);chord(t+TERM+20,b,gap,s);finish(2,ENGLISH,0);
        t=start(l);chord(t,a,55,r);finish(0,0,2);
        t=start(l);chord(t,a,gap,r);key(t+100,1,true);key(t+130,1,false);finish(1,ENGLISH,1);
    }
    for(int l=2;l<=5;l++){
        t=start(l);chord(t,0,10,0);chord(t+125,1,8,1);finish(0,0,4);
    }
    t=start(0);chord(t,0,10,0);chord(t+188,1,10,1);
    finish(COMBO_FIRST?1:2,COMBO_FIRST?KANA:ENGLISH,0);
    t=start(0);chord(t,0,10,0);chord(t+194,1,10,1);finish(2,ENGLISH,0);
    printf("Verified %d cases, Mac and Windows, both key orders, release order, timeouts and other layers.\n",steps);
    return 0;
}
