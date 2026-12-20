// SPDX-License-Identifier: BSD-2-Clause-Patent
// PLR110 Turnip Stage 1 userspace GPU service & IOAcceleratorES provider.
// Adapted from UniXNU-ace6t-ios27 Ace6tA829UserClient.cpp (a92ee1d8):
// - Keeps 12-slot persistent HWSCHED, StatusPage (flag 32), GetTimestamp,
//   BoCpuMapInTask (method 19), and WaitFence kIOReturnTimeout semantics.
// - Omits iOS 27 GOP handoff (0x4148u refused), CLNT: DT writes, and
//   ace6t_wdt_rebase_desktop().
// - Gated by plr-a829-uc=1; enforces a single IOAcceleratorES provider.
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <kern/clock.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <libkern/OSKextLib.h>
#include <libkern/c++/OSIterator.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/c++/OSSymbol.h>
#include <mach/kmod.h>
#include <pexpert/pexpert.h>
#include "OriginalAcceleratorABI.h"
#include "Ace6tA829Runtime.h"
#include "NativeAdrenoABI.h"
#include "PlrGpuClients.hpp"

extern "C" kmod_info_t g_kernel_kmod_info;
extern "C" bool plr_ui_gpu_thread(unsigned role,uint64_t tid);
extern "C" unsigned plr_last_hid(uint64_t cutoff,uint64_t *us);
extern "C" void proc_selfname(char *buf, int size);

namespace {
static int countAccelerators() {
    auto *dict = IOService::serviceMatching("IOAcceleratorES");
    if (!dict) return -1;
    auto *iter = IOService::getMatchingServices(dict);
    dict->release();
    if (!iter) return 0;
    int count = 0;
    while (iter->getNextObject()) ++count;
    iter->release();
    return count;
}
static unsigned gUcClientsOpened;
static unsigned gUcSubmits;
static unsigned gUcErrors[32], gUcNotes;
static bool logSample(unsigned n) {
    return n <= 4 || !(n & (n - 1));
}
static plrgpu::Observer gpuObserver;
static plrgpu::TraceLimit gpuTrace;
static uint32_t connectionCount;
static uint64_t gpuMicros(uint64_t ticks) {
    uint64_t ns=0;
    absolutetime_to_nanoseconds(ticks,&ns);
    return ns/1000;
}
static void timedClient(plrgpu::Role role,plrgpu::Stage stage,uint32_t connection,
                        IOReturn result,uint64_t begin,uint64_t locked,uint64_t end,uint64_t fence,
                        unsigned hid,uint64_t hidAt) {
    if (role==plrgpu::Other || (stage!=plrgpu::Submit && stage!=plrgpu::WaitFence)) return;
    plrgpu::Interval i{gpuMicros(begin),gpuMicros(locked),gpuMicros(end),hidAt,hid};
    unsigned reason=0;
    if (!gpuTrace.take(role,stage,i,result!=kIOReturnSuccess,reason)) return;
    IOLog("PLR gpuwait v1 role=%u stage=%u client=%u hid=%u us=%llu gate_us=%llu call_us=%llu fence=%llu rc=%x why=%u\n",
          unsigned(role),unsigned(stage),connection,i.hid,i.start,i.wait(),i.run(),fence,unsigned(result),reason);
}
static plrgpu::Role clientRole(task_t task) {
    if (task!=current_task()) return plrgpu::Other;
    char name[64] = {};
    proc_selfname(name, sizeof(name));
    return plrgpu::classify(name);
}
static void observeClient(plrgpu::Role role,plrgpu::Stage stage,IOReturn rc,bool lost) {
    plrgpu::Totals c{};
    if (gpuObserver.record(role,stage,!rc,rc==kIOReturnTimeout,c))
        IOLog("PLR gpu v1 role=%u stage=%u ok=%u fail=%u timeout=%u rc=%x lost=%u\n",
              unsigned(role),unsigned(stage),c.ok,c.failed,c.timeout,unsigned(rc),unsigned(lost));
}
static void logClientActivity(bool isSubmit,plrgpu::Role role) {
    const char *name=plrgpu::label(role);
    if (isSubmit) {
        const unsigned n = __atomic_add_fetch(&gUcSubmits, 1u, __ATOMIC_RELAXED);
        if (logSample(n) || (n & 4095u) == 0)
            IOLog("ACE6T_GPU submit #%u proc=%s\n", n, name);
    } else {
        const unsigned n = __atomic_add_fetch(&gUcClientsOpened, 1u, __ATOMIC_RELAXED);
        if (logSample(n))
            IOLog("ACE6T_GPU client #%u opened proc=%s\n", n, name);
    }
}
} // namespace

