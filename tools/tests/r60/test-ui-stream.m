// SPDX-License-Identifier: BSD-2-Clause-Patent
// Replace only LoggingSupport and the console. Execute the generated production
// callback, dispatch queue, fragment encoder, heartbeat and shutdown path.
#include <stdio.h>
#include <stdarg.h>
#include <unistd.h>
static int broken, delayed;
static int syntheticConsole(const char *fmt,...) {
    if (broken && !--broken) return -1;
    if (delayed) usleep(200);
    va_list ap; va_start(ap,fmt); int n=vprintf(fmt,ap); va_end(ap);
    return n;
}
#define PLR_UI_PRINT syntheticConsole
#define main localGeneratedMain
#include "generated.m"
#undef main
#include <assert.h>
static fx_stream_block saved;
static PlrStreamEvent state;
static char streamToken;
static const char *message;
static fx_stream_entry *expected;
static unsigned logCalls,traceCalls,activityCalls;
@interface SyntheticActivity : NSObject <PlrActivityMessage>
@end
@implementation SyntheticActivity
+ (id)activityEventFromStreamEntry:(fx_stream_entry *)entry {
    assert(entry==expected);
    ++activityCalls;
    if (entry->type==0x999) return nil;
    if (entry->type==0x888) @throw [NSException exceptionWithName:@"Synthetic" reason:@"Missing" userInfo:nil];
    return [[self alloc] init];
}
- (NSString *)eventMessage {
    return [NSString stringWithFormat:@"before%Cafter 🧪",(unichar)0];
}
@end
static char *logText(void *event) {
    assert(event==&expected->word56);
    logCalls++;
    return strdup(message);
}
static char *traceText(void *event) {
    assert(event==&expected->word56);
    traceCalls++;
    return strdup("trace\nline");
}
static void *start(pid_t pid,uint32_t flags,fx_stream_block handler) {
    assert(pid==-1 && flags==0x120);
    saved=handler;
    return &streamToken;
}
static void eventHandler(void *stream,PlrStreamEvent handler) {
    assert(stream==&streamToken);
    state=handler;
}
static void issue(uint32_t type,const char *path,int pid,const char *data,uint8_t level) {
    fx_stream_entry *entry=calloc(1,256);
    entry->type=type;
    entry->pid=pid;
    entry->word32=(uintptr_t)path;
    entry->word56=((uint64_t)level<<8);
    uint64_t timing[]={0xfedcba9876543210ull,0x87654321fedcba98ull};
    memcpy(entry->rest,timing,sizeof timing);
    message=data;
    expected=entry;
    assert(saved(entry,0));
    memset(entry,0xd3,256);
    free(entry);
    expected=NULL;
}
static void resumeStream(void *stream) {
    assert(stream==&streamToken && state);
    state(stream,1);
    char path[128];
    for (unsigned i=0;i<PLR_UI_SOURCES;i++) {
        snprintf(path,sizeof path,"/test/%s",plrUiNames[i]);
        issue(0x400,path,i+1,"QMI timeout canary@invalid.test +000001234 UUID-fixture\n中文 🛜 ( ) \\x00 []\r\t  ",16);
        memset(path,0x5a,sizeof path);
    }
    issue(0x400,"/unlisted/Unknown-⚙️",-1,"trailing spaces   ",2);
    issue(0x400,NULL,0,"invalid\xff\x80",1);
    issue(0x480,"/Preferences",17,"",17);
    issue(0x300,"/CommCenter",19,NULL,2);
    issue(0x201,"/MobilePhone",20,NULL,0);
    issue(0x203,"/VoiceMemos",21,NULL,0);
    issue(0x999,NULL,22,NULL,0);
    issue(0x888,NULL,23,NULL,0);
    issue(0x400,"/unlisted/Phone",-2,"longer than one TTL. panic(cpu 2 caller 0): quoted",0);
    char *longText=malloc(32769);
    memset(longText,'A',32768); longText[32768]=0;
    issue(0x400,"/unlisted/long",24,longText,2);
    free(longText);
    for (unsigned n=0;n<768;n++) issue(0x400,"/SpringBoard",25,"rapid context",0);
    assert(logCalls==PLR_UI_SOURCES+5+768 && traceCalls==1 && activityCalls==4);
    assert(saved(NULL,0));
    state(stream,2);
}
int main(int argc,char **argv) {
    @autoreleasepool {
        if (argc==2) {
            if (!strcmp(argv[1],"failure")) {
                char raw[1000]; memset(raw,'y',sizeof(raw));
                broken=2;
                plrUiEmit(1,71,1,0x400,0,23,17,70,"",raw,sizeof(raw));
                assert(!plrUiChannels[1].sent && plrUiWriteErrors==1);
                plrUiEmit(1,71,2,0x400,0,23,17,71,"",raw,1);
                assert(plrUiChannels[1].sent==1 && plrUiWriteErrors==1);
                return 0;
            }
            delayed=!strcmp(argv[1],"slow");
            if (!strcmp(argv[1],"large")) {
                size_t size=8*1024*1024+337;
                char *large=malloc(size);
                assert(large);
                memset(large,'x',size);
                memcpy(large+65535,"\xe6\xb5\x8b\xe8\xaf\x95",6);
                memcpy(large+size-5,"\n\0\xff\"\\",5);
                plrUiEmit(PLR_UI_SOURCES,8,1,0x400,16,123,456,789,"unknown-long",large,size);
                free(large);
                plrUiEmit(1,9,1,0x400,0,789,900,1234,"","next",4);
                return 0;
            }
            if (!strcmp(argv[1],"extreme")) {
                plrUiEmit(PLR_UI_SOURCES,INT_MIN,UINT64_MAX,UINT32_MAX,255,UINT64_MAX,UINT64_MAX,
                          UINT64_MAX,"canary","Z",1);
                return 0;
            }
            if (!strcmp(argv[1],"load")) {
                const char *body="foreground test message long payload with spaces, body 1234567890 runtime launch status and bytes";
                for (uint64_t i=1;i<=50000;i++)
                    plrUiEmit(3,1024,i,0x400,1,i,i+3,i+4,"",body,strlen(body));
                return 0;
            }
        }
        assert(plrLocalStream(start,resumeStream,logText,traceText,eventHandler,[SyntheticActivity class])==1);
        return 0;
    }
}
