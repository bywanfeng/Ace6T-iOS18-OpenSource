/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * PLR110 single-CPU boot services adapter for the QcomPkg 1.5 interface.
 * No XBL code, handles, task stacks, or lock pointers survive the Linux entry.
 * DXE-only. The processor and IRQ domain are owned by ArmPkg.
 */
#include <Uefi.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Library/UefiLib.h>
#include <Protocol/EFIKernelInterface.h>
#include <Protocol/HardwareInterrupt2.h>
#define PLR_PAINT
#include <PlrTrace.h>

STATIC_ASSERT (OFFSET_OF(EFI_KERNEL_PROTOCOL, WDog)==0x48, "Wdog interface");
STATIC_ASSERT (OFFSET_OF(EFI_KERNEL_PROTOCOL, Lock)==0x58, "Lock interface");
STATIC_ASSERT (OFFSET_OF(WDogIntf,WdogFirceBite)==0x20, "ForceBite");
#define VERSION EFI_KERNEL_PROTOCOL_VER_LOCK_API
#define TICKS_MS 19200ULL
STATIC UINT64 Now(VOID) {
  UINT64 t;
  __asm__ volatile("isb; mrs %0,cntpct_el0":"=r"(t));
  return t;
}
STATIC VOID Fatal(UINT64 why) __attribute__((noreturn));
STATIC VOID Fatal(UINT64 why) {
  if(PlrTraceValid() && PLR_TRACE->usbPhase && !PLR_TRACE->stop)PlrMark(PLR_END,0xffeb80beU);
  PlrTrace(0,0x33,why,0,0,0);
  /* Early ASSERT precedes the DXE timer. Leave the message on the panel
   * before asking the same PSCI reset service as the normal BDS path. */
  UINT64 t=Now();
  while (Now()-t<30000*TICKS_MS) CpuPause();
  __asm__ volatile ("msr daifset,#15; dsb sy; mov w0,#9; movk w0,#0x8400,lsl #16; mov x1,xzr; mov x2,xzr; mov x3,xzr; smc #0" ::: "x0","x1","x2","x3","memory");
  CpuDeadLoop();
  __builtin_unreachable();
}

/* Use a separate EFI timer so that a vendor pet/disable cannot cancel
 * the independent BDS and transfer watchdog. */
STATIC EFI_EVENT BiteTimer;
STATIC UINT32 BiteMs=60000;
STATIC BOOLEAN Armed;
STATIC VOID Bite(VOID) { Fatal(EFI_ABORTED); }
STATIC VOID EFIAPI Expired(EFI_EVENT e,VOID *arg) { Fatal(EFI_TIMEOUT); }
STATIC EFI_STATUS Arm(VOID) {
  EFI_STATUS s;
  if (!BiteTimer) {
    s=gBS->CreateEvent(EVT_TIMER|EVT_NOTIFY_SIGNAL,TPL_NOTIFY,Expired,NULL,&BiteTimer);
    if (EFI_ERROR(s)) return s;
  }
  s=gBS->SetTimer(BiteTimer,TimerRelative,(UINT64)BiteMs*10000);
  if(!EFI_ERROR(s))Armed=TRUE;
  return s;
}
STATIC VOID Disarm(VOID) {
  if(Armed && gBS->SetTimer(BiteTimer,TimerCancel,0)==EFI_SUCCESS)Armed=FALSE;
}
STATIC EFI_STATUS Timeout(UINT32 ms) {
  if(!ms)return EFI_INVALID_PARAMETER;
  BiteMs=ms;
  return Armed?Arm():EFI_SUCCESS;
}
STATIC VOID Pet(VOID) { if(Armed && EFI_ERROR(Arm())) Fatal(EFI_DEVICE_ERROR); }
STATIC EFI_STATUS PetPeriod(UINT32 ms) { return EFI_UNSUPPORTED; }
STATIC WDogIntf Wdog={Arm,Disarm,Timeout,Pet,Bite,PetPeriod};

/* One application thread. Workers run at TPL_CALLBACK via Mu's timer,
 * SetJump and SwitchStack. Only worker wait points can switch stacks.
 * Interrupt handlers post events, never switch context. */
