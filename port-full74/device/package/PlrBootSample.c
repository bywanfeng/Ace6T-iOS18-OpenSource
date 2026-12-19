// SPDX-License-Identifier: BSD-2-Clause-Patent
// Per-boot first-frame diagnostics. See UniXNU-nuwa's BootProcessProbe.c
// and BootUiTraceProbe.c for the separate worker and try-lock protocol.
#include <kern/task.h>
#include <kern/thread.h>
#include <kern/clock.h>
#include <kern/counter.h>
#include <ipc/ipc_port.h>
#include <kern/kcdata.h>
#include <kern/recount.h>
#include <kern/simple_lock.h>
#include <kern/misc_protos.h>
#include <machine/machine_routines.h>
#include <arm/thread.h>
#include <mach/shared_region.h>
#include <vm/vm_map.h>
#include <vm/vm_map_xnu.h>
#include <ptrauth.h>
#include <string.h>

// Private BSD declarations for this XNU revision, separate from Mach headers.
struct proc;
typedef struct proc *proc_t;
extern int proc_pid(proc_t);
extern uint64_t proc_was_throttled(proc_t);
extern task_t proc_task(proc_t);
typedef int (*visit_fn)(proc_t,void *);
extern void proc_iterate(unsigned,visit_fn,void *,visit_fn,void *);
enum { PROC_RETURNED=0, PROC_ALLPROCLIST=1, PROC_NOWAITTRANS=4 };
extern int desiredvnodes, numvnodes_max;
extern long numvnodes, freevnodes, deadvnodes;
extern unsigned vm_page_free_count, vm_page_free_min;
extern void plr_display_sample(unsigned);
extern void plr_data_sample(unsigned);
extern void plr_io_sample(unsigned);
extern int throttled_count[];
extern unsigned plr_wd_checkins;
void plr_boot_sample(unsigned, unsigned);
void plr_time_sample(unsigned);

static const char *const targets[] = {
    "SpringBoard", "backboardd", "lsd", "thermalmonitord", "CommCenter", "audiomxd",
    "PerfPowerServices", "PerfPowerServicesExtended", "containermanagerd", "iconservicesagent", "watchdogd"
};
enum { count=sizeof(targets)/sizeof(targets[0]), depth=18, limit=32, sb=0, bb=1, ls=2, audio=5 };
// Keep the original 11 task slots. On the setup-skipped PLR110 boot, use
// the migration and Setup slots for the two battery history providers. Only UI, LS and the failed services
// need the scheduler/IPC chain, and only on the single-CPU configuration.
static bool trace_chain(unsigned i) { return i<=audio && ml_get_cpu_count()==1; }
static unsigned running;
struct thread_sample {
    unsigned state, hint, switches, cslock, requested, calls;
    // A thread waits on either a reply port or a ulock. Share the slot
    // so the fixed table fits in the original fileset __DATA window.
    union {
        struct { int reply, peer; };
        uint64_t ulock;
    };
    uint64_t tid, owner, cpu, pc, lr, fp;
};
static struct snapshot {
    int pid;
    uint64_t throttled;
    unsigned total, visited, run, wait, busy, slide, calls, faults, pageins;
    struct thread_sample threads[limit];
    vm_map_t map;
} rows[count];

static unsigned index_for(proc_t p) {
    const char *name=proc_best_name(p);
    for(unsigned i=0;name && i<count;i++)if(!strcmp(name,targets[i]))return i;
    return count;
}
static int selected(proc_t p,void *unused) { return index_for(p)<count; }

