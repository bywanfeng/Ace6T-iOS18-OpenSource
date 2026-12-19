/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Phone asks for each block. The host can provide data only, never
 * filenames, physical addresses, lengths, commands or executable callbacks.
 */
#include "PlrCable.h"
#include "PlrSession.h"
static int progress(PlrMedia *m){
    return m->bs && m->bs->SetWatchdogTimer &&
           m->bs->SetWatchdogTimer(45,0x10001,0,NULL)==EFI_SUCCESS;
}
static int requestBlock(PlrMedia *m,uint32_t i,uint64_t off,uint8_t *dst,UINTN len){
    uint8_t req[64]={'P','L','R','1','8','U','S','B'};
    PlrFwWrite(req+8,4,i); PlrFwWrite(req+12,4,len);
    PlrFwWrite(req+16,8,off); PlrFwWrite(req+24,8,PlrSpecs[i].n);
    for(unsigned k=0;k<32;k++)req[32+k]=PlrSpecs[i].sha[k];
    PlrSession *link=m->cable;
    if(!link || !link->owner || link->closed || link->failed)return 0;
    if(!link->send(link->owner,req,sizeof(req)) || !link->receive(link->owner,dst,len)){
        link->failed=1;return 0;
    }
    m->usbBytes+=len;m->usbBlocks++;
    return progress(m);
}
static int readCable(void *ctx,uint32_t i,uint64_t off,uint8_t *dst,size_t n){
    PlrMedia *m=ctx;
    if(!m || !m->bs || !m->boot || !dst || !n || n>(4U<<20) || i!=m->slot || i>=PLR_FW_IMAGES ||
       m->next!=off || off>=PlrSpecs[i].n || (off&(PLR_CABLE_MAX-1)) ||
       n>PlrSpecs[i].n-off || (n<PlrSpecs[i].n-off && n!=(4U<<20)))return 0;
    if(!m->cable){
        if(i || off || m->boot->producerActive || m->boot->producerClosed)return 0;
        m->boot->producerActive=1;
        PlrSession *link=NULL;
        EFI_GUID guid=PLR_SESSION_GUID;
        if(m->bs->LocateProtocol(&guid,NULL,(VOID **)&link)!=EFI_SUCCESS || !link ||
           !link->owner || link->closed || link->failed || link->nonce!=m->boot->journal.epoch)return 0;
        m->cable=link;
        m->boot->life.usbRx=link->rx;m->boot->life.usbTx=link->tx;
        if(!PlrLog(link,5,0,m->boot->allocation.pending,m->boot->life.offered,0,0))return 0;
    }
    if(!m->boot->producerActive || m->boot->producerClosed)return 0;
    while(n){
        UINTN len=n>PLR_CABLE_MAX?PLR_CABLE_MAX:n;
        if(!requestBlock(m,i,m->next,dst,len))return 0;
        m->next+=len;n-=len;dst+=len;
    }
    if(m->next==PlrSpecs[i].n){m->slot++;m->next=0;}
    return 1;
}
static int endCable(PlrMedia *m){
    int ok=0;
    PlrSession *link=m->cable;
    if(m->boot && m->boot->transfer.ready && m->slot==PLR_FW_IMAGES && !m->next &&
       m->boot->transfer.bytes==m->usbBytes){
        uint8_t done[64]={'P','L','R','1','8','E','N','D'};
        PlrFwWrite(done+8,4,m->slot);PlrFwWrite(done+12,4,m->usbBlocks);
        PlrFwWrite(done+16,8,m->usbBytes);
        ok=link && link->owner && !link->failed && link->send(link->owner,done,sizeof(done));
    }
    if(!ok)PlrLog(link,0xe5,EFI_LOAD_ERROR,m->slot,m->next,m->usbBytes,m->usbBlocks);
    int closed=PlrStopSession(link);
    m->cable=NULL;
    if(!closed || !m->boot || !m->boot->producerActive)return 0;
    m->boot->producerActive=0;
    m->boot->producerClosed=1;
    m->boot->life.closed=1;
    m->boot->life.streamBytes=m->usbBytes;
    m->boot->life.requests=m->usbBlocks;
    return ok && progress(m);
}
