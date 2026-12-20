// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host-only synthetic XNU environment for test-ui-lag.py.
#include <assert.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#define DEVELOPMENT 1
#define ARM64_BOARD_CONFIG_BCM2837 1
#define __improbable(x) (x)
#define NSEC_PER_MSEC 1000000ULL
#define TH_WAIT 1
#define TH_SUSP 2
#define TH_RUN 4
#define TH_TERMINATE 16
#define TH_TERMINATE2 32
#define TH_WAKING 256
#define PROCESSOR_NULL 0
#define THREAD_NULL NULL
#define TASK_POLICY_ROLE 1
#define TASK_FOREGROUND_APPLICATION 1
#define THREAD_CALL_OPTIONS_ONCE 1
#define THREAD_CALL_PRIORITY_USER 2
#define MACH_PORT_VALID(x) ((x) && (x) != UINT32_MAX)
#define MACH64_RCV_SYNC_WAIT 1
#define MACH64_SEND_MSG 2
#define MACH64_RCV_TIMEOUT 4
#define MACH_MSG_SUCCESS 0
typedef int spl_t, mach_msg_return_t;
typedef uint32_t mach_msg_timeout_t, mach_port_name_t;
typedef uint64_t mach_msg_option64_t;
typedef struct synthetic {
    int pid, state, runq, fg;
    uint32_t c_switch, block_hint;
    uint64_t tid, cpu, last_made_runnable_time, last_run_time;
} *thread_t, *proc_t, *task_t;
typedef void *thread_call_param_t;
typedef void (*thread_call_t)(thread_call_param_t, thread_call_param_t);
static struct synthetic jobs[4];
static thread_t current;
static uint64_t now, deadline;
static unsigned procs, threads, locks, wakes, delayed, emitted;
static int optin;
static char messages[64][256];
static int record(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    assert(!locks && !procs && !threads && emitted < 64);
    int n=vsnprintf(messages[emitted], sizeof(messages[0]), fmt, ap);
    va_end(ap);
    assert(n>0 && n<=190 && messages[emitted][n-1]=='\n');
    ++emitted;
    return n;
}
static int splsched(void) { assert(!locks); return 1; }
static void splx(int x) { assert(!locks && x==1); }
static void thread_lock(thread_t th) { assert(th && !locks); ++locks; }
static void thread_unlock(thread_t th) { assert(th && locks==1); --locks; }
static uint64_t recount_thread_time_mach(thread_t th) { assert(locks);return th->cpu; }
static int thread_get_runq(thread_t th) { assert(locks);return th->runq; }
static uint64_t mach_absolute_time(void) { return now; }
static void absolutetime_to_nanoseconds(uint64_t ticks, uint64_t *v) { *v=ticks; }
static void nanoseconds_to_absolutetime(uint64_t ns, uint64_t *v) { *v=ns; }
static uint64_t thread_tid(thread_t th) { return th->tid; }
static thread_t current_thread(void) { return current; }
static proc_t proc_find(int pid) {
    for (unsigned i=0;i<3;++i) if(jobs[i].pid==pid) {++procs;return &jobs[i];}
    return NULL;
}
static void proc_rele(proc_t p) { assert(p && procs); --procs; }
static int proc_getpid(proc_t p) { return p->pid; }
static task_t proc_task(proc_t p) { return p; }
static task_t get_threadtask(thread_t th) { return th; }
static thread_t task_findtid(task_t t, uint64_t tid) {
    assert(procs && tid);
    if(t->tid!=tid)return NULL;
    ++threads;
    return t;
}
static void thread_deallocate(thread_t th) { assert(th && threads); --threads; }
static int proc_get_effective_task_policy(task_t t, int policy) {
    assert(policy==TASK_POLICY_ROLE);return t->fg;
}
static bool PE_parse_boot_argn(const char *arg, int *value, size_t n) {
    assert(!strcmp(arg,"plr-ui-lag") && n==sizeof(*value)); *value=optin;return true;
}
static thread_call_t thread_call_allocate_with_options(thread_call_t fn, void *arg, int pri, int flags) {
    assert(!arg && pri==THREAD_CALL_PRIORITY_USER && flags==THREAD_CALL_OPTIONS_ONCE);return fn;
}
static void thread_call_enter(thread_call_t call) { assert(call); ++wakes; }
static void thread_call_enter_delayed(thread_call_t call,uint64_t when) {
    assert(call && when==deadline && when>now); ++delayed;
}
static void clock_interval_to_deadline(unsigned n, uint64_t scale, uint64_t *d) {
    assert(scale==NSEC_PER_MSEC && (n==25 || n==250)); deadline=now+n*scale; *d=deadline;
}
#define printf record
#include "sampler.inc"
#undef printf

