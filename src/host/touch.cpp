// Host-only simulator for the active S3910.c path and the Ace6tHomeInput.cpp centered view.
// The calibration and screen orientation are hypotheses, not measured on an iOS boot.
#include "S3910.h"
#include "Ace6tHidTouchReport.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
static unsigned at(unsigned v,unsigned panel,unsigned view,bool scaled) {
    if(scaled) return v;
    int pixel=int(v*(panel-1)/32767)+(int(view)-int(panel))/2;
    if(pixel<0) pixel=0;
    if(pixel>=int(view))pixel=view-1;
    return unsigned(pixel)*32767/(view-1);
}
static int translate(const uint8_t *data,size_t n,Ace6tHidTouchReport &hid,bool scaled){
    s3910_frame f={};
    if(s3910_decode(data,n,20351,44799,&f))return -1;
    for(unsigned i=0;i<S3910_CONTACTS;i++) {
        auto c=f.contact[i];
        if(!c.active)continue;
        hid.put(i,at(c.x,1272,1284,scaled),at(c.y,2800,2778,scaled));
    }
    return int(hid.finish());
}
static unsigned rd(const uint8_t *p){return p[0]+256*p[1];}
int main(){
    // Synthetic raw endpoints from active DT resolution, optionally replace using measured TouchComm maxima.
    uint8_t two[]={2,0,1,0,0,0,0,9,2,0x7f,0x4f,0xff,0xae},idle[]={0};
    for(int scaled=0;scaled<2;scaled++){
        Ace6tHidTouchReport h;
        assert(translate(two,sizeof two,h,scaled)==1);
        assert(h.downCount==2 && h.bytes[61]==2 && h.held==513);
        assert(rd(h.bytes+3)==(scaled?0:153) && rd(h.bytes+5)==0);
        assert(rd(h.bytes+57)==(scaled?32767:32613) && rd(h.bytes+59)==32767);
        Ace6tHidTouchReport release(&h);
        assert(translate(idle,1,release,scaled)==1 && release.releaseCount==2);
        Ace6tHidTouchReport quiet(&release);
        assert(translate(idle,1,quiet,scaled)==0);
        for(int axis=0;axis<2;axis++){
            unsigned last=0;
            for(unsigned v=0;v<=32767;v++) {
                unsigned q=at(v,axis?2800:1272,axis?2778:1284,scaled);
                assert(q>=last && q<=32767);last=q;
            }
        }
    }
    Ace6tHidTouchReport h;
    assert(translate(two,sizeof two-1,h,true)==-1);
    two[7]=0;assert(translate(two,sizeof two,h,true)==-1);
    two[7]=9;two[9]=0x80;assert(translate(two,sizeof two,h,true)==-1);
    two[9]=0x7f;two[8]=3;assert(translate(two,sizeof two,h,true)==1 && h.held==1);
    puts("PASS synthetic S3910 decode + normalized HID report, slots 0/9, glove, palm, release, duplicate, bounds, truncation and 131072 mapping checks.");
}
