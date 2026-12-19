from pathlib import Path
D=Path(__file__).resolve().parent
W=D.parent
F=D/'fw'
def put(p,t):
    if not p.exists() or p.read_text()!=t:p.write_text(t)
def replace(t,a,b):
    if t.count(a)!=1:raise ValueError(a)
    return t.replace(a,b)
def cut(t,a,b,new):
    first=t.index(a)
    return t[:first]+new+t[t.index(b,first):]
def src(p):return (W/p).read_text()
s=src('plr-cable/PlrCable.c')
# C362: a 1 MiB bulk write took about 23 ms, but receive + byte copy
# took 189 ms. Reuse Mu's alignment-aware CopyMem on completed buffers.
s=cut(s,'static VOID copyBytes(', 'static int matching(', '#include <Library/BaseMemoryLib.h>\n')
s=s.replace('copyBytes(', 'CopyMem(')
# Both 7860 and 8fef lost USB at 23.9s. Only bound initial enumeration.
s=replace(s,'#define ENUM_MS 30000u','#define ENUM_MS 14000u')
s=replace(s,'  VOID *start;', '''  EFI_STATUS (EFIAPI *start)(const VOID *,const VOID **,const VOID *,const VOID *,UINT8,const VOID **);''')
s=cut(s,'static const UINT8 ssdev[]','#define INTERFACE','')
s=cut(s,'static const UINT8 ss[]','static const UINT8 qual[]','')
s=cut(s,'static const VOID *cfg[]={hs}', 'static EFI_GUID id=', 'static const VOID *cfg[]={hs};\n')
s=replace(s,'if(!p->startEx ||','if(!p->start ||')
s=replace(s,'p->startEx(&descriptors)','p->start(dev,cfg,qual,bos,4,strings)')
s=replace(s,'static const UINT8 bos[]={5,15,22,0,2,7,16,2,0,0,0,0,10,16,3,0,14,0,1,7,0x65,0};',
            'static const UINT8 bos[]={5,15,12,0,1,7,16,2,0,0,0,0};')
s=replace(s,'typedef union {','''typedef struct { EFI_GUID id; UINTN version, length; VOID *context; } OemData;
_Static_assert(sizeof(OemData)==40 && OFFSET_OF(OemData,context)==32,"QCOM OEM layout");
typedef union {
  OemData oem;''')
s=replace(s,'  UINTN length;','  UINTN length;\n  EFI_STATUS error;')
s=cut(s,'/* The firmware calls','/* EFIUsbDevice.h',(D/'PlrUsbWait.h').read_text())
s=replace(s,'  if(!waitFor(c,ENUM_MS,0)) goto failed;','''  if((UINTN)c->rx>0x100000000ULL-PLR_CABLE_MAX ||
     (UINTN)c->tx>0x100000000ULL-PLR_CABLE_MAX)goto failed;
  if(!waitFor(c,ENUM_MS,0)) goto failed;''')
s+='''\nint PlrCableBuffers(void *context,UINT64 *rx,UINT64 *tx) {
  Cable *c=&cable;
  if(context!=c || !rx || !tx || !c->open || c->closed || c->fault || c->pending)return 0;
  *rx=(UINTN)c->rx;*tx=(UINTN)c->tx;return 1;
}\n'''
put(F/'PlrCable.c',s)
put(F/'PlrCable.h',src('plr-cable/PlrCable.h')+'\nint PlrCableBuffers(void *,UINT64 *,UINT64 *);\n')
s=src('fw-d74/cable/CableRead.inc')
s=replace(s,'#include "PlrCable.h"', '#include "PlrCable.h"\n#include "PlrSession.h"')
s=replace(s,'    if(!PlrCableSend(m->cable,req,sizeof(req)) || !PlrCableReceive(m->cable,dst,len))return 0;','''    PlrSession *link=m->cable;
    if(!link || !link->owner || link->closed || link->failed)return 0;
    if(!link->send(link->owner,req,sizeof(req)) || !link->receive(link->owner,dst,len)){
        link->failed=1;return 0;
    }''')
s=replace(s,'        m->cable=PlrCableOpen(m->bs);\n        if(!m->cable)return 0;','''        PlrSession *link=NULL;
        EFI_GUID guid=PLR_SESSION_GUID;
        if(m->bs->LocateProtocol(&guid,NULL,(VOID **)&link)!=EFI_SUCCESS || !link ||
           !link->owner || link->closed || link->failed || link->nonce!=m->boot->journal.epoch)return 0;
        m->cable=link;
        m->boot->life.usbRx=link->rx;m->boot->life.usbTx=link->tx;
        if(!PlrLog(link,5,0,m->boot->allocation.pending,m->boot->life.offered,0,0))return 0;''')
s=replace(s,'    int ok=0;', '    int ok=0;\n    PlrSession *link=m->cable;')
s=replace(s,'        ok=PlrCableSend(m->cable,done,sizeof(done));','''        ok=link && link->owner && !link->failed && link->send(link->owner,done,sizeof(done));''')
s=replace(s,'    int closed=PlrCableClose(m->cable);','''    if(!ok)PlrLog(link,0xe5,EFI_LOAD_ERROR,m->slot,m->next,m->usbBytes,m->usbBlocks);
    int closed=PlrStopSession(link);''')
s=replace(s,'    m->boot->producerClosed=1;','''    m->boot->producerClosed=1;
    m->boot->life.closed=1;
    m->boot->life.streamBytes=m->usbBytes;
    m->boot->life.requests=m->usbBlocks;''')
put(F/'CableRead.inc',s)
s=src('fw-d74/PlrBoot.h').replace('#include "PlrReceipt.h"','#include "PlrLifetime.h"').replace('    PlrJournal journal;','    PlrLifetime life;\n    PlrJournal journal;')
put(F/'PlrBoot.h',s)
s=src('fw-d74/PlrMedia.c')
s=replace(s,'    return (uint8_t *)(UINTN)at;', '''    // Check actual EL1 translation and Normal WB memory attributes.
    // Split into 4 KiB probes so a split EFI block cannot hide an alias.
    PlrLifetime *l=&m->boot->life;
    if(l->offered&(1ULL<<i))return NULL;
    UINT64 saved;
    __asm__ volatile("mrs %0, par_el1":"=r"(saved));
    int good=1;
    for(uint64_t page=at;page<at+size;page+=4096){
        UINT64 result;
        __asm__ volatile("at s1e1w, %1; isb; mrs %0, par_el1":"=r"(result):"r"(page):"memory");
        if((result&1) || (result&0xfffffffff000ULL)!=page || (result>>56)!=0xff){good=0;break;}
    }
    __asm__ volatile("msr par_el1, %0; isb"::"r"(saved):"memory");
    if(!good)return NULL;
    l->offered|=1ULL<<i;l->starts[i]=at;l->sizes[i]=size;
    return (uint8_t *)(UINTN)at;''')
s=replace(s,'    if(!ptr || mapped(ctx,i,(UINTN)ptr,n)!=ptr)return 0;\n    DarwinFlush((UINTN)ptr,n);','''    PlrMedia *m=ctx;
    if(!ptr || !m || !m->boot || i>=PLR_FW_COUNT)return 0;
    PlrLifetime *l=&m->boot->life;
    if(!(l->offered&(1ULL<<i)) || (l->clean&(1ULL<<i)) ||
        l->starts[i]!=(UINTN)ptr || l->sizes[i]!=n)return 0;
    DarwinFlush((UINTN)ptr,n);
    l->clean|=1ULL<<i;''')
put(F/'PlrMedia.c',s)
