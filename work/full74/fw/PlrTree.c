/* SPDX-License-Identifier: BSD-2-Clause-Patent */
#include "PlrTree.h"
typedef struct { uint8_t *p; size_t size,off,slot,carve; unsigned chosen,windows,defaults; } Tree;
static int equal(const uint8_t *p,const char *s,size_t n){
    for(size_t i=0;i<n;i++)if(p[i]!=(uint8_t)s[i])return 0;
    return 1;
}
static int key(const uint8_t *p,const char *s,size_t n){
    if(!equal(p,s,n))return 0;
    for(size_t i=n;i<32;i++)if(p[i])return 0;
    return 1;
}
static int node(Tree *t,unsigned depth){
    if(depth>32 || t->size-t->off<8)return 0;
    const uint8_t *h=t->p+t->off;
    uint64_t props=PlrFwRead(h,4),children=PlrFwRead(h+4,4);
    if(!props || props>4096 || children>4096)return 0;
    t->off+=8;
    unsigned name=0,chosen=0,window=0,defaults=0;
    size_t here=0,carve=0;
    for(uint64_t i=0;i<props;i++){
        if(t->size-t->off<36)return 0;
        const uint8_t *k=t->p+t->off;
        size_t n=PlrFwRead(k+32,4);
        t->off+=36;
        if(n>t->size-t->off || ((n+3)&~(size_t)3)>t->size-t->off)return 0;
        const uint8_t *p=t->p+t->off;
        if(key(k,"name",5)){
            if(name++ || !n || p[n-1])return 0;
            if(!depth && (n!=sizeof("device-tree") || !equal(p,"device-tree",n)))return 0;
            if(depth==1 && n==sizeof("chosen") && equal(p,"chosen",n)){
                if(t->chosen++)return 0;
                chosen=1;
            }
            if(depth==1 && n==sizeof("defaults") && equal(p,"defaults",n)){
                if(t->defaults++)return 0;
                defaults=1;
            }
        }else if(key(k,PLR_CARVE_PROPERTY,sizeof(PLR_CARVE_PROPERTY))){
            if(depth!=1 || carve || t->carve || n!=PLR_CARVE_BYTES)return 0;
            carve=t->off;
        }else if(key(k,PLR_FW_PROPERTY,sizeof(PLR_FW_PROPERTY))){
            if(depth!=1 || here || t->slot || n!=PLR_FW_BYTES)return 0;
            here=t->off;
        }else if(key(k,"darwinboot-memory-size",sizeof("darwinboot-memory-size"))){
            window=1;
            if(depth!=1 || t->windows++ || n!=8 || PlrFwRead(p,8)!=PLR_FW_XNU)return 0;
        }
        t->off+=(n+3)&~(size_t)3;
    }
    if(!name || ((here || window) && !chosen) || (chosen && (!here || !window || t->windows!=1)))return 0;
    if((carve && !defaults) || (defaults && !carve))return 0;
    if(carve)t->carve=carve;
    if(here)t->slot=here;
    for(uint64_t i=0;i<children;i++)if(!node(t,depth+1))return 0;
    return 1;
}
uint8_t *PlrTreeCarveouts(uint8_t *tree,size_t bytes){
    Tree t={.p=tree,.size=bytes};
    if(!tree || bytes>4*1024*1024 || (uintptr_t)tree>UINTPTR_MAX-bytes ||
       !node(&t,0) || t.off!=bytes || !t.slot || t.chosen!=1 || t.windows!=1 ||
       !t.carve || t.defaults!=1)return NULL;
    return tree+t.carve;
}
int PlrTreeCommit(uint8_t *tree,size_t bytes,const PlrDescriptor *m,size_t n,const PlrAllocation *v,const PlrSpec *s){
    size_t slot=0;
    return PlrWriteSlot(tree,bytes,m,n,v,s,&slot);
}
int PlrWriteSlot(uint8_t *tree,size_t bytes,const PlrDescriptor *m,size_t n,const PlrAllocation *v,const PlrSpec *s,size_t *slot){
    Tree t={.p=tree,.size=bytes};
    if(!tree || bytes>4*1024*1024 || (uintptr_t)tree>UINTPTR_MAX-bytes ||
       !node(&t,0) || t.off!=bytes || !t.slot || t.chosen!=1 || t.windows!=1)return 0;
    if(!slot || !PlrSeal(m,n,v,s,tree+t.slot,PLR_FW_BYTES))return 0;
    *slot=t.slot;
    return 1;
}
