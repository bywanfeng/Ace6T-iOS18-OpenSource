// SPDX-License-Identifier: BSD-2-Clause-Patent
// Included inside the active board provider. Keep pins for this boot.
// Only the sealed, closed USB producer can pass the native boot path.
struct Lifetime {
    PlrReceipt journal;
    plrvol::Lease lease;
};
Lifetime *bootOwner=nullptr;
// The two summaries come from one EFI map key, before/after the loader's
// exclusions. They are deliberately outside the storage admission decision.
static void observeRadioMap(const uint8_t *args,const PlrLifetime &v,const PlrReceipt &j) {
    static_assert(PLR_LIFE_AT+sizeof(PlrLifetime)==PLR_RMAP_AT &&
                  PLR_RMAP_AT+sizeof(PlrRadioMap)==PLR_RECEIPT_OFFSET);
    PlrRadioMap map;
    memcpy(&map,args+PLR_RMAP_AT,sizeof(map));
    if (!plrRadioValid(&map,v.epoch,v.key)) {
        IOLog("PLR rmap v1 valid=0 raw=0 final=0\n");
        return;
    }
    IOLog("PLR rmap v1 valid=1 raw=%u final=%u\n",unsigned(map.count[0]),unsigned(map.count[1]));
    for (unsigned i=0;i<PlrRadioWindows;i++) {
        unsigned cross=0;
        for (const auto &p:j.held)
            if (plrRadioOverlaps(i,p.at,p.bytes)) cross|=PlrRadioMedia;
        if (plrRadioOverlaps(i,j.xnu.at,j.xnu.size)) cross|=PlrRadioXnu;
        if (plrRadioOverlaps(i,v.usbRx,1048576) || plrRadioOverlaps(i,v.usbTx,1048576))
            cross|=PlrRadioUsbHistory;
        const auto &a=map.map[0][i];
        const auto &b=map.map[1][i];
        IOLog("PLR rspan v1 id=%u pages=%u seen=%u reserved=%u types=%u flags=%u "
              "seen2=%u reserved2=%u types2=%u flags2=%u cross=%u covered=%u\n",
              i,unsigned(plrRadioWindows[i].bytes/4096),unsigned(a.seen),unsigned(a.reserved),
              unsigned(a.types),unsigned(a.flags),unsigned(b.seen),unsigned(b.reserved),
              unsigned(b.types),unsigned(b.flags),cross,
              unsigned(!cross && plrRadioComplete(&a,i) && plrRadioComplete(&b,i)));
    }
}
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
    observeRadioMap(args,*v,j);
    bootOwner=owner;
    auto rc=plr_offer_volume_lease(this,&l);
    if(rc!=kIOReturnSuccess){bootOwner=nullptr;IOFreeType(owner,Lifetime);}
    else {
        // Independent admission only. Audio cannot reject or revoke volumes.
        extern void audioBoot(uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,uint64_t,
                              const uint64_t *,const uint64_t *,unsigned) __asm__("_plr_audio_boot");
        audioBoot(v->epoch,v->key,j.xnu.at,j.xnu.size,v->usbRx,v->usbTx,
                  v->starts,v->sizes,PLR_FW_COUNT);
    }
    return rc;
}
