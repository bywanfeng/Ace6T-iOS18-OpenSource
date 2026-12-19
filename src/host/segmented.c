// Host harness. Production path uses the same plr.c, decoder.c and verified_root.c.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <unistd.h>
#include "plr.h"
#include "openssl_provider.c"
static int ro(const char *path,uint64_t size) {
    struct stat st;
    int fd=open(path,O_RDONLY|O_NOFOLLOW);
    assert(fd>=0 && !fstat(fd,&st) && S_ISREG(st.st_mode) && (uint64_t)st.st_size==size);
    return fd;
}
static struct plr_span region(int fd,uint64_t at,size_t n){
    size_t page=(size_t)getpagesize(),delta=at%page;
    void *p=mmap(NULL,n+delta,PROT_READ,MAP_PRIVATE,fd,(off_t)(at-delta));
    assert(p!=MAP_FAILED);
    return (struct plr_span){(uint8_t*)p+delta,n};
}
struct compare { const uint8_t *ref; size_t n; };
static size_t compare(void *ctx,uint64_t done,const uint8_t *bytes,size_t n) {
    struct compare *v=ctx;
    assert(n && done<=v->n && n<=v->n-done && !memcmp(bytes,v->ref+done,n));
    return n;
}
static size_t shortcopy(void *ctx,uint64_t at,const uint8_t *bytes,size_t n){
    (void)ctx;(void)at;(void)bytes;
    return n/2;
}
static void readok(struct plr_disk *d,const uint8_t *raw,uint64_t sector,uint64_t count) {
    uint64_t bytes=0;
    struct compare v={raw+sector*512,count*512};
    assert(plr_io(d,0,sector,count,compare,&v,&bytes)==PLR_OK && bytes==count*512);
}
static int invalid_rsa(const uint8_t *a,const uint8_t *b,const uint8_t *c){
    (void)a;(void)b;(void)c;return 0;
}
int main(int argc,char **argv){
    assert(argc==5);
    const struct plr_plan *p=strcmp(argv[1],"OS")==0?&plr_OS:&plr_SystemOS;
    uint64_t positions[PLR_MAX_SEGMENTS+1];positions[0]=0;
    for(unsigned k=0;k<p->pieces;k++)positions[k+1]=positions[k]+p->data[k].n;
    int packed=ro(argv[2],positions[p->pieces]+p->index.n);
    int proof=ro(argv[3],p->proof.n);
    int plain=ro(argv[4],p->bytes);
    const uint8_t *raw=region(plain,0,p->bytes).p;
    struct plr_input src={.pieces=p->pieces};
    for(unsigned k=p->pieces;k-->0;)src.data[k]=region(packed,positions[k],p->data[k].n);
    src.index=region(packed,positions[p->pieces],p->index.n);
    src.proof=region(proof,0,p->proof.n);
    size_t need=plr_workspace(p);
    void *ws=NULL;
    assert(!posix_memalign(&ws,16,need));
    struct plr_disk d;
    assert(plr_open(&d,p,&src,ws,need-1,&provider)==PLR_BOUNDS);
    assert(plr_open(&d,p==&plr_OS?&plr_SystemOS:&plr_OS,&src,ws,need,&provider)!=PLR_OK);
    src.pieces--;assert(plr_open(&d,p,&src,ws,need,&provider)==PLR_BAD_LAYOUT);src.pieces++;
    struct plr_span valid=src.index;
    src.index.n--;assert(plr_open(&d,p,&src,ws,need,&provider)==PLR_IDENTITY);src.index=valid;
    struct vr_crypto reject={hash,invalid_rsa};
    assert(plr_open(&d,p,&src,ws,need,&reject)==PLR_IDENTITY);
    valid=src.data[0];src.data[0]=src.data[1];assert(plr_open(&d,p,&src,ws,need,&provider)==PLR_IDENTITY);src.data[0]=valid;
    assert(!d.plan);
    assert(plr_open(&d,p,&src,ws,need,&provider)==PLR_OK);
#ifdef PLR_REQUEST_TEST
    extern void test_requests(struct plr_disk *,const uint8_t *,const char *);
    test_requests(&d,raw,argv[1]);
    free(ws);return 0;
#endif
    uint64_t done=0,blocks=p->bytes/512;
    assert(plr_io(&d,1,0,1,compare,NULL,&done)==PLR_READONLY&&!done);
    assert(plr_io(&d,0,UINT64_MAX,1,compare,NULL,&done)==PLR_BOUNDS&&!done);
    assert(plr_io(&d,0,1,UINT64_MAX,compare,NULL,&done)==PLR_BOUNDS&&!done);
    assert(plr_io(&d,0,blocks,1,compare,NULL,&done)==PLR_BOUNDS&&!done);
    assert(plr_io(&d,0,0,2,shortcopy,NULL,&done)==PLR_COPY&&done==512);
    d.frame[0]^=1;
    assert(plr_io(&d,0,0,1,compare,NULL,&done)==PLR_CORRUPT&&!done);
    readok(&d,raw,0,2);readok(&d,raw,blocks-1,1);
    for(unsigned k=1;k<p->pieces;k++)readok(&d,raw,(uint64_t)p->data[k].first*256-1,3);
    if(p->bytes>4294967296ULL)readok(&d,raw,8388607,5);
    uint64_t seed=7049;
    for(unsigned i=0;i<1024;i++){
        seed=seed*6364136223846793005ULL+1;
        uint64_t len=1+(seed>>52)%513;
        readok(&d,raw,seed%(blocks-len+1),len);
    }
    readok(&d,raw,0,blocks);
    printf("{\"volume\":\"%s\",\"segments\":%u,\"workspace_bytes\":%zu,\"segment_crossings\":%u,\"exact_bytes\":%llu,\"random\":1024,\"reject_tests\":12,\"decoder\":\"static zstd 1.5.7\"}\n",
        argv[1],p->pieces,need,p->pieces-1,(unsigned long long)p->bytes);
    free(ws);return 0;
}
