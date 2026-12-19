// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included inside the active board provider. Keep pins for this boot.
// Only the sealed, closed USB producer can pass the native boot path.
struct Lifetime {
    PlrReceipt journal;
    plrvol::Lease lease;
};
Lifetime *bootOwner=nullptr;
IOReturn takeBootLease() {
    static_assert(PLR_LIFE_AT+sizeof(PlrLifetime)<=PLR_RECEIPT_OFFSET);
    uint64_t pa=0;
    auto args=static_cast<const uint8_t *>(PlrOriginalBootPage(pa));
    if(!args || bootOwner || isInactive())return kIOReturnNotReady;
    auto v=reinterpret_cast<const PlrLifetime *>(args+PLR_LIFE_AT);
    if(!PlrLifeReady(v) || !v->entered || v->leaseCrc!=PlrLifeCrc(v) ||
       v->journalCrc!=PlrFwRead(args+PLR_RECEIPT_OFFSET+PLR_RECEIPT_CRC,4))
        return kIOReturnBadArgument;
    DTEntry chosen=nullptr;
    unsigned n=0;
    const void *record=nullptr;
    if(SecureDTLookupEntry(nullptr,"/chosen",&chosen)!=kSuccess ||
       SecureDTGetProperty(chosen,PLR_FW_PROPERTY,&record,&n)!=kSuccess || n!=PLR_FW_BYTES ||
       !record || PlrFwCrc(static_cast<const uint8_t *>(record))!=v->treeCrc)
        return kIOReturnBadArgument;
    auto owner=IOMallocType(Lifetime);
    if(!owner)return kIOReturnNoMemory;
    bzero(owner,sizeof(*owner));
    auto &j=owner->journal;
    auto &l=owner->lease;
    if(!PlrReadReceipt(args,PLR_ARGS_PAGE,pa,&j) || j.epoch!=v->epoch){
        IOFreeType(owner,Lifetime);return kIOReturnBadArgument;
    }
    l.epoch=j.epoch;
    l.xnu={j.xnu.at,j.xnu.size};
    for(unsigned i=0;i<PLR_FW_COUNT;i++){
        const auto &h=j.held[i];
        unsigned s=h.slot;
        // Match the independent firmware acquisition order and CPU cache
        // synchronisation record against XNU's *current* immutable carveouts.
        if(s>=PLR_FW_COUNT || v->starts[s]!=h.at || v->sizes[s]!=h.bytes ||
           h.bytes!=plrgroup::need(s) || !PlrCheckVolumeCarveout(h.at,h.bytes,s>=PLR_FW_IMAGES)){
            IOLog("PLR: boot volume carveout mismatch %u\n",s);
            IOFreeType(owner,Lifetime);return kIOReturnVMError;
        }
        auto &pin=l.pins[l.count++];
        pin.reservation={{h.at,h.bytes},j.epoch,static_cast<plrgroup::Use>(h.use),s};
        pin.cache=plrvol::Cache::NormalWriteBack;
        // This provider has not installed any aliases. The only active
        // loader DMA used two low buffers, already released before EBS.
        pin.aliases=0;
        pin.dmaMappings=0;
    }
    bootOwner=owner;
    auto rc=plr_offer_volume_lease(this,&l);
    if(rc!=kIOReturnSuccess){bootOwner=nullptr;IOFreeType(owner,Lifetime);}
    return rc;
}
