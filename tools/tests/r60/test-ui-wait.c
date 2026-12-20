// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "fixtures.h"
#include <sys/types.h>
#define DEVELOPMENT 1
#define ARM64_BOARD_CONFIG_BCM2837 1
#define __improbable(x) (x)
#define MACH64_RCV_TIMEOUT 1
#define MACH64_RCV_SYNC_WAIT 2
#define MACH64_SEND_MSG 4
#define MACH_PORT_VALID(p) ((p)!=0)
#define MACH_MSG_SUCCESS 0
typedef unsigned mach_msg_return_t, mach_msg_timeout_t, mach_port_name_t, mach_msg_option64_t;
typedef int ipc_port_t;
typedef unsigned long long tick_t;
static uint64_t tick, fixture_tid=791, plr_ui_last, plr_ui_tail=2000000;
static uint64_t mach_absolute_time(void){return tick;}
static unsigned proc_selfpid(void){return 40;}
static void absolutetime_to_nanoseconds(uint64_t t,uint64_t *out){*out=t*1000;}
#define thread_tid(t) fixture_tid
static int lookups;
static pid_t ipc_port_get_receiver_task_locked(ipc_port_t p,uintptr_t *task){
    assert(!task);
    lookups++;
    return p;
}
#include "observer.inc"
static void sample(unsigned slot){
    uint64_t out[8]={0};
    plr_ui_ipc_take(slot,fixture_tid,out);
}
int main(void) {
    map=(struct test_map){0x10000,UINT64_C(0x8000000000),false};
    task.map=&map;
    task.mach_header_vm_address=BASE;
    task.task_shared_region_slide=SLIDE;
    regs=(arm_saved_state_t){true,USER_PC,USER_LR};
    stack[0]=USER_PC;
    stack[1]=USER_LR;
    count=2;
    irq=true;
    tick=5000000;
    assert(!plr_ui_ipc_begin(MACH64_RCV_SYNC_WAIT,0,1,3));
    sample(0);
    assert(!plr_ui_ipc_begin(MACH64_RCV_TIMEOUT|MACH64_RCV_SYNC_WAIT,0,1,3));
    assert(!plr_ui_ipc_begin(MACH64_SEND_MSG,0,1,3));
    // Begin inside the interaction. Leave it blocked beyond the initial 2s.
    plr_ui_last=tick;
    assert(plr_ui_ipc_begin(MACH64_RCV_SYNC_WAIT,0,1,3));
    plr_ui_ipc_peer(88);
    tick+=15999; sample(0);
    tick++; sample(0);
    tick+=1; sample(0);
    tick=9499000; sample(0);
    tick=9500000; plr_ui_ipc_end(true,0); plr_ui_wait_drain();
    assert(walks==2);
    // A wait that started in an idle period. A subsequent tap should be
    // able to report its entry registers even if the wait never ends.
    fixture_tid=792; sample(1);
    tick=11000000;
    assert(plr_ui_ipc_begin(MACH64_SEND_MSG,0,3,3));
    plr_ui_ipc_peer(999);
    tick+=60000; sample(1);
    plr_ui_last=tick;
    tick+=16000; sample(1);
    tick+=4200000; sample(1);
    assert(walks==2 && lookups==1);
    // Rebinding to a different thread invalidates the old receive.
    fixture_tid++; sample(1);
    tick+=3000000; sample(1);
    plr_ui_ipc_end(true,0); plr_ui_wait_drain();
    // Non-continuation, unknown port destination, two inaccessible caller cases.
    tick=20000000; plr_ui_last=tick;
    assert(plr_ui_ipc_begin(MACH64_RCV_SYNC_WAIT,0,0,0));
    plr_ui_ipc_peer(-1);
    irq=false; tick+=17000; plr_ui_ipc_end(false,1); plr_ui_wait_drain();
    irq=true;
    tick+=100000;
    count=3; stack[2]=KERNEL_PC;
    assert(plr_ui_ipc_begin(MACH64_SEND_MSG,0,4,4));
    tick+=20000; plr_ui_ipc_end(true,0); plr_ui_wait_drain();
    assert(disable_calls==enable_calls && !faults_off && lookups==2);
    // Short and unrelated waits must not be reported as blocking input.
    tick=30000000;
    assert(plr_ui_ipc_begin(MACH64_SEND_MSG,0,4,4));
    tick+=100000; plr_ui_ipc_end(true,0); plr_ui_wait_drain();
    plr_ui_last=tick;
    assert(plr_ui_ipc_begin(MACH64_SEND_MSG,0,4,4));
    tick+=15999; plr_ui_ipc_end(true,0); plr_ui_wait_drain();
    // Exercise bounded completion storage, then release all records.
    for (unsigned i=0;i<10;i++) {
        assert(plr_ui_ipc_begin(MACH64_RCV_SYNC_WAIT,0,0,0));
        tick+=18000; plr_ui_ipc_end(true,0);
    }
    plr_ui_wait_drain();
    assert(!plr_ui_wait_slots[1].lost);
    return 0;
}