#define WORKERS 16
struct thread {
  BASE_LIBRARY_JUMP_BUFFER state;
  ThreadStartRoutine run;
  VOID *context,*stack;
  UINTN pages;
  INT32 rc,priority;
  BOOLEAN runnable,started,detached;
  volatile BOOLEAN done;
  ThreadStats stats;
  CHAR8 name[24];
};
STATIC Thread App,Pool[WORKERS];
STATIC Thread *Current=&App;
STATIC BASE_LIBRARY_JUMP_BUFFER Dispatch;
STATIC EFI_EVENT Tick;
STATIC volatile BOOLEAN Stopped,InIsr;
STATIC UINT32 SpinDepth;
STATIC Thread *Self(VOID) {return Current;}
STATIC VOID Yield(VOID) {
  if(Current==&App || InIsr || SpinDepth || !GetInterruptState() || EfiGetCurrentTpl()!=TPL_CALLBACK){
    CpuPause();return;
  }
  ++Current->stats.BlockedCount;
  if(!SetJump(&Current->state))LongJump(&Dispatch,1);
}
STATIC BOOLEAN Late(UINT64 began,TimeDuration ms) {
  return ms!=INFINITE_TIME && Now()-began>=(UINT64)ms*TICKS_MS;
}
STATIC VOID SleepMs(TimeDuration ms) {
  UINT64 start=Now();
  do { Yield(); } while(!Late(start,ms));
}
STATIC VOID Finish(INT32 rc) {
  if(Current==&App || InIsr || SpinDepth)Fatal(EFI_ABORTED);
  Current->rc=rc;Current->done=TRUE;
  LongJump(&Dispatch,1);
}
STATIC VOID EFIAPI Begin(VOID *ctx,VOID *unused) {
  Thread *t=ctx;
  Finish(t->run(t->context));
  Fatal(EFI_ABORTED);
}
STATIC VOID ReleaseTask(Thread *t) {
  FreePages(t->stack,t->pages);
  ZeroMem(t,sizeof(*t));
}
STATIC VOID RunOne(Thread *t) {
  Current=t;
  if(!SetJump(&Dispatch)) {
    if(t->started)LongJump(&t->state,1);
    t->started=TRUE;
    SwitchStack(Begin,t,NULL,(UINT8 *)t->stack+EFI_PAGES_TO_SIZE(t->pages));
  }
  Current=&App;
  if(t->done && t->detached)ReleaseTask(t);
}
STATIC VOID EFIAPI Schedule(EFI_EVENT e,VOID *ctx) {
  if (Stopped || InIsr || SpinDepth || Current!=&App)return;
  for(UINTN i=0;i<WORKERS;i++) {
    Thread *t=&Pool[i];
    if(t->runnable && !t->done)RunOne(t);
  }
}
STATIC Thread *Spawn(const char *name,ThreadStartRoutine fn,VOID *ctx,INT32 pri,UINTN size) {
  if(!fn || Stopped || InIsr || size>SIZE_1MB)return NULL;
  EFI_TPL old=gBS->RaiseTPL(TPL_NOTIFY);
  Thread *t=NULL;
  for(UINTN i=0;i<WORKERS;i++)if(!Pool[i].stack){t=&Pool[i];break;}
  if(t){
    t->pages=EFI_SIZE_TO_PAGES(MAX(SIZE_64KB,size));
    t->stack=AllocatePages(t->pages);
    if(t->stack){
      t->run=fn;t->context=ctx;t->priority=pri;
      if(name)AsciiStrnCpyS(t->name,sizeof(t->name),name,sizeof(t->name)-1);
    }else t=NULL;
  }
  gBS->RestoreTPL(old);
  return t;
}
STATIC KStatus Resume(Thread *t) {
  if(!t || !t->stack || t->runnable || Stopped || InIsr)return ERR_INVALID_ARGS;
  if(!Tick) {
    if(EFI_ERROR(gBS->CreateEvent(EVT_TIMER|EVT_NOTIFY_SIGNAL,TPL_CALLBACK,Schedule,NULL,&Tick)))return ERR_NO_RESOURCES;
    if(EFI_ERROR(gBS->SetTimer(Tick,TimerPeriodic,10000))) {
      gBS->CloseEvent(Tick); Tick=NULL;
      return ERR_NOT_READY;
    }
  }
  t->runnable=TRUE;
  gBS->SignalEvent(Tick);
  return NO_ERROR;
}
STATIC KStatus Detach(Thread *t) {
  if(!t || !t->stack || t->detached)return ERR_INVALID_ARGS;
  EFI_TPL old=gBS->RaiseTPL(TPL_NOTIFY);
  t->detached=TRUE;
  if(t->done)ReleaseTask(t);
  gBS->RestoreTPL(old);
  return 0;
}
STATIC KStatus DetachResume(Thread *t) {
  if(!t || t->runnable)return ERR_INVALID_ARGS;
  KStatus s=Detach(t);
  return s?s:Resume(t);
}
STATIC KStatus Join(Thread *t,INT32 *rc,TimeDuration ms) {
  if(!t || t==Current || !t->stack || t->detached)return ERR_INVALID_ARGS;
  UINT64 start=Now();
  while(!t->done) { if(Late(start,ms))return ERR_TIMED_OUT;Yield(); }
  if(rc)*rc=t->rc;
  EFI_TPL old=gBS->RaiseTPL(TPL_NOTIFY);
  ReleaseTask(t);
  gBS->RestoreTPL(old);
  return 0;
}
STATIC VOID Name(const char *name) {if(name)AsciiStrnCpyS(Current->name,sizeof(Current->name),name,sizeof(Current->name)-1);}
STATIC VOID Priority(INT32 n){Current->priority=n;}
STATIC INT32 ThreadCpu(Thread *t){return 0;}
STATIC VOID Pin(Thread *t,INT32 cpu){if(cpu>0)PlrTrace(0,0x35,cpu,0,0,0);}
STATIC ThreadStats *Stats(Thread *t,ThreadStats *out) {
  if(!t)return NULL;
  if(!out)return &t->stats;
  *out=t->stats;return out;
}
STATIC ThreadIntf Threads={
  .ThreadCreate=Spawn,.ThreadResume=Resume,.ThreadExit=Finish,.GetCurrentThread=Self,
  .ThreadGetCurrCpu=ThreadCpu,.ThreadGetPinnedCpu=ThreadCpu,.ThreadSetPinnedCpu=Pin,
  .ThreadSetName=Name,.ThreadSetPriority=Priority,.ThreadSleep=SleepMs,
  .ThreadDetach=Detach,.ThreadJoin=Join,.ThreadDetachAndResume=DetachResume,
  .ThreadGetTimeStamp=Now,.ThreadGetStats=Stats
};