class NativeAdrenoGpuPublished : public IOService {
    OSDeclareDefaultStructors(NativeAdrenoGpuPublished)
public:
    IOReturn newUserClient(task_t, void *, UInt32, OSDictionary *, IOUserClient **) override;
};
class AGXAccelerator : public IOAcceleratorES {
    OSDeclareDefaultStructors(AGXAccelerator)
public:
    IOReturn newUserClient(task_t, void *, UInt32, OSDictionary *, IOUserClient **) override;
};
class AGXDeviceUserClient : public IOUserClient {
    OSDeclareDefaultStructors(AGXDeviceUserClient)
    task_t owner = nullptr;
    plrgpu::Role role = plrgpu::Other;
    IOLock *gate = nullptr;
    Ace6tA829Buffers buffers;
    bool closed = false, lost = false;
    uint64_t completed = 0, nextQueue = 1;
    uint32_t serial = 0;
    IOBufferMemoryDescriptor *statusMem = nullptr;
    NativeAdrenoSharedStatus *statusLine = nullptr;
    struct Queue { Queue *next; uint64_t id; } *queues = nullptr;
    void publishStatusLocked() {
        if (!statusLine) return;
        uint32_t s = __atomic_load_n(&statusLine->seq, __ATOMIC_RELAXED);
        __atomic_store_n(&statusLine->seq, s + 1u, __ATOMIC_RELEASE);
        __atomic_store_n(&statusLine->flags, lost ? NativeAdrenoStatusPoisoned : 0u, __ATOMIC_RELAXED);
        const uint32_t c = (uint32_t)completed;
        __atomic_store_n(&statusLine->submitted, c, __ATOMIC_RELAXED);
        __atomic_store_n(&statusLine->global_retired, c, __ATOMIC_RELAXED);
        __atomic_store_n(&statusLine->ring_retired[0], c, __ATOMIC_RELAXED);
        __atomic_store_n(&statusLine->ring_retired[1], c, __ATOMIC_RELAXED);
        __atomic_store_n(&statusLine->fault_epoch, lost ? 1u : 0u, __ATOMIC_RELAXED);
        __atomic_store_n(&statusLine->seq, s + 2u, __ATOMIC_RELEASE);
    }
    bool queueExists(uint64_t id) {
        if (!id) return true;
        for (Queue *q = queues; q; q = q->next) if (q->id == id) return true;
        return false;
    }
    IOReturn call(uint32_t method, IOExternalMethodArguments *a);
public:
    bool initWithTask(task_t task, void *security, UInt32 type, OSDictionary *props) override {
        if (!IOUserClient::initWithTask(task, security, type, props)) return false;
        owner = task;
        role = clientRole(task);
        serial = __atomic_add_fetch(&connectionCount,1u,__ATOMIC_RELAXED);
        gate = IOLockAlloc();
        if (!gate) return false;
        statusMem = IOBufferMemoryDescriptor::withOptions(kIODirectionInOut | kIOMemoryKernelUserShared, 4096, 4096);
        if (statusMem && statusMem->getBytesNoCopy()) {
            bzero(statusMem->getBytesNoCopy(), 4096);
            statusLine = static_cast<NativeAdrenoSharedStatus *>(statusMem->getBytesNoCopy());
            statusLine->magic = NativeAdrenoStatusPageMagic;
            statusLine->version = NativeAdrenoStatusPageVer;
        } else {
            OSSafeReleaseNULL(statusMem);
            statusLine = nullptr;
        }
        return true;
    }
    void free() override {
        if (!lost) buffers.releaseAll();
        while (queues) { Queue *q = queues; queues = q->next; IOFree(q, sizeof(*q)); }
        OSSafeReleaseNULL(statusMem);
        statusLine = nullptr;
        if (gate) IOLockFree(gate);
        IOUserClient::free();
    }
    IOReturn clientClose() override {
        IOLockLock(gate); closed = true; IOLockUnlock(gate);
        terminate(); return kIOReturnSuccess;
    }
    IOReturn externalMethod(uint32_t method, IOExternalMethodArguments *a,
        IOExternalMethodDispatch *, OSObject *, void *) override {
        const uint64_t begin=mach_absolute_time();
        // Acquire the touch mark before a long gate wait, using the original
        // absolute tick as cutoff. Commands that start mid-swipe must not
        // inherit later contacts or lose the mark on a history wrap.
        uint32_t header[2] = {};
        if (a && a->structureInput && a->structureInputSize >= sizeof(header))
            memcpy(header,a->structureInput,sizeof(header));
        const auto intent=plrgpu::stage(header[0]==0x4e544e4cu?header[1]:method);
        uint64_t hidAt=0;
        const unsigned hid=(intent==plrgpu::Submit || intent==plrgpu::WaitFence) ?
            plr_last_hid(begin,&hidAt) : 0;
        IOLockLock(gate);
        const uint64_t locked=mach_absolute_time();
        IOReturn result = kIOReturnNotOpen;
        if (!closed && !lost) {
            if (header[0] == 0x4e544e4cu) {
                method = header[1];
                if (method == UINT32_MAX && a->structureInputSize == sizeof(header) &&
                    !a->structureOutputSize) result = kIOReturnSuccess;
                else {
                    IOExternalMethodArguments forwarded = *a;
                    forwarded.structureInput = static_cast<const uint8_t *>(a->structureInput) + sizeof(header);
                    forwarded.structureInputSize -= sizeof(header);
                    result = call(method, &forwarded);
                }
            } else if (method == 0) {
                result = kIOReturnSuccess;
            } else result = call(method, a);
        }
        ace6t_a829_runtime_note(0, method);
        ace6t_a829_runtime_note(1, result);
        const bool wasLost=lost;
        const uint64_t fence=completed;
        const uint64_t end=mach_absolute_time();
        IOLockUnlock(gate);
        if (method==plrgpu::threadMethod) {
            // A profiling failure is not a failed GPU command.
            IOLog("PLR gpuack v1 us=%llu client=%u role=%u rc=%x\n",
                  gpuMicros(end),serial,unsigned(role),unsigned(result));
            return result;
        }
        const auto stage=plrgpu::stage(method);
        timedClient(role,stage,serial,result,begin,locked,end,fence,hid,hidAt);
        observeClient(role,stage,result,wasLost);
        if (result && result != kIOReturnTimeout) {
            unsigned &counter = gUcErrors[method < 31 ? method : 31];
            const unsigned n = __atomic_add_fetch(&counter, 1u, __ATOMIC_RELAXED);
            if (logSample(n))
                IOLog("ACE6T_GPU method=%u error=%x count=%u\n", method, result, n);
        }
        return result;
    }
    IOReturn clientMemoryForType(UInt32 token, IOOptionBits *options, IOMemoryDescriptor **memory) override {
        IOLockLock(gate);
        if (token == NativeAdrenoStatusPageType && !closed && statusMem && options && memory) {
            statusMem->retain();
            *memory = statusMem;
            *options = kIOMapAnywhere | kIOMapReadOnly;
            IOLockUnlock(gate);
            return kIOReturnSuccess;
        }
        if (token == 0x8290u && !closed && options && memory) {
            *memory = ace6t_a829_runtime_snapshot();
            *options = kIOMapAnywhere | kIOMapReadOnly;
            IOLockUnlock(gate);
            return *memory ? kIOReturnSuccess : kIOReturnNotReady;
        }
        auto *b = buffers.find(token);
        IOReturn status = kIOReturnBadArgument;
        if (!closed && b && b->leases && !b->imported && memory && options) {
            *memory = b->memory; (*memory)->retain();
            *options = kIOMapAnywhere | kIOMapCopybackCache;
            status = kIOReturnSuccess;
        }
        IOLockUnlock(gate); return status;
    }
};
OSDefineMetaClassAndStructors(NativeAdrenoGpuPublished, IOService)
OSDefineMetaClassAndStructors(AGXAccelerator, IOAcceleratorES)
OSDefineMetaClassAndStructors(AGXDeviceUserClient, IOUserClient)