static void tick(uint64_t ms) {
    assert(now<=ms*NSEC_PER_MSEC);
    now=ms*NSEC_PER_MSEC;
    plr_ui_call(NULL,NULL);
    assert(!locks && !procs && !threads);
}
static void sample_checks(void) {
    const char *names[]={"SpringBoard","Preferences","backboardd"};
    for(unsigned i=0;i<4;i++){
        jobs[i]=(struct synthetic){.pid=(int)i+10,.tid=i+1,.state=TH_RUN};
    }
    current=&jobs[0];
    plr_ui_track(current,current,names[0]);
    plr_ui_activity();
    assert(!plr_ui_call && !wakes);
    plr_ui_initialized=0; optin=1;
    plr_ui_track(current,current,"SpringBoardExtra");
    plr_ui_track(current,&jobs[1],names[0]);
    assert(!plr_ui_call);
    for(unsigned i=0;i<3;i++)plr_ui_track(&jobs[i],&jobs[i],names[i]);
    assert(wakes==1 && plr_ui_call==plr_ui_sample);
    jobs[0].fg=1;
    jobs[0].c_switch=UINT32_MAX;
    jobs[1].runq=1;jobs[1].last_made_runnable_time=900*NSEC_PER_MSEC;
    jobs[2].state=TH_WAIT;jobs[2].block_hint=2;jobs[2].last_run_time=700*NSEC_PER_MSEC;
    tick(1000);tick(1250);tick(1500);tick(1750);
    assert(!emitted && delayed==4 && deadline==2000*NSEC_PER_MSEC);
    now=1800*NSEC_PER_MSEC; plr_ui_activity();
    assert(wakes==2);
    jobs[0].cpu=99000;jobs[0].c_switch=1;
    tick(1800);
    assert(emitted==3 && deadline==1825*NSEC_PER_MSEC);
    assert(strstr(messages[0],"ms=1750 touch=1800 slot=0 fg=1 pre=1 span=750 n=3"));
    assert(strstr(messages[1],"run=0 queue=3 wait=0 hint=0 age=0 rq=850"));
    assert(strstr(messages[2],"wait=3 hint=2 age=1050 rq=0"));
    assert(!plr_ui_ipc_begin(0,0,7,7));
    assert(!plr_ui_ipc_begin(MACH64_SEND_MSG,0,8,7));
    assert(!plr_ui_ipc_begin(MACH64_SEND_MSG,0,0,0));
    assert(!plr_ui_ipc_begin(MACH64_RCV_SYNC_WAIT|MACH64_RCV_TIMEOUT,0,7,7));
    current=&jobs[3];
    assert(!plr_ui_ipc_begin(MACH64_RCV_SYNC_WAIT,0,7,7));
    current=&jobs[0];
    assert(plr_ui_ipc_begin(MACH64_RCV_SYNC_WAIT,0,0,7));
    now+=17000000u;plr_ui_ipc_end(true,0);
    assert(plr_ui_ipc_begin(MACH64_SEND_MSG,0,7,7));
    now+=32000u;plr_ui_ipc_end(false,1);
    current=&jobs[1];assert(plr_ui_ipc_begin(MACH64_RCV_SYNC_WAIT,1,0,7));
    for(unsigned i=1;i<=18;++i)tick(1800+i*25);
    assert(emitted==8);
    assert(strstr(messages[3],"pre=0 span=500 n=19 cpu=99 cs=2 run=19"));
    assert(strstr(messages[4],"sync=1 reply=1 block=1 err=1 us=17032 peak=17000 hold=0 lost=0"));
    assert(strstr(messages[6],"sync=0 reply=0 block=0 err=0 us=0 peak=0 hold=432968"));
    plr_ui_ipc_end(true,0);
    plr_ui_activity(); assert(wakes==2);
    for(unsigned i=1;i<=81;++i)tick(2250+i*25);
    assert(deadline==4525*NSEC_PER_MSEC && emitted<=28);
    unsigned tail=emitted;
    tick(4525); tick(4775);
    assert(emitted==tail);
    current=&jobs[0];
    assert(plr_ui_ipc_begin(MACH64_SEND_MSG,1,9,9));
    plr_ui_ipc_slots[0].busy=1;
    plr_ui_ipc_end(true,0);
    plr_ui_ipc_slots[0].busy=0;
    struct plr_ui_ipc stats={0};
    plr_ui_ipc_fetch(0,current->tid,&stats);
    assert(stats.lost==1 && !stats.hold && !stats.block);
    assert(plr_ui_ipc_begin(MACH64_RCV_SYNC_WAIT,1,0,9));
    uint64_t old=current->tid;
    current->tid=50; tick(5025); // Same PID, no matching main TID.
    assert(!plr_ui_slots[0].history.tid);
    plr_ui_track(current,current,names[0]);tick(5275);
    assert(plr_ui_slots[0].history.tid==50 && !plr_ui_ipc_find(old));
    plr_ui_ipc_fetch(0,current->tid,&stats);
    assert(!stats.hold && !stats.block);
    current->state=TH_RUN|TH_WAIT; tick(5525);
    assert(plr_ui_slots[0].history.prev.kind==0);
    current->state=TH_SUSP; tick(5775);
    assert(plr_ui_slots[0].history.prev.kind==0);
    current->state=TH_WAIT;current->block_hint=255;current->last_run_time=1;
    tick(21605775);
    assert(!plr_ui_slots[0].history.prev.hint && plr_ui_slots[0].history.prev.age==999999);
    now+=2000000000ULL; plr_ui_activity(); tick(now/NSEC_PER_MSEC);
    assert(wakes==3);
    for(unsigned n=tail;n<emitted;++n)assert(!strstr(messages[n],"pre=1"));
    assert(plr_ui_limit(UINT64_MAX)==999999 && plr_ui_us(UINT64_MAX)==99999999);
}
int main(void) {
    sample_checks();
    puts("PASS R60 UI host-only: target TIDs, timing, queue/wait, pre/post, Mach continuation, contention, PID reuse, long gap");
    return 0;
}