/* Interrupt-safe event and semaphore state; a worker always yields if it
 * has to wait. The application thread receives worker wakeups from Mu. */
struct event {volatile BOOLEAN signaled;BOOLEAN automatic;};
STATIC Event *NewEvent(UINT64 id,_Bool initial,UINT32 flags) {
  Event *e=AllocateZeroPool(sizeof(*e));
  if(e){e->signaled=initial;e->automatic=!!(flags&SCHED_EVENT_FLAG_AUTOUNSIGNAL);}
  return e;
}
STATIC VOID DropEvent(Event *e){if(e)FreePool(e);}
STATIC _Bool ValidEvent(Event *e){return e!=NULL;}
STATIC KStatus WaitTimed(Event *e,TimeDuration ms){
  if(!e || InIsr)return ERR_INVALID_ARGS;
  UINT64 start=Now();
  for(;;) {
    BOOLEAN irq=SaveAndDisableInterrupts();
    BOOLEAN ready=e->signaled;
    if(ready && e->automatic)e->signaled=FALSE;
    SetInterruptState(irq);
    if(ready)return 0;
    if(Late(start,ms))return ERR_TIMED_OUT;
    Yield();
  }
}
STATIC KStatus WaitEvent(Event *e){return WaitTimed(e,INFINITE_TIME);}
STATIC KStatus Signal(Event *e,_Bool reschedule){
  if(!e)return ERR_INVALID_ARGS;
  MemoryFence();e->signaled=TRUE;
  if(reschedule && !InIsr && Tick && GetInterruptState())gBS->SignalEvent(Tick);
  return 0;
}
STATIC KStatus Clear(Event *e){if(!e)return ERR_INVALID_ARGS;e->signaled=FALSE;return 0;}
STATIC _Bool Signaled(Event *e){return e && e->signaled;}
STATIC EventIntf Events={NewEvent,DropEvent,ValidEvent,WaitEvent,WaitTimed,Signal,Clear,Signaled};

