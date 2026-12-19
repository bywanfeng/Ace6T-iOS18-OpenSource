/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Host-only EFI services. Only read-only opens and RAM-backed page allocations. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <sys/mman.h>
#undef NULL
#include "PlrMedia.h"
#include <Guid/FileInfo.h>
#include <Protocol/DevicePath.h>
#include "PlrSpecs.inc"

EFI_GUID gEfiSimpleFileSystemProtocolGuid=EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
EFI_GUID gEfiBlockIoProtocolGuid=EFI_BLOCK_IO_PROTOCOL_GUID;
EFI_GUID gEfiFileInfoGuid=EFI_FILE_INFO_ID;
static EFI_GUID pathguid=EFI_DEVICE_PATH_PROTOCOL_GUID;
enum Mode {Good,NoUSB,Fixed,TwoUSB,NoMedia,NoPool,WrongSize,ShortRead,Swap,IOError,CloseFail,BadDigest};
static enum Mode mode;
static unsigned files,roots,pools,readCount,flushCount;
static FILE *part;
static EFI_FILE_PROTOCOL root,handle;
static EFI_BLOCK_IO_MEDIA medium;
static EFI_BLOCK_IO_PROTOCOL disk;
static EFI_SIMPLE_FILE_SYSTEM_PROTOCOL fs;
static UINT8 path[]={3,5,6,0,1,0,127,255,4,0};
static int target,internal;
static PlrMedia media;
static PlrBoot boot;
static EFI_MEMORY_DESCRIPTOR descriptors[41];
static unsigned held;
static uintptr_t storage;
static const uint64_t span=9ULL<<30;
static EFI_STATUS EFIAPI openroot(EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *s,EFI_FILE_PROTOCOL **p){
    assert(s==&fs && !roots);*p=&root;roots++;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI closefile(EFI_FILE_PROTOCOL *h){
    if(h==&root){assert(roots==1 && !files);roots--;return EFI_SUCCESS;}
    assert(h==&handle && files==1 && !fclose(part));
    part=NULL;files--;return mode==CloseFail?EFI_DEVICE_ERROR:EFI_SUCCESS;
}
static EFI_STATUS EFIAPI openfile(EFI_FILE_PROTOCOL *r,EFI_FILE_PROTOCOL **p,CHAR16 *name,UINT64 access,UINT64 attrs){
    char text[64]={0},expected[64],host[96];
    assert(r==&root && roots==1 && !files && access==EFI_FILE_MODE_READ && !attrs);
    for(int i=0;i<63 && name[i];i++){assert(name[i]<=127);text[i]=(char)name[i];}
    snprintf(expected,sizeof expected,"\\PLR110\\V%02u.BIN",media.slot);
    assert(!strcmp(text,expected));
    snprintf(host,sizeof host,"work/fw-d74/out/media/PLR110/V%02u.BIN",media.slot);
    part=fopen(host,"rb");assert(part);files++;*p=&handle;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI getinfo(EFI_FILE_PROTOCOL *h,EFI_GUID *id,UINTN *n,VOID *buf){
    assert(h==&handle && id==&gEfiFileInfoGuid && *n>=sizeof(EFI_FILE_INFO));
    EFI_FILE_INFO *info=buf;memset(info,0,sizeof(*info));
    assert(!fseek(part,0,SEEK_END));long size=ftell(part);rewind(part);assert(size>0);
    info->Size=*n=sizeof(*info);info->FileSize=size+(mode==WrongSize);
    return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI readfile(EFI_FILE_PROTOCOL *h,UINTN *n,VOID *buf){
    assert(h==&handle && buf==media.bounce && *n && *n<=(4ULL<<20));
    readCount++;
    if(mode==IOError)return EFI_DEVICE_ERROR;
    if(mode==ShortRead)(*n)--;
    if(mode==Swap)medium.MediaId++;
    assert(fread(buf,1,*n,part)==*n);
    if(mode==BadDigest)((UINT8 *)buf)[0]^=1;
    return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI alloc(EFI_MEMORY_TYPE t,UINTN size,VOID **base){
    assert(t==EfiLoaderData);
    if(mode==NoPool && size==(4u<<20))return EFI_OUT_OF_RESOURCES;
    *base=malloc(size);assert(*base);pools++;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI drop(VOID *p){assert(p && pools);free(p);pools--;return EFI_SUCCESS;}
static EFI_STATUS EFIAPI locate(EFI_LOCATE_SEARCH_TYPE t,EFI_GUID *g,VOID *key,UINTN *n,EFI_HANDLE **list){
    assert(t==ByProtocol && g==&gEfiSimpleFileSystemProtocolGuid && !key);
    *n=mode==TwoUSB?3:2;
    assert(!alloc(EfiLoaderData,sizeof(EFI_HANDLE)*3,(VOID **)list));
    (*list)[0]=&internal;(*list)[1]=(*list)[2]=&target;return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI protocol(EFI_HANDLE h,EFI_GUID *id,VOID **p){
    if(h==&internal || mode==NoUSB){
        assert(!memcmp(id,&pathguid,sizeof(pathguid)));
        *p=path+6;return EFI_SUCCESS;
    }
    assert(h==&target);
    if(!memcmp(id,&pathguid,sizeof(pathguid)))*p=path;
    else if(id==&gEfiSimpleFileSystemProtocolGuid)*p=&fs;
    else {assert(id==&gEfiBlockIoProtocolGuid);*p=&disk;}
    return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI getmap(UINTN *n,EFI_MEMORY_DESCRIPTOR *m,UINTN *key,UINTN *stride,UINT32 *version){
    assert(*n>=2*sizeof(*m));*n=2*sizeof(*m);*key=1;*stride=sizeof(*m);*version=1;
    m[0]=(EFI_MEMORY_DESCRIPTOR){.Type=EfiLoaderCode,.PhysicalStart=4ULL<<30,.NumberOfPages=1u<<20,.Attribute=EFI_MEMORY_WB};
    m[1]=(EFI_MEMORY_DESCRIPTOR){.Type=EfiConventionalMemory,.PhysicalStart=storage,.NumberOfPages=span>>12,.Attribute=EFI_MEMORY_WB};
    descriptors[0]=m[0];return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI pages(EFI_ALLOCATE_TYPE how,EFI_MEMORY_TYPE t,UINTN n,EFI_PHYSICAL_ADDRESS *p){
    assert(how==AllocateAddress && t==EfiLoaderData && *p>=storage && n && *p+n*4096<=storage+span && held<40);
    descriptors[++held]=(EFI_MEMORY_DESCRIPTOR){.Type=t,.PhysicalStart=*p,.NumberOfPages=n,.Attribute=EFI_MEMORY_WB};
    return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI release(EFI_PHYSICAL_ADDRESS p,UINTN n){
    for(unsigned i=1;i<=40;i++)if(descriptors[i].PhysicalStart==p && descriptors[i].NumberOfPages==n && descriptors[i].Type==EfiLoaderData){
        descriptors[i].Type=EfiConventionalMemory;assert(held);held--;return EFI_SUCCESS;
    }
    abort();
}
VOID EFIAPI DarwinFlush(UINT64 address,UINT64 n){
    /* The host cannot issue an EL1 cache flush. Verify the range instead. */
    assert(flushCount<40 && boot.allocation.plan.ranges[flushCount].at==address && PlrSpecs[flushCount].size==n);
    uint8_t *p=(uint8_t *)(uintptr_t)address;
    assert(!p[n-1] || PlrSpecs[flushCount].n==n);
    flushCount++;
}
static EFI_BOOT_SERVICES services={
 .LocateHandleBuffer=locate,.HandleProtocol=protocol,.AllocatePool=alloc,.FreePool=drop,
 .GetMemoryMap=getmap,.AllocatePages=pages,.FreePages=release
};
static void init(enum Mode which){
    assert(!files && !roots && !pools && !held);
    mode=which;media=(PlrMedia){0};memset(&boot,0,sizeof boot);
    disk.Media=&medium;medium.MediaPresent=mode!=NoMedia;medium.MediaId=77;medium.RemovableMedia=mode!=Fixed;
    fs.OpenVolume=openroot;root.Open=openfile;root.Close=closefile;
    handle.Read=readfile;handle.GetInfo=getinfo;handle.Close=closefile;
    readCount=flushCount=0;
}
static void cleanup(void){
    assert(PlrBootDrop(&boot,&services));
    assert(PlrCloseMedia(&media) && !files && !roots && !pools && !held && !boot.journal.live);
}
int main(int argc,char **argv){
    int full=argc==2 && !strcmp(argv[1],"--full");
    assert(full || argc==1);
    FILE *f=fopen("port-d74/plr110.adt","rb");assert(f && !fseek(f,0,SEEK_END));
    size_t length=ftell(f);rewind(f);uint8_t *tree=malloc(length),*copy=malloc(length);
    assert(fread(tree,1,length,f)==length);fclose(f);memcpy(copy,tree,length);
    uint8_t *ram=mmap((void *)(uintptr_t)(64ULL<<30),span+16384,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);
    assert(ram!=MAP_FAILED);storage=((uintptr_t)ram+16383)&~(uintptr_t)16383;
    assert(storage>=8ULL<<30);
    PlrStreamOps ops;const PlrSpec *spec;
    PlrSpan xnu={4ULL<<30,4ULL<<30},video={0xfc800000,5120*2800};
    for(enum Mode i=NoUSB;i<=BadDigest;i++){
        init(i);
        int rc=PlrGetInput(&media,&boot,&services,&ops,&spec);
        if(i<=NoPool)assert(!rc);
        else{
            assert(rc && !PlrBootPrepare(&boot,&services,xnu,video,99,spec,ops,tree,length));
            assert(!boot.transfer.ready && !held && !memcmp(copy,tree,length));
        }
        cleanup();
    }
    init(Good);assert(PlrGetInput(&media,&boot,&services,&ops,&spec));
    uint8_t byte;
    assert(!ops.read(&media,1,0,&byte,1) && !ops.read(&media,0,1,&byte,1) && !ops.read(&media,0,0,&byte,0));
    assert(!ops.map(&media,0,storage,PlrSpecs[0].size) && !readCount);cleanup();
    puts("EFI host media: 11 discovery, read and digest faults plus order, size and mapping checks passed");
    if(full){
        init(Good);assert(PlrGetInput(&media,&boot,&services,&ops,&spec));
        assert(PlrBootPrepare(&boot,&services,xnu,video,99,spec,ops,tree,length));
        assert(held==40 && flushCount==40 && media.slot==38 && readCount==2070 && boot.transfer.bytes==8659980407ULL);
        assert(PlrCloseMedia(&media) && !pools && !roots && !files);
        for(unsigned i=0;i<2;i++){
            assert(PlrBootFinish(&boot,descriptors,sizeof descriptors,sizeof(*descriptors),1));
            assert(boot.record && PlrFwRead(boot.record,8)==PLR_FW_TAG);
        }
        printf("EFI host media: %llu bytes, %u file reads, %u ranges, two final maps\n",(unsigned long long)boot.transfer.bytes,readCount,flushCount);
        cleanup();assert(!memcmp(copy,tree,length));
    }
    free(tree);free(copy);assert(!munmap(ram,span+16384));
    return 0;
}
