// SPDX-License-Identifier: BSD-2-Clause-Patent
#import <Foundation/Foundation.h>
#import <Metal/Metal.h>
#include <atomic>
#include <cassert>
// HELPERS
// The OS descriptor is real. No Metal device or shader is needed.
static dispatch_semaphore_t held, started;
static std::atomic<int> inflight{0}, peak{0}, count{0};
@interface Fixture : NSObject
@end
@implementation Fixture
- (id<MTLRenderPipelineState>)newRenderPipelineStateWithDescriptor:(MTLRenderPipelineDescriptor *)d error:(NSError **)outError {
    int now=++inflight;
    int prior=peak;
    while (now>prior && !peak.compare_exchange_weak(prior,now)) {}
    dispatch_semaphore_signal(started);
    assert(!dispatch_semaphore_wait(held,dispatch_time(DISPATCH_TIME_NOW,3*NSEC_PER_SEC)));
    assert([d.label isEqual:@"before"]);
    --inflight;
    *outError=[NSError errorWithDomain:@"synthetic" code:7 userInfo:nil];
    return nil;
}
// METHODS
@end
static bool waitFor(dispatch_semaphore_t s, uint64_t ns) {
    return !dispatch_semaphore_wait(s,dispatch_time(DISPATCH_TIME_NOW,ns));
}
int main(void) {
    @autoreleasepool {
        held=dispatch_semaphore_create(0);
        started=dispatch_semaphore_create(0);
        auto returned=dispatch_semaphore_create(0);
        auto all=dispatch_semaphore_create(0);
        Fixture *obj=[Fixture new];
        const unsigned requests=12;
        dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
            for(unsigned i=0;i<requests;i++){
                auto d=[MTLRenderPipelineDescriptor new];d.label=@"before";
                [obj newRenderPipelineStateWithDescriptor:d completionHandler:^(id<MTLRenderPipelineState> s,NSError *e){
                    assert(!s && e.code==7);
                    if(++count==requests)dispatch_semaphore_signal(all);
                }];
                d.label=@"changed";
            }
            dispatch_semaphore_signal(returned);
        });
        assert(waitFor(started,NSEC_PER_SEC));
        bool early=waitFor(returned,NSEC_PER_SEC/2);
        assert(early==bool(NEW) && !count && inflight>=1);
        for(unsigned i=0;i<requests;i++)dispatch_semaphore_signal(held);
        if(!early)assert(waitFor(returned,NSEC_PER_SEC));
        assert(waitFor(all,NSEC_PER_SEC) && count==requests && !inflight && peak<=2);
        if(NEW){
            // A nested compile must progress even if its parent callback waits.
            auto d=[MTLRenderPipelineDescriptor new]; d.label=@"before";
            auto inner=dispatch_semaphore_create(0),outer=dispatch_semaphore_create(0);
            dispatch_semaphore_signal(held);dispatch_semaphore_signal(held);
            [obj newRenderPipelineStateWithDescriptor:d completionHandler:^(id<MTLRenderPipelineState>,NSError *){
                [obj newRenderPipelineStateWithDescriptor:d completionHandler:^(id<MTLRenderPipelineState>,NSError *e){
                    assert(e.code==7);dispatch_semaphore_signal(inner);
                }];
                assert(waitFor(inner,NSEC_PER_SEC));dispatch_semaphore_signal(outer);
            }];
            assert(waitFor(outer,2*NSEC_PER_SEC));
        }
        printf("R%d returned before compiler release=%d, completions=%d, peak=%d, nested=%d\n",62+NEW,early,int(count),int(peak),NEW);
    }
}
