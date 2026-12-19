// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "PlrBoot.h"
#include <assert.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
typedef struct {EFI_MEMORY_DESCRIPTOR desc;UINT64 padding;} HostDesc;
static HostDesc final[1+PLR_FW_COUNT];
static PlrBoot b;
static uint8_t *buffers[PLR_FW_COUNT];
static unsigned count=0,freed=0;
static EFI_STATUS alloc(int addr,int type,UINTN pages,EFI_PHYSICAL_ADDRESS *start){
    assert(addr==AllocateAddress && type==EfiLoaderData && count<PLR_FW_COUNT && pages);
    final[++count].desc=(EFI_MEMORY_DESCRIPTOR){.Type=2,.PhysicalStart=*start,.NumberOfPages=pages,.Attribute=8};
    return 0;
}
static EFI_STATUS drop(UINT64 pa,UINTN pages){
    for(unsigned i=1;i<=count;i++){
        EFI_MEMORY_DESCRIPTOR *m=&final[i].desc;
        if(m->PhysicalStart==pa && m->NumberOfPages==pages && m->Type==2){m->Type=7;freed++;return 0;}
    }
    abort();
}
static EFI_STATUS pool(int type,UINTN bytes,void **v){assert(type==2);*v=calloc(1,bytes);return !*v;}
static EFI_STATUS unpool(void *v){free(v);return 0;}
static EFI_STATUS map(UINTN *bytes,EFI_MEMORY_DESCRIPTOR *ptr,UINTN *key,UINTN *stride,UINT32 *version){
    HostDesc *m=(HostDesc *)ptr;
    assert(*bytes>=2*sizeof(*m));
    *bytes=2*sizeof(*m);*key=1;*stride=sizeof(*m);*version=1;
    m[0].desc=(EFI_MEMORY_DESCRIPTOR){.Type=1,.PhysicalStart=4ULL<<30,.NumberOfPages=1<<20,.Attribute=8};
    m[1].desc=(EFI_MEMORY_DESCRIPTOR){.Type=7,.PhysicalStart=12ULL<<30,.NumberOfPages=1<<19,.Attribute=8};
    final[0]=m[0];
    return 0;
}
static uint8_t *resolve(void *ctx,uint32_t i,uint64_t pa,uint64_t n){
    assert(!ctx && pa && !buffers[i]);
    assert(!posix_memalign((void **)&buffers[i],16384,n));
    return buffers[i];
}
static int load(void *ctx,uint32_t i,uint64_t off,uint8_t *p,size_t n){
    assert(!ctx && i<38 && !off && n==1);
    if(getenv("PLR_TEST_DISCONNECT") && i==7) {
        b.producerActive=1;
        return 0;
    }
    *p=(uint8_t)(i+1);return 1;
}
/* Synthetic checksum for state-machine tests only. Real replay uses SHA-256. */
static int check(const void *p,size_t n,uint8_t out[32]){
    assert(n==1);memset(out,*(const uint8_t *)p,32);return 1;
}
static int flush(void *ctx,uint32_t i,uint8_t *p,size_t n){
    assert(!ctx && buffers[i]==p && !p[n-1]);return 1;
}
static int finish(void){return PlrBootFinish(&b,final,sizeof(final),sizeof(HostDesc),1);}
int main(void){
    FILE *f=fopen("port-d74/plr110.adt","rb");
    assert(f && !fseek(f,0,SEEK_END));
    size_t len=ftell(f);rewind(f);uint8_t *tree=malloc(len),*clean=malloc(len);
    assert(fread(tree,1,len,f)==len);fclose(f);memcpy(clean,tree,len);
    EFI_BOOT_SERVICES bs={alloc,drop,pool,unpool,map};
    PlrSpec spec[40]={0};
    for(unsigned i=0;i<38;i++){spec[i].n=1;spec[i].size=16384;memset(spec[i].sha,i+1,32);}
    spec[38].size=4ULL<<20;spec[39].size=256ULL<<20;
    int prepared=PlrBootPrepare(&b,&bs,(PlrSpan){4ULL<<30,4ULL<<30},(PlrSpan){1ULL<<30,14336000},7,spec,
       (PlrStreamOps){NULL,resolve,load,check,flush},tree,len);
    if(getenv("PLR_TEST_DISCONNECT")){
        assert(!prepared && b.producerActive && !b.transfer.ready && count==40 && !freed);
        assert(!PlrBootDrop(&b,&bs) && !finish() && !freed && b.allocation.pending);
        assert(!memcmp(clean,tree,len));
        b.producerActive=0;b.producerClosed=1;
        assert(PlrBootDrop(&b,&bs) && freed==40 && !b.allocation.pending);
        assert(PlrBootDrop(&b,&bs) && freed==40);
        for(unsigned i=0;i<40;i++)free(buffers[i]);
        free(tree);free(clean);
        puts("Interrupted read held all 40 allocations until shutdown and released each once.");
        return 0;
    }
    assert(prepared);
    assert(count==40 && !freed && finish() && b.record && memcmp(clean,tree,len));
    assert(b.carve && b.carve==PlrTreeCarveouts(tree,len));
    for(unsigned i=0;i<PLR_FW_COUNT;i++){
        const uint8_t *p=b.carve+i*24;
        assert(PlrFwRead(p,8)==b.allocation.plan.ranges[i].at);
        assert(PlrFwRead(p+8,8)==b.allocation.plan.ranges[i].bytes);
        assert(PlrFwRead(p+16,4)==0x40000002u);
        assert(PlrFwRead(p+20,4)==(i<38?0x504c5249u:0x504c5257u));
    }
    uint8_t first[4096];memcpy(first,b.record,4096);
    assert(finish() && !memcmp(first,b.record,4096));
    final[10].desc.Attribute|=EFI_MEMORY_RUNTIME;
    assert(!finish() && !b.record && !memcmp(clean,tree,len));
    final[10].desc.Attribute=8;
    assert(finish());
    assert(!PlrBootFinish(&b,final,sizeof(final)-1,sizeof(HostDesc),1) && !memcmp(clean,tree,len));
    assert(finish());
    if(getenv("PLR_TEST_PMAP_RETRY"))b.carve[15]^=1;
    else b.record[15]^=1;
    assert(!finish() && !b.transfer.ready && !memcmp(clean,tree,len));
    assert(!finish() && PlrBootDrop(&b,&bs) && freed==40 && !b.allocation.pending);
    assert(PlrBootDrop(&b,&bs) && freed==40);
    for(unsigned i=0;i<40;i++)free(buffers[i]);
    free(tree);free(clean);
    puts("EFI services simulation: 48-byte stride, retry, map changes, truncation, tamper and exact release passed");
}
