/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "PlrMedia.h"
#include <Guid/FileInfo.h>
#include "PlrSpecs.inc"
extern VOID EFIAPI DarwinFlush(UINT64,UINT64);
#ifdef PLR_DIRECT_USB
#include "CableRead.inc"
#endif
static int okDisk(const PlrMedia *m){
    return m && m->root && m->disk && m->disk->Media && m->disk->Media->MediaPresent &&
        m->disk->Media->MediaId==m->mediaID && m->disk->Media->RemovableMedia;
}
int PlrCloseMedia(PlrMedia *m){
    if(!m)return 0;
#ifdef PLR_DIRECT_USB
    if(m->cable)return endCable(m);
    if(m->boot && m->boot->producerActive)return 0;
#endif
    EFI_FILE_PROTOCOL *f=m->file;
    m->file=NULL;
    EFI_FILE_PROTOCOL *root=m->root;
    m->root=NULL;
    int ok=!f || (f->Close && f->Close(f)==EFI_SUCCESS);
    if(root && (!root->Close || root->Close(root)!=EFI_SUCCESS))ok=0;
    if(m->bounce){
        if(!m->bs || m->bs->FreePool(m->bounce)!=EFI_SUCCESS)ok=0;
        m->bounce=NULL;
    }
    m->disk=NULL;
    return ok;
}
static int openPart(PlrMedia *m,uint32_t i){
    CHAR16 path[]=L"\\PLR110\\V00.BIN";
    path[9]=(CHAR16)('0'+i/10);
    path[10]=(CHAR16)('0'+i%10);
    EFI_FILE_PROTOCOL *f=NULL;
    if(!m->root->Open || m->root->Open(m->root,&f,path,EFI_FILE_MODE_READ,0)!=EFI_SUCCESS || !f)return 0;
    m->file=f;
    if(!f->Read || !f->GetInfo || !f->Close)return 0;
    union {EFI_FILE_INFO entry;UINT8 bytes[768];} info;
    UINTN n=sizeof(info);
    if(f->GetInfo(f,&gEfiFileInfoGuid,&n,&info)!=EFI_SUCCESS ||
       n<sizeof(EFI_FILE_INFO) || n>sizeof(info) ||
       info.entry.Size>n || info.entry.Size<SIZE_OF_EFI_FILE_INFO ||
       info.entry.Attribute&EFI_FILE_DIRECTORY || info.entry.FileSize!=PlrSpecs[i].n)return 0;
    return 1;
}
int PlrReadSegment(void *ctx,uint32_t i,uint64_t off,uint8_t *dst,size_t n){
    PlrMedia *m=ctx;
    if(!okDisk(m) || !dst || !n || n>m->bounceBytes || !m->bounce ||
       i>=PLR_FW_IMAGES || i!=m->slot || off!=m->next || off>=PlrSpecs[i].n ||
       n>PlrSpecs[i].n-off)return 0;
    if(!off && (m->file || !openPart(m,i) || !okDisk(m)))return 0;
    UINTN actual=n;
    if(!m->file || m->file->Read(m->file,&actual,m->bounce)!=EFI_SUCCESS || actual!=n || !okDisk(m))return 0;
    /* The storage driver gets only the separate bounce allocation. */
    for(size_t j=0;j<n;j++)dst[j]=((const uint8_t *)m->bounce)[j];
    m->next+=n;
    if(m->next==PlrSpecs[i].n){
        EFI_FILE_PROTOCOL *f=m->file;
        m->file=NULL;
        if(f->Close(f)!=EFI_SUCCESS || !okDisk(m))return 0;
        ++m->slot;m->next=0;
    }
    return 1;
}
static uint8_t *mapped(void *ctx,uint32_t i,uint64_t at,uint64_t size){
    PlrMedia *m=ctx;
    if(!m || !m->boot || i>=PLR_FW_COUNT || !at || at>UINTPTR_MAX-size)return NULL;
    const PlrAllocation *a=&m->boot->allocation;
    const PLR_FW_RANGE *r=&a->plan.ranges[i];
    if(!(a->pending&(1ULL<<i)) || r->at!=at || r->bytes!=size || r->slot!=i || size!=PlrSpecs[i].size)return NULL;
    // Check actual EL1 translation and Normal WB memory attributes.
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
    return (uint8_t *)(UINTN)at;
}
static int syncSlot(void *ctx,uint32_t i,uint8_t *ptr,size_t n){
    PlrMedia *m=ctx;
    if(!ptr || !m || !m->boot || i>=PLR_FW_COUNT)return 0;
    PlrLifetime *l=&m->boot->life;
    if(!(l->offered&(1ULL<<i)) || (l->clean&(1ULL<<i)) ||
        l->starts[i]!=(UINTN)ptr || l->sizes[i]!=n)return 0;
    DarwinFlush((UINTN)ptr,n);
    l->clean|=1ULL<<i;
    return 1;
}
/* Resolve FS, device path and BlockIO on the same handle. Never probe UFS
 * for filenames. A USB device path is necessary, RMB alone is ambiguous. */