struct semaphore {volatile UINT32 count;};
STATIC Semaphore *NewSem(UINT64 id,UINT32 n){
  Semaphore *s=AllocateZeroPool(sizeof(*s));
  if(s)s->count=n;
  return s;
}
STATIC VOID DropSem(Semaphore *s){if(s)FreePool(s);}
STATIC INT32 PostSem(Semaphore *s,_Bool reschedule){
  if(!s)return ERR_INVALID_ARGS;
  BOOLEAN irq=SaveAndDisableInterrupts();
  INT32 status=0;
  if(s->count==MAX_UINT32)status=ERR_OUT_OF_RANGE;
  else ++s->count;
  SetInterruptState(irq);
  if(reschedule && !InIsr && Tick && irq)gBS->SignalEvent(Tick);
  return status;
}
STATIC KStatus TakeSem(Semaphore *s,TimeDuration ms){
  if(!s)return ERR_INVALID_ARGS;
  UINT64 start=Now();
  for(;;) {
    BOOLEAN irq=SaveAndDisableInterrupts();
    BOOLEAN ready=s->count!=0;
    if(ready)--s->count;
    SetInterruptState(irq);
    if(ready)return 0;
    if(!ms || InIsr)return ERR_NOT_READY;
    if(Late(start,ms))return ERR_TIMED_OUT;
    Yield();
  }
}
STATIC KStatus SemWait(Semaphore *s){return TakeSem(s,INFINITE_TIME);}
STATIC KStatus SemTry(Semaphore *s){return TakeSem(s,0);}
STATIC SemIntf Sems={NewSem,DropSem,PostSem,SemWait,SemTry,TakeSem};

/* QupDxe +0x23d4 passes "QUPGlobalLock" to InitLock. I2C and SPI use
 * the same name. Keep the 8-byte ID ABI intact for short names and numeric
 * mutexes. Compare extended identifiers in full, never by prefix or hash. */
