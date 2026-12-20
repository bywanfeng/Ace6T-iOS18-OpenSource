// Host regression, using actual generated functions and a synthetic monotonic clock.
// rustc --edition=2021 motion-audio.rs -o "$TMPDIR/check-motion"
// "$TMPDIR/check-motion" path/to/plr-peripherals [--before]
// --before expects the R66 pre-fix source. No physical bus or authorization.
use std::{env, fs, path::PathBuf, process::Command};

fn main() {
    let mut args = env::args_os().skip(1);
    let stage = PathBuf::from(args.next().expect("staged peripheral directory"));
    let before = match args.next() {
        Some(s) => {
            assert_eq!(s, "--before");
            true
        }
        None => false,
    };
    assert!(args.next().is_none());
    let motion = fs::read_to_string(stage.join("PlrMotion.cpp")).unwrap();
    let audio = fs::read_to_string(stage.join("Ace6tAdsp.cpp")).unwrap();
    let pump = &motion[motion.find("void pump(uint64_t now)").unwrap()..];
    let pump = pump.split_once("} // namespace").unwrap().0;
    let poll = &motion[motion.find("bool plr_motion_opened()").unwrap()..];
    let worker =
        &audio[audio.find("void maintainMotion(").unwrap()..audio.find("int runAdsp()").unwrap()];
    let scratch = env::temp_dir().join(format!("motion-audio-{}", std::process::id()));
    fs::create_dir(&scratch).unwrap();
    let unit = scratch.join("probe.cpp");
    let bin = scratch.join("probe");
    fs::write(&unit, [PRE, pump, poll, worker, CASES].join("\n")).unwrap();
    let built = Command::new("clang++")
        .args([
            "-std=c++17",
            "-O1",
            "-fsanitize=address,undefined",
            "-fno-sanitize-recover=all",
            if before { "-DBEFORE=1" } else { "-DBEFORE=0" },
        ])
        .arg(&unit)
        .arg("-o")
        .arg(&bin)
        .status()
        .unwrap();
    let passed = built.success() && Command::new(&bin).status().unwrap().success();
    fs::remove_dir_all(scratch).unwrap();
    assert!(passed);
}