#include <Protocol/DevicePath.h>
#ifndef PLR_DIRECT_USB
static int usbPath(const EFI_DEVICE_PATH_PROTOCOL *node){
    int usb=0;
    for(unsigned i=0;node && i<64;i++){
        unsigned n=node->Length[0]+256u*node->Length[1];
        if(n<sizeof(*node) || n>1024 || (UINTN)node>MAX_UINTN-n)return 0;
        if(node->Type==END_DEVICE_PATH_TYPE)
            return node->SubType==END_ENTIRE_DEVICE_PATH_SUBTYPE && n==sizeof(*node) && usb;
        if(node->Type==MESSAGING_DEVICE_PATH && node->SubType==MSG_USB_DP){
            if(n!=sizeof(USB_DEVICE_PATH))return 0;
            usb=1;
        }
        node=(const EFI_DEVICE_PATH_PROTOCOL *)((const UINT8 *)node+n);
    }
    return 0;
}
#endif
int PlrGetInput(PlrMedia *m,PlrBoot *b,EFI_BOOT_SERVICES *bs,
                PlrStreamOps *ops,const PlrSpec **spec){
    if(!m || !b || !bs || !bs->LocateHandleBuffer || !bs->HandleProtocol ||
       !bs->FreePool || !bs->AllocatePool || !ops || !spec || m->root || m->file ||
       m->slot || m->next || m->bounce || m->bs)return 0;
#ifdef PLR_DIRECT_USB
    if(m->cable || m->usbBytes || m->usbBlocks || !bs->SetWatchdogTimer)return 0;
    m->bs=bs;m->boot=b;
    // Direct mode starts the producer on the first read, after all allocations.
    if(b->producerActive || b->producerClosed)return 0;
    *ops=(PlrStreamOps){m,mapped,readCable,PlrDigest,syncSlot};
    *spec=PlrSpecs;
    return 1;
#else
    EFI_HANDLE *handles=NULL;
    UINTN count=0;
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs=NULL;
    static EFI_GUID pathGuid=EFI_DEVICE_PATH_PROTOCOL_GUID;
    if(bs->LocateHandleBuffer(ByProtocol,&gEfiSimpleFileSystemProtocolGuid,NULL,&count,&handles)!=EFI_SUCCESS ||
       !handles)return 0;
    for(UINTN i=0;count<=256 && i<count;i++){
        EFI_DEVICE_PATH_PROTOCOL *path=NULL;
        EFI_BLOCK_IO_PROTOCOL *disk=NULL;
        EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *vol=NULL;
        if(bs->HandleProtocol(handles[i],&pathGuid,(VOID **)&path)!=EFI_SUCCESS || !usbPath(path) ||
           bs->HandleProtocol(handles[i],&gEfiBlockIoProtocolGuid,(VOID **)&disk)!=EFI_SUCCESS ||
           !disk || !disk->Media || !disk->Media->MediaPresent || !disk->Media->RemovableMedia ||
           bs->HandleProtocol(handles[i],&gEfiSimpleFileSystemProtocolGuid,(VOID **)&vol)!=EFI_SUCCESS ||
           !vol || !vol->OpenVolume)continue;
        if(fs){fs=NULL;break;}
        fs=vol;m->disk=disk;m->mediaID=disk->Media->MediaId;
    }
    if(bs->FreePool(handles)!=EFI_SUCCESS || !fs)return 0;
    m->bs=bs;m->boot=b;
    if(fs->OpenVolume(fs,&m->root)!=EFI_SUCCESS || !okDisk(m) || !m->root->Close)return 0;
    m->bounceBytes=4ULL<<20;
    if(bs->AllocatePool(EfiLoaderData,m->bounceBytes,&m->bounce)!=EFI_SUCCESS || !m->bounce)return 0;
    *ops=(PlrStreamOps){m,mapped,PlrReadSegment,PlrDigest,syncSlot};
    *spec=PlrSpecs;
    return 1;
#endif
}