struct mutex {
  Thread *owner; UINT32 depth,refs; UINT64 id; BOOLEAN recursive;
  CHAR8 extended[32];
};
struct LockType { Mutex lock; };
STATIC LockHandle Locks[384];
STATIC Mutex *FindMutex(UINT64 id,BOOLEAN recursive,CONST CHAR8 *extended){
  BOOLEAN irq=SaveAndDisableInterrupts();
  Mutex *out=NULL;
  for(UINTN i=0;i<ARRAY_SIZE(Locks);i++) {
    Mutex *m=&Locks[i].lock;
    if(m->refs && (extended ? !AsciiStrCmp(m->extended,extended)
                             : id && !m->extended[0] && m->id==id)){out=m;break;}
    if(!out && !m->refs)out=m;
  }
  if(out){
    if(!out->refs){
      out->id=id;out->recursive=recursive;
      if(extended)CopyMem(out->extended,extended,AsciiStrLen(extended)+1);
    }
    if(out->recursive!=recursive || out->refs==MAX_UINT32)out=NULL;
    else ++out->refs;
  }
  SetInterruptState(irq);
  return out;
}
STATIC Mutex *NewMutex(UINT64 id){return FindMutex(id,FALSE,NULL);}
STATIC VOID DropMutex(Mutex *m){
  BOOLEAN irq=SaveAndDisableInterrupts();
  if(m && m->refs && (!m->depth || m->refs>1) && !--m->refs)ZeroMem(m,sizeof(*m));
  SetInterruptState(irq);
}
STATIC KStatus TakeMutex(Mutex *m,TimeDuration ms){
  if(!m || !m->refs || InIsr)return ERR_INVALID_ARGS;
  UINT64 start=Now();
  for(;;){
    BOOLEAN irq=SaveAndDisableInterrupts();
    if(!m->owner || (m->owner==Current && m->recursive)){
      m->owner=Current;
      ++m->depth;
      SetInterruptState(irq);
      return 0;
    }
    BOOLEAN self=m->owner==Current;
    SetInterruptState(irq);
    if(self)return ERR_ALREADY_STARTED;
    if(!ms || Late(start,ms))return ERR_TIMED_OUT;
    Yield();
  }
}
STATIC KStatus Acquire(Mutex *m){return TakeMutex(m,INFINITE_TIME);}
STATIC KStatus Release(Mutex *m) {
  BOOLEAN irq=SaveAndDisableInterrupts();
  KStatus status=ERR_BAD_STATE;
  if(m && m->owner==Current && m->depth) {
    if(!--m->depth)m->owner=NULL;
    status=0;
  }
  SetInterruptState(irq);
  return status;
}
STATIC _Bool Held(Mutex *m){return m && m->owner==Current;}
STATIC MutexIntf Mutexes={NewMutex,DropMutex,Acquire,TakeMutex,Release,Held};
STATIC EFI_STATUS Init(CONST CHAR8 *name,LockHandle **lock,BOOLEAN recurse){
  if(!lock)return EFI_INVALID_PARAMETER;
  *lock=NULL;
  UINT64 id=0;
  CONST CHAR8 *extended=NULL;
  if(name){
    UINTN limit=sizeof(Locks[0].lock.extended);
    UINTN n=AsciiStrnLenS(name,limit);
    if(n==limit)return EFI_INVALID_PARAMETER;
    if(n>sizeof(id))extended=name;
    else CopyMem(&id,name,n);
  }
  *lock=(LockHandle *)FindMutex(id,recurse,extended);
  return *lock?EFI_SUCCESS:EFI_OUT_OF_RESOURCES;
}
STATIC EFI_STATUS Simple(CONST CHAR8 *n,LockHandle **h){return Init(n,h,FALSE);}
STATIC EFI_STATUS Recursive(CONST CHAR8 *n,LockHandle **h){return Init(n,h,TRUE);}
STATIC VOID DropLock(LockHandle *h){if(h)DropMutex(&h->lock);}
STATIC VOID Lock(LockHandle *h){if(!h || TakeMutex(&h->lock,10000))Fatal(EFI_ACCESS_DENIED);}
STATIC VOID Unlock(LockHandle *h){if(!h || Release(&h->lock))Fatal(EFI_INVALID_PARAMETER);}
STATIC LockIntf LockOps={Simple,Recursive,DropLock,Lock,Unlock};

struct spinlock {BOOLEAN held;};
STATIC BOOLEAN SavedIRQ;
STATIC Spinlock *NewSpin(UINT64 id){return AllocateZeroPool(sizeof(Spinlock));}
STATIC _Bool IsSpinning(Spinlock *s){return s && s->held;}
STATIC INTN TrySpin(Spinlock *s){
  BOOLEAN irq=SaveAndDisableInterrupts();
  if(!s || s->held){SetInterruptState(irq);return 1;}
  if(!SpinDepth++)SavedIRQ=irq;
  s->held=TRUE;MemoryFence();
  return 0;
}
STATIC VOID Spin(Spinlock *s){if(TrySpin(s))Fatal(EFI_ACCESS_DENIED);}
STATIC VOID Unspin(Spinlock *s){
  MemoryFence();
  if(!s || !s->held || !SpinDepth)Fatal(EFI_NOT_STARTED);
  s->held=FALSE;
  if(!--SpinDepth)SetInterruptState(SavedIRQ);
}
STATIC SpinlockIntf Spins={NewSpin,IsSpinning,TrySpin,Spin,Unspin};

/* Resolve ArmGic only when an actual device requests an interrupt.
 * Refuse to displace another handler or touch SGIs, PPIs and timers. */