static IOReturn newA829Client(IOService *provider, task_t task, void *security,
    UInt32 type, OSDictionary *props, IOUserClient **out) {
    if (!ace6t_a829_runtime_ready()) return kIOReturnNotReady;
    auto *client = new AGXDeviceUserClient;
    if (!client) return kIOReturnNoMemory;
    if (!client->initWithTask(task, security, type, props) ||
        !client->attach(provider) || !client->start(provider)) {
        client->release(); return kIOReturnError;
    }
    logClientActivity(false,clientRole(task));
    *out = client; return kIOReturnSuccess;
}

IOReturn NativeAdrenoGpuPublished::newUserClient(task_t task, void *security, UInt32 type,
    OSDictionary *props, IOUserClient **out) {
    const auto rc=type ? kIOReturnUnsupported : newA829Client(this, task, security, type, props, out);
    observeClient(clientRole(task),plrgpu::Open,rc,false);
    return rc;
}

IOReturn AGXAccelerator::newUserClient(task_t task, void *security, UInt32 type,
    OSDictionary *props, IOUserClient **out) {
    // Only native Adreno user clients (0x4147u). iOS 27 GOP handoff (0x4148u) is unsupported.
    const auto rc=type == 0x4147u
        ? newA829Client(this, task, security, type, props, out)
        : kIOReturnUnsupported;
    observeClient(clientRole(task),plrgpu::Open,rc,false);
    return rc;
}