// Only on the sole running CPU, with interrupts masked, sched_lock held
// and a stable, sleeping waiter. Use the same read-only lookups as this
// XNU's stackshot. No task suspension, blocking port locks or user memory here.
static void dependency(thread_t th,struct thread_sample *r,unsigned slide) {
    if(!th->waitq.wq_q ||
       (r->state&(TH_WAIT|TH_RUN|TH_WAKING))!=TH_WAIT)return;
    // IPC_MQUEUE_RECEIVE uses NO_EVENT64. Only a reference held by this
    // thread AND the identical receive waitq can identify its reply port.
    // Never walk the debugger-only turnstile chain from a live worker.
    if(r->hint==kThreadWaitPortReceive){
        ipc_port_t port=th->ith_special_reply_port;
        r->reply=-1;
        r->peer=-1;
        if(!IP_VALID(port) || th->waitq.wq_q!=&port->ip_waitq || !ip_mq_lock_try(port))return;
        if(ip_active(port) && port->ip_specialreply){
            r->reply=port->ip_sync_link_state;
            if(r->reply==PORT_SYNC_LINK_NO_LINKAGE){
                r->peer=ipc_special_reply_get_pid_locked(port);
            }else if(r->reply==PORT_SYNC_LINK_PORT){
                ipc_port_t dest=port->ip_sync_inheritor_port;
                if(IP_VALID(dest) && dest!=port && ip_mq_lock_try(dest)){
                    if(ip_active(dest))r->peer=ipc_port_get_receiver_task_locked(dest,NULL);
                    ip_mq_unlock(dest);
                }
            }
        }
        ip_mq_unlock(port);
        return;
    }
    if(!th->wait_event)return;
    thread_waitinfo_t info={0};
    if(r->hint==kThreadWaitUserLock){
        kdp_ulock_find_owner(th->waitq.wq_q,th->wait_event,&info);
        r->ulock=info.context;
        // D74AP 22G100 CoreServices __bss at the call returning to 0x182946e40.
        r->cslock=info.context==UINT64_C(0x1ed72b888)+slide;
    }else if(r->hint==kThreadWaitWorkloopSyncWait){
        kdp_workloop_sync_wait_find_owner(th,th->wait_event,&info);
        if(info.owner==STACKSHOT_WAITOWNER_THREQUESTED){r->requested=1;return;}
    }else return;
    r->owner=info.owner;
}

static int capture(proc_t p,void *unused) {
    unsigned i=index_for(p);
    if(i==count || rows[i].pid)return PROC_RETURNED;
    struct snapshot *s=&rows[i];
    s->pid=proc_pid(p);
    s->throttled=proc_was_throttled(p);
    task_t t=proc_task(p);
    if(!t || !task_lock_try(t)){s->busy=1;return PROC_RETURNED;}
    s->total=(unsigned)t->thread_count;
    s->slide=t->task_shared_region_slide;
    s->calls=t->syscalls_unix;
    s->faults=(unsigned)counter_load(&t->faults);
    s->pageins=(unsigned)counter_load(&t->pageins);
    bool follow=trace_chain(i);
    thread_t th;
    queue_iterate(&t->threads,th,thread_t,task_threads) {
        if(s->visited==limit)break;
        struct thread_sample *r=&s->threads[s->visited++];
        bool irq=ml_set_interrupts_enabled(false);
        if(!simple_lock_try(&th->sched_lock,&thread_lck_grp)){
            ml_set_interrupts_enabled(irq);
            s->busy++;
            continue;
        }
        unsigned flags=(unsigned)th->state;
        s->run+=!!(flags&TH_RUN);
        s->wait+=!!(flags&TH_WAIT);
        r->tid=thread_tid(th);
        r->calls=th->syscalls_unix;
        s->calls+=r->calls;
        if(s->visited==1 || follow) {
            r->state=flags;
            r->hint=th->block_hint;
            r->switches=th->c_switch;
            if(follow){
                r->cpu=recount_thread_time_mach(th);
                dependency(th,r,s->slide);
            }
            arm_saved_state_t *ss=th->machine.upcb;
            if(ss && is_saved_state64(ss) && (follow || (flags&(TH_WAIT|TH_RUN))==TH_WAIT)){
                r->pc=(uint64_t)get_saved_state_pc(ss);
                r->lr=(uint64_t)get_saved_state_lr(ss);
                if((flags&(TH_WAIT|TH_RUN|TH_WAKING))==TH_WAIT ||
                   (follow && (flags&TH_RUN) && (i==ls || s->visited==1)))
                    r->fp=(uint64_t)get_saved_state_fp(ss);
            }
        }
        thread_unlock(th);
        ml_set_interrupts_enabled(irq);
    }
    if((s->threads[0].fp || follow) && t->map){s->map=t->map;vm_map_reference(s->map);}
    task_unlock(t);
    return PROC_RETURNED;
}

// Emit only unslid shared-cache code locations. Exclude argument values,
// stack addresses, other user mappings and kernel addresses from the log.
static uint64_t image_pc(uint64_t addr,unsigned slide) {
    uint64_t pc=(uint64_t)ptrauth_strip((void *)(uintptr_t)addr,ptrauth_key_return_address);
    if((pc&3) || pc<SHARED_REGION_BASE_ARM64+slide ||
       pc>=SHARED_REGION_BASE_ARM64+SHARED_REGION_SIZE_ARM64)return 0;
    return pc-slide;
}

