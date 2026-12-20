#pragma once
// Host model only. No NativeUfs controller, firmware calls or device nodes.
#include "seekable.hpp"
#include "verified_root.h"
#include <openssl/evp.h>
#include <mutex>
#include <utility>
extern "C" int vr_host_open(const uint8_t*,size_t,const uint8_t*,uint64_t,vr_view*);
extern "C" int vr_host_block(const vr_view*,uint64_t,const void*,size_t);
namespace zr {
using IOReturn = int;
enum {kIOReturnSuccess, kIOReturnBadArgument, kIOReturnIOError,
      kIOReturnNotPrivileged, kIOReturnNotWritable};
constexpr uint64_t kDataMax = 131072;
#include "RootWindowRead.h"
using Digest=std::array<uint8_t,32>;
using Key=std::array<uint8_t,VR_KEY_BYTES>;
using Uuid=std::array<uint8_t,16>;
inline Digest sha(const uint8_t *data,size_t n) {
    Digest result; unsigned size=0;
    check(EVP_Digest(data,n,result.data(),&size,EVP_sha256(),nullptr)==1 && size==32,"hash failed");
    return result;
}
inline Digest sha(const Bytes &input) { return sha(input.data(),input.size()); }
// Supplied by the trusted caller independently of the incoming data.
struct Policy {
    Key anchor;
    Uuid uuid;
    Digest image, encoded;
    uint64_t bytes, minimumGeneration;
};

template<class Archive> class BasicRoot {
    const Archive encoded;
    const Bytes envelope;
    vr_view view{};
    std::vector<uint64_t> offsets;
    std::mutex gate;
    Bytes frame=Bytes(chunk), bounce=Bytes(kDataMax);
    uint64_t decoded=0, cached=UINT64_MAX;
    std::unique_ptr<ZSTD_DCtx,decltype(&ZSTD_freeDCtx)> decoder{ZSTD_createDCtx(),ZSTD_freeDCtx};
    void parseTable() {
        const uint64_t count=(view.image_bytes+chunk-1)/chunk;
        const size_t tableBytes=17+count*8;
        check(encoded.size()>tableBytes,"truncated table");
        const size_t start=encoded.size()-tableBytes;
        const uint8_t *t=encoded.data()+start, *footer=encoded.data()+encoded.size()-9;
        check(le32(footer)==count && footer[4]==0 && le32(footer+5)==footerMagic &&
              le32(t)==tableMagic && le32(t+4)==tableBytes-8,"invalid seek table");
        uint64_t pos=0;
        offsets.reserve(count+1);
        for(uint64_t i=0;i<count;++i) {
            const uint8_t *entry=t+8+8*i;
            uint32_t clen=le32(entry), ulen=le32(entry+4);
            check(ulen==std::min<uint64_t>(chunk,view.image_bytes-i*chunk) &&
                  clen && clen<=ZSTD_compressBound(ulen) && clen<=start-pos, "invalid seek entry");
            const uint8_t *f=encoded.data()+pos;
            check(ZSTD_getFrameContentSize(f,clen)==ulen &&
                  ZSTD_findFrameCompressedSize(f,clen)==clen &&
                  ZSTD_getDictID_fromFrame(f,clen)==0,"unexpected frame");
            offsets.push_back(pos); pos+=clen;
        }
        check(pos==start,"unmapped compressed bytes");
        offsets.push_back(pos);
    }
    bool decode(uint64_t index) {
        if(cached==index) return true;
        cached=UINT64_MAX;
        if(index>=offsets.size()-1) return false;
        size_t need=std::min<uint64_t>(chunk,view.image_bytes-index*chunk);
        size_t n=ZSTD_decompressDCtx(decoder.get(),frame.data(),need,encoded.data()+offsets[index],
                                     offsets[index+1]-offsets[index]);
        if(ZSTD_isError(n) || n!=need) return false;
        ++decoded; cached=index;
        return true;
    }
    // LBA is relative to this immutable zero-based RAM window. No GPT or UFS.
    IOReturn load(uint64_t lba,uint32_t blocks,void *target) {
        if(!target || !blocks || blocks>kDataMax/4096 || lba>=view.block_count ||
           blocks>view.block_count-lba) return kIOReturnBadArgument;
        auto *dst=static_cast<uint8_t*>(target);
        uint64_t at=lba*4096;
        size_t n=blocks*4096;
        while(n && at<view.image_bytes) {
            if(!decode(at/chunk)) return kIOReturnIOError;
            size_t step=std::min<uint64_t>({n,chunk-at%chunk,view.image_bytes-at});
            memcpy(dst,frame.data()+at%chunk,step);
            dst+=step; n-=step; at+=step;
        }
        // RootWindowRead verifies only the signed length of the final page.
        if(n) memset(dst,0,n);
        return kIOReturnSuccess;
    }
    struct Ops {
        BasicRoot &root;
        uint8_t *dest;
        size_t length;
        void lock(){root.gate.lock();}
        void unlock(){root.gate.unlock();}
        IOReturn read(uint64_t lba,uint32_t count,void *out){return root.load(lba,count,out);}
        IOReturn verify(uint64_t index,const void *data,size_t bytes){
            return vr_host_block(&root.view,index,data,bytes)==VR_OK ?
                kIOReturnSuccess : kIOReturnNotPrivileged;
        }
        uint64_t copy(uint64_t at,const void *data,uint64_t n){
            if(at>length || n>length-at) return 0;
            memcpy(dest+at,data,n);
            return n;
        }
    };
public:
    BasicRoot(Archive data, Bytes signedManifest, const Policy &policy)
       : encoded(std::move(data)), envelope(std::move(signedManifest)) {
        check(policy.bytes && policy.bytes<=maxVolume && policy.bytes%512==0 &&
              policy.minimumGeneration && decoder,"bad size or decoder");
        check(vr_host_open(envelope.data(),envelope.size(),policy.anchor.data(),
                           policy.minimumGeneration,&view)==VR_OK, "manifest verification failed");
        check(view.image_bytes==policy.bytes && !memcmp(view.volume_uuid,policy.uuid.data(),16) &&
              !memcmp(view.image_sha256,policy.image.data(),32) &&
              sha(encoded.data(),encoded.size())==policy.encoded, "wrong volume, image or archive");
        parseTable();
    }
    UfsWindowResult io(bool write, uint64_t sector, uint64_t count, uint8_t* dest, size_t n) {
        if(write) return {kIOReturnNotWritable,0};
        if(!dest || !count || count>n/512) return {kIOReturnBadArgument,0};
        Ops ops{*this,dest,n};
        return ufsReadWindow(ops,0,view.image_bytes,sector,count,bounce.data());
    }
    uint64_t decodeCount(){std::lock_guard<std::mutex> g(gate);return decoded;}
    const vr_view &identity() const {return view;}
    // Mirrors NativeUfsBlock::authenticatesVolume for an already-identified
    // provider. IOMedia/BSD object lookup must still happen outside this model.
    bool authenticates(const char *uuid, std::array<uint8_t,48> &digest) const {
        digest.fill(0);
        if(!uuid || !view.hashes) return false;
        char text[37]={};size_t n=0;
        for(unsigned i=0;i<16;++i){
            if(i==4 || i==6 || i==8 || i==10) text[n++]='-';
            snprintf(text+n,3,"%02X",unsigned(view.volume_uuid[i]));
            n+=2;
        }
        if(strcmp(uuid,text)!=0) return false;
        unsigned length=0;
        if(EVP_Digest(envelope.data(),envelope.size(),digest.data(),&length,EVP_sha384(),nullptr)==1 &&
           length==digest.size()) return true;
        digest.fill(0); return false;
    }
};
using Root = BasicRoot<Bytes>;
}