IOReturn AGXDeviceUserClient::call(uint32_t method, IOExternalMethodArguments *a) {
    if (!a || a->scalarInputCount || a->scalarOutputCount ||
        a->structureInputDescriptor || a->structureOutputDescriptor) return kIOReturnBadArgument;
    auto shape = [&](size_t in, size_t out) {
        return a->structureInputSize == in && a->structureOutputSize == out &&
            (!in || a->structureInput) && (!out || a->structureOutput);
    };
    #define INPUT(T) T q{}; if (!shape(sizeof(q), 0)) return kIOReturnBadArgument; memcpy(&q,a->structureInput,sizeof(q))
    #define BOTH(T,R) T q{}; R r{}; if (!shape(sizeof(q),sizeof(r))) return kIOReturnBadArgument; memcpy(&q,a->structureInput,sizeof(q))
    #define REPLY() do {memcpy(a->structureOutput,&r,sizeof(r));return kIOReturnSuccess;} while(0)
    switch (method) {
    case plrgpu::threadMethod: {
        INPUT(plrgpu::ThreadRecord);
        if (owner!=current_task() || !plrgpu::validThread(q,role)) return kIOReturnBadArgument;
        return plr_ui_gpu_thread(unsigned(q.value[1]),q.value[0]) ? kIOReturnSuccess : kIOReturnNotReady;
    }
    case NativeAdrenoMethodGetDeviceInfo: {
        // Firmware, completion and context queues occupy global GPU VAs through 0x6040cfff.
        NativeAdrenoAbiDeviceInfo r{0x44030a20,2432*1024,0x100000,
            0x1ffffffff000ull,0x80000000ull,(1ull<<39)-0x80000000ull,
            16,6,1,6,NativeAdrenoDeviceClientIova|NativeAdrenoDeviceCachedCoherent,0};
        if (!shape(0,sizeof(r))) return kIOReturnBadArgument; REPLY();
    }
    case NativeAdrenoMethodSetPriority: {
        INPUT(NativeAdrenoAbiPriority);
        if (q.foreground>5 || q.foreground==3 || q.background>5) return kIOReturnBadArgument;
        return kIOReturnSuccess;
    }
    case NativeAdrenoMethodNote: {
        INPUT(NativeAdrenoAbiNote);
        if (q.count>NativeAdrenoNoteWords) return kIOReturnBadArgument;
        if ((q.kind & 0xffffff00u) == 0x45525200u) {
            ace6t_a829_runtime_error_text((q.kind & 0xffu) * NativeAdrenoNoteWords, q.words, q.count);
            return kIOReturnSuccess;
        }
        if (logSample(__atomic_add_fetch(&gUcNotes, 1u, __ATOMIC_RELAXED)))
            IOLog("ACE6T_GPU client note kind=%u count=%u first=%x\n",q.kind,q.count,q.words[0]);
        ace6t_a829_runtime_note(4,q.kind);
        for (unsigned i=0;i<q.count && i<3;++i) ace6t_a829_runtime_note(5+i,q.words[i]);
        return kIOReturnSuccess;
    }
    case NativeAdrenoMethodQuery: {
        // Do not advertise bit 8 (NativeAdrenoParamsClientCpuMap): Mesa Turnip
        // reads bit 8 as NativeAdrenoParamsSubmitManifest (Method 19 wire collision).
        NativeAdrenoAbiParams r{2,39,36,
            NativeAdrenoParamsHostImport|NativeAdrenoParamsOwnedCoherent|
            (statusMem ? NativeAdrenoParamsStatusPage : 0u),
            1ull<<32};
        if (!shape(0,sizeof(r))) return kIOReturnBadArgument; REPLY();
    }
    case NativeAdrenoMethodBoAlloc: {
        BOTH(NativeAdrenoAbiBoAlloc,NativeAdrenoAbiBoAllocReply);
        if (q.contiguous > 1) return kIOReturnBadArgument;
        IOReturn s = buffers.allocate(q.bytes,q.align_log2,q.contiguous,&r.handle);
        if (s) return s; REPLY();
    }
    case NativeAdrenoMethodBoImport: {
        BOTH(NativeAdrenoAbiBoImport,NativeAdrenoAbiBoAllocReply);
        IOReturn s = buffers.import(owner,q.address,q.bytes,&r.handle);
        if (s) return s; REPLY();
    }
    case NativeAdrenoMethodBoMap: {
        BOTH(NativeAdrenoAbiBoMap,NativeAdrenoAbiBoMapReply);
        if (q.reserved || q.writeback > 1 || (q.shareability != 2 && q.shareability != 3)) return kIOReturnUnsupported;
        IOReturn s = buffers.map(q.handle,q.iova,q.permissions);
        if (s) return s; r.iova = q.iova; REPLY();
    }
    case NativeAdrenoMethodBoFree: {
        INPUT(NativeAdrenoAbiBoFree);
        auto *b = buffers.find(q.handle);
        if (!b) return kIOReturnBadArgument;
        if (b->leases) return kIOReturnBusy;
        buffers.unmap(q.handle); return buffers.release(q.handle);
    }
    case NativeAdrenoMethodBoCpuMap: {
        BOTH(NativeAdrenoAbiBoCpuMap,NativeAdrenoAbiBoCpuMapReply);
        auto *b = buffers.find(q.handle);
        if (!b || b->imported || q.handle > UINT32_MAX) return kIOReturnBadArgument;
        ++b->leases; r.token = uint32_t(q.handle); r.bytes = b->bytes; REPLY();
    }
    case NativeAdrenoMethodBoCpuMapInTask: {
        BOTH(NativeAdrenoAbiBoCpuMapInTask,NativeAdrenoAbiBoCpuMapInTaskReply);
        auto *b = buffers.find(q.handle);
        if (current_task()!=owner || !b || b->imported || !b->leases ||
            q.handle>UINT32_MAX || q.token!=q.handle || q.reserved || (q.address&4095))
            return kIOReturnBadArgument;
        if (b->clientCpuMap && q.address && b->clientCpuMap->getAddress()!=q.address)
            return kIOReturnBadArgument;
        if (!b->clientCpuMap)
            b->clientCpuMap=b->memory->createMappingInTask(owner,q.address,
                kIOMapCopybackCache|(q.address?0:kIOMapAnywhere));
        if (!b->clientCpuMap) return kIOReturnNoMemory;
        r.address=b->clientCpuMap->getAddress();r.bytes=b->clientCpuMap->getSize();REPLY();
    }
    case NativeAdrenoMethodBoCpuUnmap: {
        INPUT(NativeAdrenoAbiBoCpuUnmap); auto *b = buffers.find(q.handle);
        if (!b || !b->leases || q.token != q.handle || q.reserved) return kIOReturnBadArgument;
        if (!--b->leases) OSSafeReleaseNULL(b->clientCpuMap);
        return kIOReturnSuccess;
    }
    case NativeAdrenoMethodSubmit: {
        if (!shape(sizeof(NativeAdrenoAbiSubmit),sizeof(NativeAdrenoAbiSubmitReply)))
            return kIOReturnBadArgument;
        auto *q = static_cast<const NativeAdrenoAbiSubmit *>(a->structureInput);
        if (!q->buffer_count || q->buffer_count > 128 || q->reserved ||
            !queueExists(q->queue) || q->wait_fence > completed) return kIOReturnBadArgument;
        Ace6tA829Ib stackIbs[16];
        Ace6tA829Ib *ibs = q->buffer_count <= 16
            ? stackIbs
            : static_cast<Ace6tA829Ib *>(IOMalloc(q->buffer_count * sizeof(Ace6tA829Ib)));
        if (!ibs) return kIOReturnNoMemory;
        IOReturn status = kIOReturnSuccess;
        for (unsigned i = 0; i < q->buffer_count; ++i) {
            const auto &ib = q->buffers[i];
            if (ib.bytes > UINT32_MAX || !buffers.contains(ib.handle,ib.iova,ib.bytes)) {
                status = kIOReturnBadArgument; break;
            }
            ibs[i] = {ib.iova,uint32_t(ib.bytes)};
        }
        if (!status) status = ace6t_a829_runtime_submit(&buffers,ibs,q->buffer_count,&lost);
        if (ibs != stackIbs) IOFree(ibs,q->buffer_count * sizeof(Ace6tA829Ib));
        if (status) { publishStatusLocked(); return status; }
        ++completed;
        logClientActivity(true,role); // count accepted submissions, including a completed fence
        publishStatusLocked();
        NativeAdrenoAbiSubmitReply r{completed}; REPLY();
    }
    case NativeAdrenoMethodWaitFence: {
        INPUT(NativeAdrenoAbiWaitFence);
        return q.fence && q.fence <= completed ? kIOReturnSuccess : kIOReturnTimeout;
    }
    case NativeAdrenoMethodGetTimestamp: {
        NativeAdrenoAbiTimestamp r{};
        if (!shape(0, sizeof(r))) return kIOReturnBadArgument;
        IOReturn s = ace6t_a829_runtime_timestamp(&r.ticks);
        if (s) return s;
        REPLY();
    }
    case NativeAdrenoMethodGetStatus: {
        NativeAdrenoAbiStatus r{lost ? 1ull : 0ull,0};
        if (!shape(0,sizeof(r))) return kIOReturnBadArgument; REPLY();
    }
    case NativeAdrenoMethodCreateQueue: {
        BOTH(NativeAdrenoAbiQueue,NativeAdrenoAbiQueueReply);
        if (q.queue) return kIOReturnBadArgument;
        auto *queue = static_cast<Queue *>(IOMalloc(sizeof(Queue)));
        if (!queue) return kIOReturnNoMemory;
        *queue = {queues,nextQueue++}; queues = queue; r.queue = queue->id; REPLY();
    }
    case NativeAdrenoMethodCloseQueue: {
        INPUT(NativeAdrenoAbiQueue);
        Queue **p = &queues;
        while (*p && (*p)->id != q.queue) p = &(*p)->next;
        if (!*p) return kIOReturnBadArgument;
        Queue *old = *p; *p = old->next; IOFree(old,sizeof(*old)); return kIOReturnSuccess;
    }
    case NativeAdrenoMethodSetMetadata: {
        INPUT(NativeAdrenoAbiMetadata); auto *b = buffers.find(q.handle);
        if (!b || q.bytes > sizeof(b->metadata) || q.reserved) return kIOReturnBadArgument;
        memcpy(b->metadata,q.text,q.bytes); b->metadataBytes=q.bytes; return kIOReturnSuccess;
    }
    case NativeAdrenoMethodGetMetadata: {
        BOTH(NativeAdrenoAbiMetadata,NativeAdrenoAbiMetadata); auto *b=buffers.find(q.handle);
        if (!b || q.reserved || q.bytes < b->metadataBytes) return kIOReturnBadArgument;
        r.handle=q.handle;r.bytes=b->metadataBytes;memcpy(r.text,b->metadata,r.bytes);REPLY();
    }
    default: return kIOReturnUnsupported;
    }
    #undef INPUT
    #undef BOTH
    #undef REPLY
}