const PRE: &str = r#"
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstring>
#define IOLog(...) ((void)0)
struct Link {bool broken{}, version_agreed=true;} link;
struct Channel {bool up=true;} ch,rpc,gpr;
struct Remote {unsigned node=1,port=3;};
struct Sample {unsigned ticks=1;};
struct Stream {
 bool pending{},requested{},configured{};
 unsigned attempts{},transaction{};
 uint64_t retry{};
 Sample latest;
 struct {bool valid(){return true;}} uid;
};
enum {sns=400,Count=1,QCOM_QRTR_PORT_CTRL=999,QCOM_QRTR_NODE_BROADCAST=999,clientBase=2,packets=4};
struct Router {
 Channel *channel=&ch;
 Link *link=&::link;
 struct {bool hello_sent=true; Remote remote[1];} qrtr;
 bool expired{},stalled{};
 uint64_t deadline{},summary{},second=1000;
 unsigned node=1,port=3,depth{},serial{};
 Stream streams[Count];
} router;
unsigned tick,stopped,submitted,timeout,recovered,polls,bound;
uint64_t mach_absolute_time(){return tick;}
uint64_t plrAudioNow(){return tick;}
void IOSleep(unsigned ms){assert(ms==1 || ms==5);tick+=ms;assert(tick<20000);}
int qcom_qrtr_find_remote(void*,int){return 0;}
void qcom_qrtr_start(void*){assert(false);}
void resetEndpoint(){assert(false);}
int request(...){assert(false);return 0;}
int qcom_qrtr_send_data(...){assert(false);return 0;}
void flush(){}
void plr_motion_submit(unsigned,Sample){assert(!stopped);++submitted;}
void plr_motion_stop_hid(){++stopped;}
void logStats(const char* s){
 if(!strcmp(s,"timeout"))++timeout;
 if(!strcmp(s,"recovered"))++recovered;
}
void startPendingWifi(){}
namespace plraudio {
struct Playback {enum Phase {Idle,Armed,Map,Live,Closed,Failed};Phase phase=Live;} playback;
struct Program{} program;
namespace adsp {
struct Transport{
 enum State{Off,Prepared,NoOwner,Starting,Registering,Online,Lost};
 State state=Online;
 Playback *play=&playback;
 Program *program=&plraudio::program;
 Channel *channel=&rpc,*gpr=&::gpr;
};
}
adsp::Transport transport;
namespace route {
struct Monitor{uint64_t start;unsigned seq;bool done(){return seq>0;}bool due(uint64_t){return ++seq==1;}};
struct Credits{void sample(Link&){}};
}
}
bool plrGprLost=false;
struct {unsigned packets{},records{};} plrRoute;
enum {SpfReady};
struct{unsigned state{};} apm;
unsigned plrInspectRoute(){return 4096;}
using namespace plraudio;
using Driver=adsp::Transport;
enum Scenario{Passive,NoGrant,EarlyBroken,Starting,NoJoin,Sustained,Recover,LostRpc,LostGpr,LostOwner,Broken,OutputFail,Joined,NoSensor,NilBinding,Ended};
Scenario scenario;
void observeRoute(Link&,unsigned,unsigned,unsigned,uint64_t now,bool){
 if(now>=bound+301){
    if(scenario==LostOwner || scenario==Recover || scenario==NoSensor)transport.state=Driver::Lost;
    if(scenario==OutputFail)playback.phase=Playback::Failed;
    if(scenario==Joined){transport.state=Driver::Online;playback.phase=Playback::Live;}
 }
}
struct {decltype(&observeRoute) poll=&observeRoute;} plrRouteHooks;
struct Ace6tSmemBus{
 void pollGlink(Link& l) {
    ++polls;
    if(scenario==EarlyBroken && tick>=201)l.broken=true;
    if(scenario==Recover && tick==bound+101)router.streams[0].pending=true;
    if(tick>=bound+301){
       if(scenario==LostRpc)rpc.up=false;
       if(scenario==LostGpr)plrGprLost=true;
       if(scenario==Broken)l.broken=true;
    }
    if(tick>=bound+1001 && (scenario==Sustained || scenario==Joined))l.broken=true;
 }
};
"#;
const CASES: &str = r#"
int main(){
 for(unsigned previous=0;previous<2;++previous){
  bound=previous?5000:10000;
  for(int k=0;k<Ended;++k){
   scenario=Scenario(k);
   tick=1;
   stopped=submitted=timeout=recovered=polls=0;
   link={};router={};rpc={};ch={};gpr={};
   playback={};transport={};plrGprLost=false;
   plrRouteHooks.poll=scenario==Passive?nullptr:observeRoute;
   router.streams[0].pending=previous;
   if(scenario==NoGrant)transport.state=Driver::NoOwner;
   if(scenario==NilBinding)transport.play=nullptr;
   if(scenario==NoSensor)ch.up=false;
   if(scenario==Starting || scenario==Joined || scenario==NoJoin){
      playback.phase=Playback::Armed;
      if(scenario!=NoJoin)transport.state=Driver::Starting;
   }
   Ace6tSmemBus bus{};
   assert(!plr_motion_poll(false) && !router.deadline);
   maintainMotion(bus);
   unsigned want=scenario==NoSensor?10000:bound;
   if(scenario==EarlyBroken)want=200;
   if(!BEFORE){
     switch(scenario){
       case Starting:case NoJoin:want+=3000;break;
       case Joined:case Sustained:want+=1000;break;
       case Recover:want+=5100;break;
       case LostOwner:case LostRpc:case LostGpr:case Broken:case OutputFail:want+=300;break;
       case NoSensor:want=previous?10000:10300;break;
       default:break;
     }
   }
   const bool resumed=!BEFORE && scenario==Recover;
   if(tick!=want+1)fprintf(stderr,"scenario=%d expected=%u observed=%u\n",k,want,tick-1);
   assert(tick==want+1 && polls>0);
   assert(submitted==(scenario==NoSensor ? 0:previous)+unsigned(resumed));
   assert(timeout==unsigned(scenario!=EarlyBroken)+unsigned(resumed));
   assert(recovered==unsigned(resumed));
   assert(stopped==(BEFORE && scenario!=EarlyBroken ? 2:1));
   if(!BEFORE)assert(router.expired);
   if(scenario==Sustained || scenario==Recover || scenario==NoGrant)
       printf("before=%d deadline=%u scenario=%d exit_ms=%u samples=%u recoveries=%u broken=%u\n",
              BEFORE,bound,k,tick-1,submitted,recovered,unsigned(link.broken));
  }
 }
 printf("host-only %d cases\n",2*int(Ended));
}
"#;