static void ipc(unsigned sec,struct thread_sample *r) {
    if(r->hint!=kThreadWaitPortReceive)return;
    printf("PLR ipc T%u tid=%llu link=%d peer=%d\n",sec,r->tid,r->reply,r->peer);
}

// D74AP 22G100 only. CoreServices 0x182979a7c loads the LS startup group.
// libdispatch waits on dg_gen (+0x34). Require a matching *observed* wait
// before reading dg_state. Emit only the counters, never a user pointer.
static void ls_group(unsigned sec,unsigned mask) {
    struct snapshot *s=&rows[ls];
    if(!s->map || !mask)return;
    for(unsigned j=0;j<s->visited;j++){
        struct thread_sample *r=&s->threads[j];
        if(!(mask&(1u<<j)) || r->hint!=kThreadWaitUserLock || !r->ulock || r->owner)continue;
        uint64_t group=0,state=0;
        if(vm_map_read_user(s->map,UINT64_C(0x1eb2eb5e8)+s->slide,&group,sizeof(group))!=KERN_SUCCESS ||
           group<4096 || group>=(UINT64_C(1)<<47) || (group&7) || r->ulock!=group+0x34 ||
           vm_map_read_user(s->map,group+0x30,&state,sizeof(state))!=KERN_SUCCESS)continue;
        unsigned pending=(0u-((unsigned)state&~3u))>>2;
        printf("PLR lsgroup T%u tid=%llu pending=%u generation=%u waiters=%u\n",
               sec,r->tid,pending,(unsigned)(state>>32),(unsigned)state&1u);
        return;
    }
}
// Walk recorded IDs only. A changing owner or an incomplete task list
// terminates the chain. Publish IDs before the optional VM reads.
static unsigned chain(unsigned sec,unsigned i) {
    struct snapshot *s=&rows[i];
    unsigned mask=0;
    uint64_t id=s->threads[0].tid;
    for(unsigned hop=0;id && hop<4;hop++){
        unsigned j=0;
        while(j<s->visited && s->threads[j].tid!=id)j++;
        if(j==s->visited || (mask&(1u<<j)))break;
        struct thread_sample *r=&s->threads[j];
        mask|=1u<<j;
        printf("PLR link T%u %s hop=%u tid=%llu owner=%llu hint=%u cslock=%u req=%u state=%x cs=%u cpu=%llu pc=%llx lr=%llx\n",
            sec,targets[i],hop,id,r->owner,r->hint,r->cslock,r->requested,r->state,
            r->switches,r->cpu,image_pc(r->pc,s->slide),image_pc(r->lr,s->slide));
        ipc(sec,r);
        id=r->owner;
    }
    // The startup workloop waits for a group. Sample its busiest other
    // worker even when it is asleep in an XPC call or a throttled page-in.
    unsigned best=limit;
    if(i==ls)for(unsigned j=1;j<s->visited;j++){
        struct thread_sample *r=&s->threads[j];
        if(!r->tid || (mask&(1u<<j)))continue;
        if(r->fp && (best==limit || r->calls>s->threads[best].calls))best=j;
        if(!(r->state&TH_RUN))continue;
        printf("PLR runnable T%u lsd tid=%llu cs=%u cpu=%llu pc=%llx lr=%llx\n",
            sec,r->tid,r->switches,r->cpu,image_pc(r->pc,s->slide),image_pc(r->lr,s->slide));
    }
    if(best!=limit){
        struct thread_sample *r=&s->threads[best];
        printf("PLR lswork T%u tid=%llu unix=%u cpu=%llu hint=%u state=%x\n",
               sec,r->tid,r->calls,r->cpu,r->hint,r->state);
        ipc(sec,r);
        mask|=1u<<best;
    }
    return mask;
}