extern "C" void plr_a829_userclient_static_init(void) __asm__("__GLOBAL__sub_I_PlrA829UserClient.cpp");
extern "C" bool ace6t_a829_uc_publish(void) {
    if (!ace6t_a829_runtime_ready()) return false;
    const int existing = countAccelerators();
    if (existing != 0) {
        IOLog("ACE6T_GPU IOAcceleratorES existing=%d, skipping UC publish\n", existing);
        return false;
    }
    IOReturn family = OSKextLoadKextWithIdentifier("com.apple.iokit.IOGPUFamily");
    if (family) { IOLog("ACE6T_GPU IOGPUFamily load=%x\n", family); return false; }
    const auto *key = OSSymbol::withCString("IOAcceleratorES");
    const auto *parent = key ? OSMetaClass::getMetaClassWithName(key) : nullptr;
    OSSafeReleaseNULL(key);
    if (!parent || parent->getClassSize() != sizeof(IOService)) return false;
    static unsigned ucRegistered;
    unsigned fresh = 0;
    if (__atomic_compare_exchange_n(&ucRegistered, &fresh, 1u, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        void *handle = OSMetaClass::preModLoad(g_kernel_kmod_info.name);
        if (!handle) { __atomic_store_n(&ucRegistered, 0u, __ATOMIC_RELEASE); return false; }
        plr_a829_userclient_static_init();
        if (OSMetaClass::postModLoad(handle)) return false;
        __atomic_store_n(&ucRegistered, 2u, __ATOMIC_RELEASE);
    } else if (fresh != 2u) {
        return false;
    }
    auto *host = IOService::getResourceService();
    auto *service = new NativeAdrenoGpuPublished;
    if (!host || !service || !service->init() || !service->attach(host) || !service->start(host)) {
        OSSafeReleaseNULL(service);
        return false;
    }
    service->setName("NativeAdrenoGpuPublished");
    service->setProperty("NativeSandboxGrantProcess", "*");
    service->registerService();
    auto *accelerator = new AGXAccelerator;
    if (!accelerator || accelerator->getMetaClass()->getSuperClass() != parent ||
        !accelerator->init() || !accelerator->attach(host) || !accelerator->start(host)) {
        OSSafeReleaseNULL(accelerator);
        service->terminate();
        service->release();
        IOLog("ACE6T_GPU accelerator publication failed\n");
        return false;
    }
    accelerator->setProperty("MetalPluginName", "NativeAdrenoMetal");
    accelerator->setProperty("NativeSandboxGrantProcess", "*");
    accelerator->setName("NativeAdrenoA829");
    accelerator->registerService(kIOServiceSynchronous);
    const int count = countAccelerators();
    ace6t_a829_runtime_note(0, 0x505542);
    IOLog("ACE6T_GPU user service published matches=%d\n", count);
    return count == 1;
}
