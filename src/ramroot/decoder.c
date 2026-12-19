// Adapted from ios-macan packfs_zstd.c. Only a caller-supplied static context is used.
#include <stdint.h>
#include <stddef.h>
#define DEBUGLEVEL 0
#define ZSTD_NO_INTRINSICS 1
#define XXH_NO_STDLIB 1
#define ZSTD_DEPS_MALLOC 1
#define ZSTD_malloc(size) ((void)(size), (void *)NULL)
#define ZSTD_calloc(n,size) ((void)(n),(void)(size),(void *)NULL)
#define ZSTD_free(p) ((void)(p))
#include "zstddeclib.c"
#include "decoder.h"
size_t plr_z_bytes(void) { return ZSTD_estimateDCtxSize(); }
void *plr_z_init(void *buf, size_t bytes) { return ZSTD_initStaticDCtx(buf,bytes); }
int plr_z_decode(void *dec,void *out,size_t size,const void *src,size_t n){
    if(!dec || !out || !src || !size || !n || ZSTD_getFrameContentSize(src,n)!=size ||
       ZSTD_getDictID_fromFrame(src,n) || ZSTD_findFrameCompressedSize(src,n)!=n) return 0;
    size_t done=ZSTD_decompressDCtx((ZSTD_DCtx *)dec,out,size,src,n);
    return !ZSTD_isError(done) && done==size;
}