static void worker(void *arg,wait_result_t result) {
    unsigned sec=(unsigned)(uintptr_t)arg;
    memset(rows,0,sizeof(rows));
    proc_iterate(PROC_ALLPROCLIST|PROC_NOWAITTRANS,capture,NULL,selected,NULL);
    unsigned mask=0,walk[count]={0};
    for(unsigned i=0;i<count;i++){
        struct snapshot *s=&rows[i];
        if(!s->pid)continue;
        mask|=1u<<i;
        struct thread_sample *r=&s->threads[0];
        printf("PLR task T%u %s p%d threads=%u/%u run=%u wait=%u busy=%u first=%x hint=%u cs=%u pc=%llx lr=%llx\n",
            sec,targets[i],s->pid,s->visited,s->total,s->run,s->wait,s->busy,r->state,
            r->hint,r->switches,image_pc(r->pc,s->slide),image_pc(r->lr,s->slide));
        printf("PLR work T%u p%d unix=%u faults=%u in=%u io_sleeps=%llu\n",
               sec,s->pid,s->calls,s->faults,s->pageins,s->throttled);
        walk[i]=trace_chain(i)?chain(sec,i):1u;
    }
    printf("PLR tasks T%u mask=%x\n",sec,mask);
    plr_data_sample(sec);
    ls_group(sec,walk[ls]);
    // All process references and scheduler locks are gone. A fault here can
    // delay this one worker only. A changed or invalid frame ends the walk.
    for(unsigned i=0;i<count;i++){
        struct snapshot *s=&rows[i];
        if(!s->map)continue;
        while(walk[i]){
            unsigned j=(unsigned)__builtin_ctz(walk[i]);
            walk[i]&=walk[i]-1;
            uint64_t fp=s->threads[j].fp;
            if(!fp)continue;
            char text[depth*12+1]={0};
            unsigned used=0,n=0,err=0;
            for(;n<(i==ls?depth:10) && fp;n++){
                uint64_t pair[2]={0};
                if((fp&15) || fp<4096 || fp>=(UINT64_C(1)<<47)){err=1;break;}
                if(vm_map_read_user(s->map,fp,pair,sizeof(pair))!=KERN_SUCCESS){err=2;break;}
                uint64_t pc=image_pc(pair[1],s->slide);
                int len=snprintf(text+used,sizeof(text)-used," %llx",pc);
                if(len<=0 || (unsigned)len>=sizeof(text)-used){err=3;break;}
                used+=(unsigned)len;
                if(pair[0] && (pair[0]<=fp || pair[0]-fp>1048576)){err=4;break;}
                fp=pair[0];
            }
            if(!j && (s->threads[j].state&TH_RUN))
                printf("PLR active T%u %s err=%u%s\n",sec,targets[i],err,text);
            else if(!j)printf("PLR wait T%u %s err=%u%s\n",sec,targets[i],err,text);
            else printf("PLR worker T%u %s tid=%llu err=%u%s\n",sec,targets[i],s->threads[j].tid,err,text);
        }
        vm_map_deallocate(s->map);
    }
    plr_io_sample(sec);
    __atomic_store_n(&running,0u,__ATOMIC_RELEASE);
    thread_terminate_self();
}

void plr_time_sample(unsigned sec) {
    clock_sec_t utc;
    clock_usec_t us;
    uint64_t ticks;
    clock_get_calendar_absolute_and_microtime(&utc,&us,&ticks);
    printf("PLR time T%u ticks=%llu utc=%llu.%06u checkins=%u throttle=%d/%d/%d\n",
           sec,ticks,(uint64_t)utc,(unsigned)us,__atomic_load_n(&plr_wd_checkins,__ATOMIC_RELAXED),
           throttled_count[1],throttled_count[2],throttled_count[3]);
}

// Called only by the existing progress sampler. No wait for a capture.
void plr_boot_sample(unsigned sec,unsigned frames) {
    static unsigned first;
    if(!first && frames)first=sec;
    unsigned age=first?sec-first:~0u;
    if(age>20 && sec%20)return;
    printf("PLR VFS T%u nodes=%ld target=%d max=%d free=%ld dead=%ld pages=%u min=%u\n",
        sec,numvnodes,desiredvnodes,numvnodes_max,freevnodes,deadvnodes,
        vm_page_free_count,vm_page_free_min);
    plr_display_sample(sec);
    plr_time_sample(sec);
    // T120 provides a baseline before the first display update on boot 41.
    if(age>20 && sec%40)return;
    if(__atomic_exchange_n(&running,1u,__ATOMIC_ACQUIRE))return;
    thread_t th=THREAD_NULL;
    kern_return_t kr=kernel_thread_start(worker,(void *)(uintptr_t)sec,&th);
    if(kr==KERN_SUCCESS)thread_deallocate(th);
    else {
        __atomic_store_n(&running,0u,__ATOMIC_RELEASE);
        printf("PLR tasks T%u launch=%x\n",sec,kr);
    }
}