STATIC EFI_HARDWARE_INTERRUPT2_PROTOCOL *Gic;
STATIC struct {UINT32 vector; IntrHandler fn; VOID *arg;} Sources[48];
STATIC BOOLEAN Resolve(UINT32 v) {
  if(v<32 || v>=1020 || Stopped)return FALSE;
  if(!Gic && EFI_ERROR(gBS->LocateProtocol(&gHardwareInterrupt2ProtocolGuid,NULL,(VOID **)&Gic)))return FALSE;
  return Gic!=NULL;
}
STATIC VOID EFIAPI Irq(HARDWARE_INTERRUPT_SOURCE v,EFI_SYSTEM_CONTEXT ctx) {
  InIsr=TRUE;
  for(UINTN i=0;i<ARRAY_SIZE(Sources);i++) {
    if(Sources[i].vector==v && Sources[i].fn) {
      Sources[i].fn(Sources[i].arg);
      break;
    }
  }
  Gic->EndOfInterrupt(Gic,v);
  InIsr=FALSE;
}
STATIC UINTN Source(UINT32 v){
  for(UINTN i=0;i<ARRAY_SIZE(Sources);i++)if(Sources[i].vector==v && Sources[i].fn)return i;
  return ARRAY_SIZE(Sources);
}
STATIC VOID Register(UINT32 v,IntrHandler fn,VOID *arg){
  if(!Resolve(v)){PlrTrace(0,0x36,EFI_UNSUPPORTED,v,0,0);return;}
  UINTN i=Source(v);
  if(fn && i<ARRAY_SIZE(Sources)){
    BOOLEAN irq=SaveAndDisableInterrupts();
    Sources[i].arg=arg;Sources[i].fn=fn;
    SetInterruptState(irq);return;
  }
  if(!fn && i==ARRAY_SIZE(Sources))return;
  if(fn){
    for(i=0;i<ARRAY_SIZE(Sources);i++)if(!Sources[i].fn)break;
    if(i==ARRAY_SIZE(Sources)){PlrTrace(0,0x36,EFI_OUT_OF_RESOURCES,v,0,0);return;}
    Sources[i].vector=v;Sources[i].arg=arg;Sources[i].fn=fn;
  }
  EFI_STATUS s=Gic->RegisterInterruptSource(Gic,v,fn?Irq:NULL);
  if((!fn && !EFI_ERROR(s)) || (fn && EFI_ERROR(s)))ZeroMem(&Sources[i],sizeof(Sources[i]));
  if(EFI_ERROR(s))PlrTrace(0,0x36,s,v,0,0);
}
STATIC KStatus Mask(UINT32 v){
  if(Source(v)>=ARRAY_SIZE(Sources))return ERR_NOT_FOUND;
  return EFI_ERROR(Gic->DisableInterruptSource(Gic,v))?ERR_IO:0;
}
STATIC KStatus Unmask(UINT32 v){
  if(Source(v)>=ARRAY_SIZE(Sources))return ERR_NOT_FOUND;
  return EFI_ERROR(Gic->EnableInterruptSource(Gic,v))?ERR_IO:0;
}
STATIC KStatus Configure(UINT32 v,enum IntrConfig c,VOID *arg){
  if(!Resolve(v) || (c!=INTR_CONFIG_NONE && c!=INTR_CONFIG_EDGE_TRIGGER))return ERR_NOT_SUPPORTED;
  BOOLEAN enabled=FALSE;
  if(EFI_ERROR(Gic->GetInterruptSourceState(Gic,v,&enabled)) ||
      (enabled && Source(v)>=ARRAY_SIZE(Sources)))return ERR_NOT_ALLOWED;
  return EFI_ERROR(Gic->SetTriggerType(Gic,v,c==INTR_CONFIG_EDGE_TRIGGER?
    EFI_HARDWARE_INTERRUPT2_TRIGGER_EDGE_RISING:EFI_HARDWARE_INTERRUPT2_TRIGGER_LEVEL_HIGH))?ERR_IO:0;
}
STATIC InterruptIntf Interrupts={Register,Mask,Unmask,Configure};

