// SPDX-License-Identifier: BSD-2-Clause-Patent
// Serial, callback-based path shared by a native IOHIDDevice and the host replay.
// A successful callback synchronously accepts the packet. Rejected packets do
// not change the last accepted contacts. Never retain caller-owned buffers.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include "S3910.h"
#include "Ace6tHidTouchReport.h"

namespace plrtouch {
constexpr unsigned slots=S3910_CONTACTS;
constexpr size_t reportSize=sizeof(Ace6tHidTouchReport::bytes);
static_assert(slots==10 && slots==Ace6tHidTouchReport::Slots && reportSize==62);
enum class View : uint8_t { Proportional, Center };
struct Layout {
    uint16_t panelW,panelH,viewW,viewH;
    View view;
    bool valid() const {
        return panelW>=2 && panelH>=2 && viewW>=2 && viewH>=2 &&
            panelW<=16384 && panelH<=16384 && viewW<=16384 && viewH<=16384 &&
            (view==View::Proportional || (view==View::Center &&
             viewW>=panelW-panelW/8 && viewW<=panelW+panelW/8 &&
             viewH>=panelH-panelH/8 && viewH<=panelH+panelH/8));
    }
    // Equivalent to Ace6tHomeInput::touchToView. Our descriptor accepts the
    // normalized 15-bit domain directly, avoiding the old intermediate range.
    uint16_t coordinate(uint16_t value,bool y) const {
        const uint32_t panel=y?panelH:panelW,canvas=y?viewH:viewW;
        if (view==View::Proportional || panel==canvas) return value;
        // For a valid layout the largest product is 32767 * 16383.
        uint32_t px=uint32_t(value)*(panel-1u)/32767u;
        if (canvas>=panel) px+=(canvas-panel)/2u;
        else {
            const uint32_t border=(panel-canvas)/2u;
            px=px>border ? px-border : 0u;
        }
        if (px>=canvas) px=canvas-1u;
        return uint16_t(px*32767u/(canvas-1u));
    }
};
struct Sink {
    void *context;
    int (*submit)(void *,const uint8_t *,size_t);
};
struct Stats {
    uint64_t received,unchanged,invalid,submitted,accepted,rejected,lifts,forcedRelease;
    uint32_t peakHeld;
};
struct Outcome {
    int input;
    int output;
    bool sent;
    bool accepted() const {return input>=0 && !output;}
};
struct Contacts {
    unsigned count=0;
    uint16_t xs[slots]{},ys[slots]{};
    uint8_t ids[slots]{};
    static Contacts unpack(const s3910_frame &frame) {
        Contacts result{};
        for(unsigned i=0;i<slots;++i) if(frame.contact[i].active) {
            unsigned at=result.count++;
            result.ids[at]=uint8_t(i);
            result.xs[at]=frame.contact[i].x;
            result.ys[at]=frame.contact[i].y;
        }
        return result;
    }
};
class Route {
    Layout geometry{};
    Sink sink{};
    Stats counters{};
    Ace6tHidTouchReport delivered{};
    bool busy=false, pendingRelease=false, pendingAll=false;
    bool sameHeld(const Ace6tHidTouchReport &next) const {
        if (delivered.held!=next.held) return false;
        for (unsigned i=0; i<slots; ++i) if (next.held&(1u<<i)) {
            size_t offset=1+i*Ace6tHidTouchReport::SlotBytes;
            if (memcmp(delivered.bytes+offset,next.bytes+offset,6)) return false;
        }
        return true;
    }
    Outcome deliver(Ace6tHidTouchReport &next,int source) {
        if (!next.finish() || sameHeld(next)) {
            ++counters.unchanged;
            return {source,0,false};
        }
        ++counters.submitted;
        busy=true;
        const int rc=sink.submit(sink.context,next.bytes,reportSize);
        busy=false;
        if (rc) {
            ++counters.rejected;
            if(next.releaseCount) {
                pendingRelease=true;
                pendingAll=next.downCount==0;
            }
            return {source,rc,true};
        }
        ++counters.accepted;
        counters.lifts+=next.releaseCount;
        if(next.downCount>counters.peakHeld)counters.peakHeld=next.downCount;
        delivered=next;
        pendingAll=pendingRelease=false;
        return {source,0,true};
    }
public:
    Route()=default;
    Route(const Route&)=delete;
    Route &operator=(const Route&)=delete;
    bool open(Layout l,Sink receiver) {
        if (sink.submit || !l.valid() || !receiver.context || !receiver.submit) return false;
        sink=receiver; geometry=l; counters={}; return true;
    }
    uint16_t held() const {return delivered.held;}
    Stats stats() const {return counters;}
    bool retryRequired() const {return pendingRelease;}
    bool fullReleasePending() const {return pendingAll;}
    Outcome release(int reason=0) {
        if (!sink.submit || busy) return {reason,busy?-16:-19,false};
        if(reason<0) ++counters.invalid;
        if (delivered.held) ++counters.forcedRelease;
        Ace6tHidTouchReport next(&delivered);
        return deliver(next,reason);
    }
    // If a release was rejected, require the last committed set to lift
    // before accepting new contacts. Do not silently acknowledge teardown.
    Outcome close() {
        auto result=release();
        if(!result.output) {sink={}; delivered=Ace6tHidTouchReport(); pendingAll=pendingRelease=false;}
        return result;
    }
    Outcome publish(unsigned n,const uint16_t *xs,const uint16_t *ys,const uint8_t *ids) {
        if (!sink.submit || busy) return {0,busy?-16:-19,false};
        ++counters.received;
        if(n>slots || (n && (!xs || !ys || !ids))) return release(-22);
        uint16_t seen=0;
        for(unsigned i=0;i<n;++i) {
            if(ids[i]>=slots || (seen&(1u<<ids[i])) || xs[i]>32767 || ys[i]>32767)
                return release(-71);
            seen|=uint16_t(1u<<ids[i]);
        }
        bool retried=false;
        if(pendingRelease) {
            auto flushed=release();
            if(flushed.output) return flushed;
            retried=flushed.sent;
        }
        Ace6tHidTouchReport next(&delivered);
        for(unsigned i=0;i<n;++i)
            next.put(ids[i],geometry.coordinate(xs[i],false),geometry.coordinate(ys[i],true));
        auto result=deliver(next,1);
        result.sent=result.sent||retried;
        return result;
    }
    Outcome frame(const s3910_frame &f) {
        const auto c=Contacts::unpack(f);
        return publish(c.count,c.xs,c.ys,c.ids);
    }
    Outcome payload(const uint8_t *p,size_t length,uint16_t maxX,uint16_t maxY) {
        s3910_frame f{};
        int rc=s3910_decode(p,length,maxX,maxY,&f);
        return rc<0?release(rc):frame(f);
    }
    // Use a previously initialized controller. Bus management stays with
    // the caller. A report error drains contacts and requires a fresh start.
    Outcome poll(s3910 &sensor) {
        if (!sink.submit || busy) return {0,busy?-16:-19,false};
        if (!sensor.bus.read || !sensor.bus.write || !sensor.bus.sleep_ms ||
            !sensor.ready || (sensor.version!=1 && sensor.version!=2)) return release(-19);
        s3910_frame f{};
        int rc=s3910_poll(&sensor,&f);
        if(rc<0) {sensor.ready=0;return release(rc);}
        if(!rc) return pendingRelease?release():Outcome{0,0,false};
        return frame(f);
    }
};

// A rejected all-up can be the controller's final report, with no subsequent
// hardware callback. Never fabricate a new touch or replay a partial gesture.
class ReleaseTimer {
    unsigned attempts=0;
public:
    unsigned delayMS(const Route &route) {
        if(!route.fullReleasePending()) {attempts=0;return 0;}
        return attempts<6 ? 8u<<attempts : 0;
    }
    Outcome fire(Route &route) {
        if(!delayMS(route)) return {0,0,false};
        ++attempts;
        auto result=route.release();
        if(!route.fullReleasePending()) attempts=0;
        return result;
    }
};
}
