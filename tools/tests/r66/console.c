// SPDX-License-Identifier: MIT
// Actual console_printbuf and PLR dispatch. Only sinks are RAM fixtures.
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <pthread.h>
#include <sched.h>
#ifndef __arm64__
#define __arm64__ 1
#endif
#define ARM64_BOARD_CONFIG_BCM2837 1
static unsigned serialmode;
static _Thread_local int attached,usbN,uartN,vidN,sends;
static _Thread_local char usb[16384],uart[16384],vid[16384];
static int plr_usb_console_attached(void) {return attached;}
static void plr_usb_write(const char *s,int n){
    assert(n>0 && n+usbN<16384);memcpy(usb+usbN,s,(size_t)n);usbN+=n;++sends;
}
static void plr_terminal_write(const char *s,int n){
    assert(n>0 && n+vidN<16384);memcpy(vid+vidN,s,(size_t)n);vidN+=n;
}
#include "print.inc"
static void reset(void){usbN=uartN=vidN=sends=0;}
static void feed(struct console_printbuf_state *s,int n,int byte){
    for(int i=0;i<n;i++)console_printbuf_putc(byte,s);
}
static void check(int n,int lf,int active,int sync,int byte){
    struct console_printbuf_state s;
    reset();attached=active;serialmode=sync?SERIALMODE_SYNCDRAIN:0;
    console_printbuf_state_init(&s,1,1);feed(&s,n,byte);
    if(lf)console_printbuf_putc(10,&s);
    console_printbuf_clear(&s);
    assert(s.pos==0 && s.flags==3);
    int w=n+lf;
    int raw=(sync || w<256)?w:255;
    assert(vidN==uartN && uartN==raw && !memcmp(vid,uart,(size_t)raw));
    for(int i=0;i<raw;++i)assert(uart[i]==(i==n?10:byte));
    int extended=MODERN && active && !sync;
    int want=extended?w:raw;
    if(!sync)assert(sends==(w>0));
    if(extended && w>4096){
        const char cut[]=" [PLR console clipped]\n";
        assert(usbN==4096+sizeof cut-1 && !memcmp(usb+4096,cut,sizeof cut-1));
        want=4096;
    }else assert(usbN==want);
    for(int i=0;i<want;i++)assert(usb[i]==(i==n?10:byte));
}
#if MODERN
static int ready;
static void *writer(void *arg){
    int ch=(int)(uintptr_t)arg;
    for(int j=0;j<500;++j){
        struct console_printbuf_state s;
        reset();attached=1;console_printbuf_state_init(&s,1,0);feed(&s,330,ch);
        if(!j){
            __atomic_add_fetch(&ready,1,__ATOMIC_RELAXED);
            while(__atomic_load_n(&ready,__ATOMIC_RELAXED)<12)sched_yield();
        }
        feed(&s,660,ch);console_printbuf_putc(10,&s);console_printbuf_clear(&s);
        assert(usbN==991 && uartN==255 && sends==1 && usb[990]==10);
        for(int i=0;i<990;i++)assert(usb[i]==ch);
    }
    return NULL;
}
static void special(void){
    attached=1;serialmode=0;
    struct console_printbuf_state s[17];
    for(int i=0;i<17;i++) {
        console_printbuf_state_init(s+i,1,0);
        feed(s+i,288,'A'+i);
    }
    assert(plr_cons_busy==65535);
    for(int i=16;i>=0;i--){
        reset();console_printbuf_putc(10,s+i);console_printbuf_clear(s+i);
        assert(sends==1 && uartN==255 && usbN==(i<16?289:255));
        for(int j=0;j<usbN-1;j++)assert(usb[j]=='A'+i);
    }
    assert(!plr_cons_busy);
    for(int start=0;start<=1;start++){
        reset();attached=start;console_printbuf_state_init(s,1,0);feed(s,400,55);
        attached=!start;feed(s,400,66);console_printbuf_putc(10,s);
        assert(usbN==255 && sends==1 && !plr_cons_busy);
    }
    reset();attached=1;console_printbuf_state_init(s,1,0);
    for(int j=0;j<3;j++){feed(s,265,61+j);console_printbuf_putc(10,s);}
    assert(usbN==798 && sends==3 && !plr_cons_busy);
    reset();console_printbuf_state_init(s,0,0);
    feed(s,256,'a');console_printbuf_putc(10,s);feed(s,300,'b');assert(!sends);
    console_printbuf_clear(s);assert(usbN==557 && usb[256]==10 && sends==1 && !plr_cons_busy);
    pthread_t workers[12];
    for(int i=0;i<12;i++)assert(!pthread_create(&workers[i],NULL,writer,(void*)(uintptr_t)('A'+i)));
    for(int i=0;i<12;i++)assert(!pthread_join(workers[i],NULL));
    assert(!plr_cons_busy);
}
#endif
int main(void){
    const int counts[]={0,1,254,255,256,510,511,4095,4096,4097,8192};
    for(size_t i=0;i<sizeof counts/sizeof(*counts);i++)
        for(int mode=0;mode<8;mode++)check(counts[i],mode&1,!!(mode&2),!!(mode&4),'P');
    check(380,1,1,0,'W');
    printf("%s 380+LF USB=%d UART=%d submits=%d\n",MODERN?"PLR":"old",usbN,uartN,sends);
#if MODERN
    special();puts("PASS 88 boundaries, detach, no LF, nested pool exhaustion, 6000 concurrent records");
#endif
}