struct timer {EFI_EVENT ev; TimerCallback cb; VOID *arg;};
STATIC VOID EFIAPI Alarm(EFI_EVENT ev,VOID *context) {
  Timer *t=context;
  if(!Stopped && t->cb)t->cb(t,(UINT32)(Now()/TICKS_MS),t->arg);
}
STATIC Timer *NewTimer(VOID){
  Timer *t=AllocateZeroPool(sizeof(*t));
  if(t && EFI_ERROR(gBS->CreateEvent(EVT_TIMER|EVT_NOTIFY_SIGNAL,TPL_CALLBACK,Alarm,t,&t->ev))){FreePool(t);return NULL;}
  return t;
}
STATIC VOID StartTimer(Timer *t,TimeDuration ms,TimerCallback cb,VOID *arg,EFI_TIMER_DELAY type) {
  if(!t || !cb)return;
  t->cb=cb;t->arg=arg;
  if(EFI_ERROR(gBS->SetTimer(t->ev,type,MAX(ms,1U)*10000ULL)))Fatal(EFI_DEVICE_ERROR);
}
STATIC VOID Once(Timer *t,TimeDuration ms,TimerCallback cb,VOID *arg){StartTimer(t,ms,cb,arg,TimerRelative);}
STATIC VOID Periodic(Timer *t,TimeDuration ms,TimerCallback cb,VOID *arg){StartTimer(t,ms,cb,arg,TimerPeriodic);}
STATIC VOID Cancel(Timer *t){if(t){gBS->SetTimer(t->ev,TimerCancel,0);t->cb=NULL;}}
STATIC TimerIntf Timers={NewTimer,Once,Periodic,Cancel};

STATIC UINT32 One(VOID){return 1;}
STATIC UINT32 Cpu(VOID){return 0;}
STATIC UINT32 Active(UINT32 cpu){return cpu==0;}
STATIC UINT32 InitOther(UINT32 mask){return 0;}
STATIC VOID Shutdown(VOID){Stopped=TRUE;}
STATIC VOID OtherPower(UINT32 mask){if(mask)PlrTrace(0,0x37,EFI_UNSUPPORTED,mask,0,0);}
STATIC INT32 Nap(UINT64 ms){return ERR_NOT_SUPPORTED;}
STATIC struct {PwrTxnNotifyFn fn;VOID *arg;} OnPower[16];
STATIC EFI_STATUS Subscribe(PwrTxnNotifyFn fn, VOID *arg){
  if(!fn)return EFI_INVALID_PARAMETER;
  for(UINTN i=0;i<ARRAY_SIZE(OnPower);i++) {
    if(OnPower[i].fn==fn)return EFI_ALREADY_STARTED;
    if(!OnPower[i].fn){OnPower[i].fn=fn;OnPower[i].arg=arg;return EFI_SUCCESS;}
  }
  return EFI_OUT_OF_RESOURCES;
}
STATIC EFI_STATUS Unsubscribe(PwrTxnNotifyFn fn){
  if(!fn)return EFI_INVALID_PARAMETER;
  for(UINTN i=0;i<ARRAY_SIZE(OnPower);i++)
    if(OnPower[i].fn==fn){OnPower[i].fn=NULL;OnPower[i].arg=NULL;return EFI_SUCCESS;}
  return EFI_NOT_FOUND;
}
STATIC CpuSchedStats *CpuStats(UINT32 cpu,CpuSchedStats *out){return NULL;}
STATIC MpCpuIntf Cpus={One,One,InitOther,Cpu,Active,One,One,Shutdown,OtherPower,OtherPower,Nap,Subscribe,Unsubscribe,CpuStats};
STATIC UINT32 Version(VOID){return VERSION;}
STATIC EFI_KERNEL_PROTOCOL Kernel={
  VERSION,&Interrupts,&Timers,&Threads,&Events,&Mutexes,&Sems,&Spins,&Cpus,&Wdog,Version,&LockOps
};
EFI_STATUS EFIAPI PlrKernelEntry(EFI_HANDLE Image,EFI_SYSTEM_TABLE *System) {
  EFI_KERNEL_PROTOCOL *found=NULL;
  EFI_STATUS s=gBS->LocateProtocol(&gEfiKernelProtocolGuid,NULL,(VOID **)&found);
  if(s==EFI_SUCCESS)return EFI_ALREADY_STARTED;
  if(s!=EFI_NOT_FOUND)return s;
  if(!PlrTraceValid() || PLR_SAVE[42]!=31 || PLR_SAVE[14]!=19200000)return EFI_UNSUPPORTED;
  s=gBS->InstallProtocolInterface(&Image,&gEfiKernelProtocolGuid,EFI_NATIVE_INTERFACE,&Kernel);
  PlrTrace(0,0x32,s,VERSION,0,0);
  return s;
}
