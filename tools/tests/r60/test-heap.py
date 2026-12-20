#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Compile the generated DarwinBoot ADT and reservation blocks against local recording callbacks."""
from pathlib import Path
import re
import subprocess as sp
import tempfile

root=Path(__file__).resolve().parents[3]
full=root/'work/full74'
pinned=root/'work/board/pinned/DarwinBoot/DarwinBootPkg/Driver'
if not __debug__: raise SystemExit('enable assertions')

code=r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "WindowSize.h"
#define CONST const
#define STATIC static
#define MAX_UINTN SIZE_MAX
#define MAX_UINT32 UINT32_MAX
#define ALIGN_VALUE(a,b) (((a)+((b)-1U)) & ~(size_t)((b)-1U))
#define TRUE 1
#define FALSE 0
#define DEBUG(arg) do {} while (0)
#define EFI_PAGE_SIZE 4096u
#define SIZE_1MB (1024u*1024u)
#define EFI_SIZE_TO_PAGES(x) (((x)+4095)/4096)
#define EFI_ERROR(x) ((x)!=0)
#define EFI_COMPROMISED_DATA 33
#define AllocateMaxAddress 1
#define EfiReservedMemoryType 0
#define VOID void
typedef int BOOLEAN;
typedef uint64_t UINT64, EFI_PHYSICAL_ADDRESS;
typedef uint8_t UINT8;
typedef uint32_t UINT32;
typedef char CHAR8;
typedef size_t UINTN;
#define CompareMem memcmp
#define AsciiStrCmp strcmp
#define ScanMem8(a,n,v) memchr(a,v,n)
static int IsZeroBuffer(const UINT8 *a,size_t n){while(n--)if(*a++)return 0;return 1;}
static UINT32 U32(const void *p){UINT32 v;memcpy(&v,p,sizeof v);return v;}
static UINT64 U64(const void *p){UINT64 v;memcpy(&v,p,sizeof v);return v;}
static unsigned calls,step,releases;
static uint64_t next,addr;
static int Allocate(int type,int kind,size_t pages,uint64_t *where) {
    assert(!calls++ && !step && type==AllocateMaxAddress && kind==EfiReservedMemoryType);
    assert(*where==UINT32_MAX && pages==768);
    *where=next; return next==UINT64_MAX;
}
static int Free(uint64_t at,size_t pages) {
    assert(!releases++ && at==next && pages==768);
    return 0;
}
static const struct ops {
    int (*AllocatePages)(int,int,size_t,uint64_t*);
    int (*FreePages)(uint64_t,size_t);
} table={Allocate,Free},*gBS=&table;
static void ZeroMem(void *p,size_t n) {
    assert(step++==0 && (uintptr_t)p==next && n==3*SIZE_1MB);
}
static void DarwinFlush(uint64_t p,size_t n) {
    assert(step++==1 && p==next && n==3*SIZE_1MB);
}
static void WriteUnaligned64(void *p,uint64_t n) {
    assert(step>=2 && step<=3 && (uintptr_t)p==addr+(step-2)*8);
    assert(n==(step==2?next:3*SIZE_1MB));
    ++step;
    memcpy(p,&n,8);
}
'''
test=r'''
static uint64_t parse(const uint8_t *p,size_t n) {
    UINTN a=MAX_UINTN,b=a,c=a,d=a,e=a,f=a,g=a,h=a,off=0;
    UINT64 size=0; BOOLEAN packed=0;
    if(!AdtNode(p,n,&off,0,3,&a,&b,&c,&d,&e,&size,&packed,&f,&g,&h) || off!=n)return 0;
    return e;
}
static void attempt(uint64_t at,size_t offset,int expected) {
    uint8_t tree[128]={0};
    uint64_t AudioHeapAddress=0;
    UINTN AudioHeapOffset=offset,TreeAddress=(uintptr_t)tree;
    int Status=0;
    addr=(uintptr_t)tree+offset;
    next=at;calls=step=releases=0;
    /* RESERVE */
    assert(expected>=0 && !releases);
    if(expected) {
        assert(step==4 && calls==1 && AudioHeapAddress==at);
        assert(U64(tree+offset)==at && U64(tree+offset+8)==3*SIZE_1MB);
        assert(IsZeroBuffer(tree,offset) && IsZeroBuffer(tree+offset+16,sizeof(tree)-offset-16));
        /* CLEANUP */
        assert(releases==1);
    } else {
        assert(!step && !AudioHeapAddress && IsZeroBuffer(tree,sizeof(tree)));
        assert(calls==(offset!=MAX_UINTN));
    }
    return;
Fail:
    assert(expected<0 && Status==EFI_COMPROMISED_DATA && calls==1 && releases==1);
    assert(!AudioHeapAddress && !step && IsZeroBuffer(tree,sizeof(tree)));
}
int main(void){
    unsigned char buf[262144]; size_t n=fread(buf,1,sizeof(buf),stdin);
    size_t at=parse(buf,n);
    assert(at>=36 && at+16<=n && !memcmp(buf+at-36,"AudioPdHeap",12));
    for(size_t i=0;i<16;i++){buf[at+i]=1;assert(!parse(buf,n));buf[at+i]=0;}
    for(size_t i=0;i<n;i+=257){assert(!parse(buf,i));}
    assert(!parse(buf,n-1));
    buf[at-4]=8; assert(!parse(buf,n));buf[at-4]=16;
    assert(parse(buf,n)==at);
    attempt(0xbbd40000,36,1);
    attempt(0xc1f40000,36,1);
    for(uint64_t p=0xbbd40000;p<=0xc1f40000;p+=4096)attempt(p,36,1);
    attempt(0,36,-1);
    attempt(0x8aa00000,36,-1);
    attempt(0xbbd3f000,36,-1);
    attempt(0xbbd40001,36,-1);
    attempt(0xc1f41000,36,-1);
    attempt(0xfff00000,36,-1);
    attempt(0x100000000ULL,36,-1);
    attempt(0x8c0000000ULL,36,-1);
    attempt(UINT64_MAX,36,0);
    attempt(0,MAX_UINTN,0);
    puts("PASS generated 22G100 ADT parser, DMA32 heap, every allowed page, reject before zero and cleanup");
}
'''
def verify():
    s=(full/'fw/DarwinBoot-PLR.c').read_text()
    prelude=(full/'prelude.c').read_text()
    memory=(full/'uefi/mu/Platforms/OnePlus/macanPkg/Library/MemoryMapLib/MemoryMapLib.c').read_text()
    assert 'covered(&report,0xbbd40000,0xc2240000)' in prelude
    assert re.search(r'"DXE_Heap",\s*0xBBD40000, 0x06500000, AddMem,\s*SYS_MEM, SYS_MEM_CAP, Conv,\s*WRITE_BACK_XN',memory)
    parse=s[s.index('STATIC\nBOOLEAN\nAdtNode ('):s.index('STATIC\nBOOLEAN\nValidTrustCaches (')]
    start=s.index('  if (AudioHeapOffset != MAX_UINTN) {')
    block=s[start:s.index('  if (Request->Ramdisk != NULL) {',start)]
    cleanup,=[line for line in s.splitlines() if 'if (AudioHeapAddress != 0)' in line]
    consts='\n'.join(re.findall(r'^#define DARWIN_INPUT_(?:COUNT|RECORD_SIZE)\s+\d+$',
                                (pinned/'LoaderInputs.h').read_text(),re.M))
    unit=code+consts+'\n'+parse+test.replace('/* RESERVE */',block).replace('/* CLEANUP */',cleanup)
    with tempfile.TemporaryDirectory() as tmp:
        exe=Path(tmp)/'heap'
        sp.run(['xcrun','clang','-std=c11','-O1','-Wall','-Wextra','-Werror','-fsanitize=address,undefined',
                '-fno-sanitize-recover=all','-I',pinned,'-x','c','-','-o',exe],input=unit,text=True,check=True)
        data=(root/'port-full74/plr110.adt').read_bytes()
        sp.run([exe],cwd=tmp,input=data,check=True)

if __name__=='__main__': verify()
