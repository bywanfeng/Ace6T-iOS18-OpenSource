// SPDX-License-Identifier: BSD-2-Clause-Patent
#include <libfdt.h>
#include <string.h>
#include "marker.h"
#include "PlrFdt.h"
#define REPORT "unixnu,plr110-full74"
#define PRIVATE ((void *)0xa8200000ULL)
#define CAP 0x200000
#define STATE ((volatile uint64_t *)0xa8100000ULL)
#define STOCK 0xb0800000ULL

static uint64_t get(const void *f,int node,const char *key) {
  int n;
  const void *p=fdt_getprop(f,node,key,&n);
  if(!p || (n!=4 && n!=8))return 0;
  return n==4?fdt32_ld(p):fdt64_ld(p);
}
// Check the transient low-memory footprint before copying the FD or
// entering Mu. The early stack and save area lie within our own Image.
static int enabled(const void *f,int node) {
  int n=0;
  const char *status=fdt_getprop(f,node,"status",&n);
  if(!status)return n==-FDT_ERR_NOTFOUND;
  return (n==5 && !memcmp(status,"okay",5)) || (n==3 && !memcmp(status,"ok",3));
}
// The scanner already checked the two-cell address and size encoding and
// empty ranges. Read /reserved-memory once more to identify the splash node.
static void display_report(const void *f,const PlrFdtReport *r) {
  int root=fdt_path_offset(f,"/reserved-memory"),node,seen=0,match=-1,n=0;
  if(root<0 || !enabled(f,root))return;
  fdt_for_each_subnode(node,f,root) {
    const char *name=fdt_get_name(f,node,&n);
    if(name && n==13 && !memcmp(name,"splash_region",13)){seen++;match=node;}
  }
  if(node!=-FDT_ERR_NOTFOUND || seen!=1 || !enabled(f,match))return;
  const char *label=fdt_getprop(f,match,"label",&n);
  if(!label || n!=sizeof("cont_splash_region") || memcmp(label,"cont_splash_region",n))return;
  const fdt64_t *reg=fdt_getprop(f,match,"reg",&n);
  if(!reg || n!=16)return;
  uint64_t a=fdt64_ld(reg),len=fdt64_ld(reg+1);
  if(!len || a>UINT64_MAX-len || (a|len)&4095)return;
  STATE[116]=a;STATE[117]=len;STATE[118]=1;
  unsigned owners=0;
  for(unsigned k=0;k<r->excludedCount;k++) {
    PlrFdtSpan s=r->excluded[k];
    if(s.start<a+len && s.end>a) {
      if(s.start!=a || s.end!=a+len)return;
      owners++;
    }
  }
  if(owners==1)STATE[118]|=2;
  node=-1;
  while((node=fdt_node_offset_by_compatible(f,node,"simple-framebuffer"))>=0)
    if(enabled(f,node))STATE[118]|=4;
  if(node==-FDT_ERR_NOTFOUND)STATE[118]|=8;
}
static int covered(const PlrFdtReport *r,uint64_t start,uint64_t end) {
  if(start>=end)return 0;
  int found=0;
  for(unsigned i=0;i<r->bankCount;i++)
    if(r->bank[i].start<=start && r->bank[i].end>=end)found=1;
  for(unsigned i=0;i<r->excludedCount;i++)
    if(r->excluded[i].start<end && r->excluded[i].end>start)return 0;
  return found;
}
#include "VerifyImage.h"
const void *prepare(const void *orig) {
  uint64_t entered;
  __asm__ volatile("isb; mrs %0,cntpct_el0":"=r"(entered));
  uintptr_t p=(uintptr_t)orig;
  if((p&7)||p<STOCK+KERNEL_RESERVE||p>0xb8000000-sizeof(struct fdt_header))return NULL;
  unsigned len=fdt_totalsize(orig);
  if(len<sizeof(struct fdt_header)||len>CAP-2048||p+len>0xb8000000||fdt_check_full(orig,len))return NULL;
  int c=fdt_path_offset(orig,"/chosen"),n;
  if(c<0||fdt_getprop(orig,c,REPORT,&n)||n!=-FDT_ERR_NOTFOUND)return NULL;
  if(fdt_getprop(orig,c,REPORT "-log",&n)||n!=-FDT_ERR_NOTFOUND)return NULL;
  uint64_t lo=get(orig,c,"linux,initrd-start"),hi=get(orig,c,"linux,initrd-end");
  if(lo<p+len||hi<=lo||hi>0xb8000000)return NULL;
  PlrFdtReport report;
  if(PlrScanFdt(orig,len,p,NULL,0,&report) ||
     report.initrdStart!=lo || report.initrdEnd!=hi ||
     !covered(&report,0xa8000000,STOCK+KERNEL_RESERVE) ||
     !covered(&report,0xa7100000,0xa7400000) ||
     !covered(&report,0xa7600000,0xa764d000) ||
     !covered(&report,0xbbd40000,0xc2240000))return NULL;
  for(int i=16;i<60;i++)STATE[i]=0;
  for(int i=70;i<124;i++)STATE[i]=0;
  display_report(orig,&report);
  STATE[59]=BUILD_NONCE;
  // Separate from the early stack, SEC state, private DTB and FAT.
  volatile uint64_t *trace=(volatile uint64_t *)0xa8110000ULL;
  // First USB call, serial ring and the bounded USB event log. The stack
  // grows down from a8100000, and the private DTB begins at a8200000.
  for(unsigned i=0;i<0x30000/sizeof(*trace);++i)trace[i]=0;
  trace[1]=BUILD_NONCE;trace[0]=0x3247424438344c50ULL;
  if(!verify_loaded())return NULL;
  STATE[119]=entered;
  uint64_t verified;
  __asm__ volatile("isb; mrs %0,cntpct_el0":"=r"(verified));
  STATE[120]=verified;
  STATE[61]=p;
  STATE[62]=lo;
  STATE[63]=hi;
  __asm__ volatile("dsb sy" ::: "memory");
  return orig;
}
const void *finish(void) {
  const void *orig=(const void *)(uintptr_t)STATE[0];
  if(STATE[61]!=(uintptr_t)orig||fdt_open_into(orig,PRIVATE,CAP))return orig;
  int c=fdt_path_offset(PRIVATE,"/chosen");
  if(c<0 || get(PRIVATE,c,"linux,initrd-start")!=STATE[62]||
          get(PRIVATE,c,"linux,initrd-end")!=STATE[63])return orig;
  // Exclude all saved addresses, raw identifiers, and return-state registers.
  uint64_t h[]={0x504c524350553035ULL,BUILD_NONCE,STATE[16],STATE[17],
     !!(STATE[1]|STATE[2]|STATE[3]),STATE[4]&0x1005ULL,STATE[5]&0x3c0,STATE[13]&15,STATE[14]};
  // Only the early direct return can reach here. Preserve the tail from
  // this invocation, never expose uninitialized ring bytes or old boots.
  fdt64_t w[34]={0};
  for(unsigned i=0;i<9;i++)w[i]=cpu_to_fdt64(h[i]);
  for(unsigned i=9;i<34;i++)w[i]=cpu_to_fdt64(STATE[18+i-9]);
  if(fdt_setprop(PRIVATE,c,REPORT,w,sizeof(w)))return orig;
  const volatile uint64_t *q=(const volatile uint64_t *)0xa8110000ULL;
  if(q[0]==0x3247424438344c50ULL && q[1]==BUILD_NONCE && q[3] && q[3]<(1ULL<<32)) {
    uint64_t end=q[3],count=end>32768?32768:end;
    const volatile uint8_t *log=(const volatile uint8_t *)q+14392;
    uint8_t packet[24+32768];
    memcpy(packet,"PLR18RAM",8);
    fdt64_st(packet+8,BUILD_NONCE);
    fdt64_st(packet+16,count);
    for(unsigned i=0;i<count;i++)packet[24+i]=log[(end-count+i)&131071];
    if(fdt_setprop(PRIVATE,c,REPORT "-log",packet,(int)count+24))return orig;
  }
  if(fdt_pack(PRIVATE)||
     fdt_check_full(PRIVATE,fdt_totalsize(PRIVATE)))return orig;
  uint64_t ctr;
  __asm__ volatile("mrs %0,ctr_el0":"=r"(ctr));
  uintptr_t line=4UL<<((ctr>>16)&15);
  for(uintptr_t p=(uintptr_t)PRIVATE;p<(uintptr_t)PRIVATE+fdt_totalsize(PRIVATE);p+=line)
    __asm__ volatile("dc cvac,%0"::"r"(p):"memory");
  __asm__ volatile("dsb sy":::"memory");
  return PRIVATE;
}
