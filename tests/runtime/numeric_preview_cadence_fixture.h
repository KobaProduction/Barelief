#pragma once
#include "../support/desktop_frame_fixture.h"
#include "../support/frame_access.h"
#include "../support/numeric_transport_fixture.h"
#include <control/numeric_desktop_host.h>
#include <algorithm>
#include <atomic>
#include <chrono>
#include <thread>
#include <QTimer>
namespace cadence_fixture {
using namespace transport_fixture;
struct CadenceObservation {
 std::size_t count=0,gaps=0;std::uint64_t previous=0;std::array<double,1024> gap_ms{};
 static std::uint64_t now(){return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();}
 void tick(){const auto time=now();if(previous&&gaps<gap_ms.size())gap_ms[gaps++]=double(time-previous)/1e6;previous=time;++count;}
 double p99_gap(){if(!gaps)return 0;std::sort(gap_ms.begin(),gap_ms.begin()+gaps);return gap_ms[(gaps*99+99)/100-1];}
};
struct CadenceScenario {
 NumericDesktopHost host;domain::NumericProcessingGraph graph=transport_fixture::graph();
 std::atomic_size_t calls{0},accepted{0},taps{0};std::atomic_bool stop{false};
 CadenceObservation engine_clock,baseline_clock;bool recording=false;QTimer* baseline=nullptr;
 std::uint64_t sample_start=0,sample_end=0,tap=0;int slow_interval=0,fast_interval=0;
 std::size_t slow=0,slow_taps=0,slow_accepted=0,attempts=0,retries=0;
 std::uint64_t first_retry=0,failed_sequence=0,producer_epoch=0,graph_revision=0;
 Status failure=Status::ok;std::thread producer;
 void install_loss_sensitive_tap(){
  tap=host.local_engine()->subscribe_numeric_tap({sink(graph)},[&](const auto& f){
   if(f.status!=Status::ok||!f.frame||!f.frame.stamp().available)return;
   const auto payload=f.frame.number(0,0);
   const auto* pulse=payload?std::get_if<std::uint64_t>(&*payload):nullptr;
   if(pulse&&*pulse&&*pulse==f.frame.stamp().source_sequence)++taps;
  },{});
  require(tap!=0,"cadence independent tap subscription");
 }
 void prepare(){
  {Replies replies(host);replies.accepted(apply(graph));}
  require(host.subscribe_numeric_frames({sink(graph)}),"cadence subscription");settle();
  install_loss_sensitive_tap();
  host.local_engine()->set_numeric_frame_handler([&](const auto& f){if(f.frame&&pipeline::frame_view(f.frame).stamp.available){++calls;if(recording)engine_clock.tick();}});
  host.set_numeric_preview_cadence_hz(20);
  QMetaObject::invokeMethod(host.local_engine(),[&]{slow_interval=host.local_engine()->numeric_preview_interval_ms();},Qt::BlockingQueuedConnection);
 }
 bool supply(const NumericContract& c,const PlaneLayout& plane,const auto& state,std::uint64_t& sequence){
  const auto stamp=feed_stamp(state,sequence);
  ++attempts;
  const auto status=desktop_frame_fixture::feed(*host.local_engine(),0,{stamp,NumericView{&c,std::as_bytes(std::span(&sequence,1)),std::span(&plane,1),{1,1}}});
  if(status==Status::would_block){
   if(retries++==0)first_retry=sequence;
   return true;
  }
  if(status!=Status::ok){failure=status;failed_sequence=sequence;return false;}
  ++accepted;
  ++sequence;
  return true;
 }
 void produce(){
  const auto c=contract();const PlaneLayout plane{0,{8,0}};const auto state=host.snapshot();
  producer_epoch=state.epoch;graph_revision=state.graph_revision;
  std::uint64_t sequence=1;auto deadline=std::chrono::steady_clock::now();
  while(!stop.load()){
   if(!supply(c,plane,state,sequence))return;
   deadline=std::max(deadline+std::chrono::milliseconds(2),std::chrono::steady_clock::now());
   while(!stop.load()&&std::chrono::steady_clock::now()<deadline)std::this_thread::yield();
  }
 }
 void start(){producer=std::thread([&]{produce();});settle(500);slow=calls.load();slow_taps=taps.load();slow_accepted=accepted.load();}
 void start_baseline(){
  fast_interval=host.local_engine()->numeric_preview_interval_ms();
  baseline=new QTimer(host.local_engine());baseline->setTimerType(Qt::PreciseTimer);baseline->setInterval(8);
  QObject::connect(baseline,&QTimer::timeout,host.local_engine(),[&]{if(recording)baseline_clock.tick();});
  recording=true;sample_start=CadenceObservation::now();baseline->start();
 }
 void fast(){host.set_numeric_preview_cadence_hz(120);QMetaObject::invokeMethod(host.local_engine(),[&]{start_baseline();},Qt::BlockingQueuedConnection);}
 void finish_worker(){sample_end=CadenceObservation::now();recording=false;delete baseline;host.local_engine()->unsubscribe_numeric_tap(tap);host.local_engine()->set_numeric_frame_handler({});}
 void finish(bool require_native_target){
  settle(require_native_target?2000:1000);stop=true;producer.join();
  require(QMetaObject::invokeMethod(host.local_engine(),[&]{finish_worker();},Qt::BlockingQueuedConnection),"cadence callback teardown worker barrier");
 }
 void report(bool require_native_target,double seconds,double engine_hz,double baseline_hz){
  std::fprintf(stderr,"preview cadence scope=%s policy20ms=%d policy120ms=%d sample_s=%.6f slow500ms=%zu engine_count=%zu engine_hz=%.3f engine_gap_p99_ms=%.3f baseline8_count=%zu baseline8_hz=%.3f baseline8_gap_p99_ms=%.3f accepted=%zu/%zu accepted_hz=%.3f slow_taps=%zu\n",
   require_native_target?"native120":"functional-clock-comparison",slow_interval,fast_interval,seconds,slow,engine_clock.count,engine_hz,engine_clock.p99_gap(),baseline_clock.count,baseline_hz,baseline_clock.p99_gap(),slow_accepted,accepted.load()-slow_accepted,(accepted.load()-slow_accepted)/seconds,slow_taps);
  std::fprintf(stderr,"cadence ingress attempts=%zu would_block=%zu first_retry_sequence=%llu terminal_status=%d failed_sequence=%llu producer_epoch=%llu graph_revision=%llu generation=1\n",
   attempts,retries,static_cast<unsigned long long>(first_retry),int(failure),static_cast<unsigned long long>(failed_sequence),
   static_cast<unsigned long long>(producer_epoch),static_cast<unsigned long long>(graph_revision));
 }
 void verify(bool require_native_target){
  const double seconds=double(sample_end-sample_start)/1e9;
  const double engine_hz=engine_clock.count/seconds,baseline_hz=baseline_clock.count/seconds;
  report(require_native_target,seconds,engine_hz,baseline_hz);
  require(failure==Status::ok,"preview cadence ingress refused the retained producer frame");
  require(slow_accepted>100&&accepted.load()-slow_accepted>200,"preview cadence producer was not admitted above requested rate");
  require(slow>=5&&slow<=15,"preview cadence ignored cold20Hz policy");
  require(slow_taps>2*slow,"GUI cadence throttled loss-sensitive tap delivery");
  require(slow_interval==50&&fast_interval==8,"typed cadence did not configure requested Qt timer policy");
  require(baseline_hz>30,"platform clock baseline did not progress sufficiently to evaluate delivery");
  require(engine_hz>=baseline_hz*.85&&engine_hz<=baseline_hz*1.25+4,"preview delivery diverges from same-worker8ms precise timer baseline");
  if(require_native_target)require(engine_hz>=114&&baseline_hz>=114,"native worker delivery or platform clock did not sustain95percent of120Hz");
 }
};
inline void preview_cadence(bool require_native_target=false){CadenceScenario scenario;scenario.prepare();scenario.start();scenario.fast();scenario.finish(require_native_target);scenario.verify(require_native_target);}
}
