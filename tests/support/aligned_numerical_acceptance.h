#pragma once
#include <dsp_kernels/pcm_resampler.h>
// Analytical oracles for the portable executor. All observation storage is
// prepared before processing; callbacks inspect borrowed frames synchronously.
namespace aligned_acceptance {
using namespace canonical_test;
inline constexpr auto short_fft_size=std::min<std::size_t>(512,fft_size/2);
inline void resampler_range(){dsp_kernels::PcmResampler resampler;
 check(resampler.advance_input(INT64_MAX,0)&&resampler.input_contiguous(INT64_MAX),"resampler zero count at signed upper limit");
 check(!resampler.advance_input(INT64_MAX,1)&&resampler.input_contiguous(INT64_MAX),"resampler signed addition overflow leaves state unchanged");
 check(resampler.advance_input(INT64_MIN,1)&&resampler.input_contiguous(INT64_MIN+1),"resampler negative timestamp range");
 const auto maximum=std::numeric_limits<std::size_t>::max();
 if(std::in_range<std::int64_t>(maximum))check(resampler.advance_input(0,maximum)&&resampler.input_contiguous(std::int64_t(maximum)),"resampler size_t32 full range");
 else check(!resampler.advance_input(0,maximum)&&resampler.input_contiguous(INT64_MIN+1),"resampler size_t64 out-of-signed-range refusal");
}
struct PairedFeed {
 Feed& feed;GraphExecutor& executor;AlignedObserved& out;
 void send(NodeId source,PortId lane,std::int64_t begin,float value,std::uint64_t generation,bool impulse,const char* reason){
  auto frame=feed.frame(127);feed.samples.fill(value);if(impulse)feed.samples[63]+=2;
  frame.stamp.generation=generation;frame.stamp.has_sample_interval=true;frame.stamp.sample_begin=begin;
  frame.stamp.sample_count=127;frame.stamp.timestamp_ticks=begin+126;
  const auto before=allocations;
  check(executor.process_numeric_ports(source,lane,frame,{},{aligned_output,nullptr,nullptr,&out})==Status::ok&&allocations==before,reason);
 }
 void impulse(PortId lane,std::int64_t begin,std::uint64_t generation,float base,bool impulse){send(1,lane,begin,base,generation,impulse,"impulse/generation hot path noalloc");}
 void group(NodeId source,PortId lane,std::int64_t begin,float value){send(source,lane,begin,value,4,false,"group revision ingress noalloc");}
};
inline void verify_impulse(PairedFeed& send,AlignedObserved& out){
 send.impulse(0,0,4,0,true);check(out.calls[0]==0,"delayed lane cannot prematurely emit impulse");send.impulse(1,0,4,0,false);
 check(out.calls[0]==1&&out.count==127,"impulse paired output");
 for(std::size_t i=0;i<127;++i)check(out.samples[i]==(i==63?1.f:0.f),"impulse preserves exact sample index and mean");
}
inline void verify_generation(PairedFeed& send,AlignedObserved& out){
 send.impulse(0,127,4,9,false);send.impulse(0,0,5,2,false);check(out.calls[0]==1,"new generation waits for both lanes");send.impulse(1,0,5,4,false);
 check(out.calls[0]==2&&out.stamp.generation==5&&out.stamp.sample_begin==0&&out.stamp.discontinuity,"paired generation replaces old cohort");
 for(std::size_t i=0;i<127;++i)check(out.samples[i]==3,"generation excludes every old queued sample");
}
inline void impulse_and_generation(){
 auto g=aligned_fixture(2);GraphExecutor e(profile());graph_core::PreparedExecution pending;
 prepare(e,g,pending);check(e.apply(std::move(pending))==Status::ok,"impulse aligned Apply");Feed feed(g);AlignedObserved out;PairedFeed send{feed,e,out};
 verify_impulse(send,out);verify_generation(send,out);
 std::puts("aligned impulse/full-vector/delayed lane/source generation/noalloc PASS");
}
inline ConfiguredProcessingNode group_selector(const OwnedProcessingContract& pcm){
 ConfiguredProcessingNode selector;selector.id=30;selector.kind="InputSelector";
 selector.parameters=TransformProcessingParameters{{{"selected_input",NumericLiteral{std::uint64_t{0}}},{"channels_per_stream",NumericLiteral{std::uint64_t{2}}}}};
 for(PortId port=0;port<4;++port)selector.inputs.push_back({port,PortDirection::Input,pcm});
 for(PortId port=0;port<2;++port)selector.outputs.push_back({port,PortDirection::Output,pcm});return selector;
}
inline NumericProcessingGraph group_graph(){
 auto g=aligned_fixture(2);auto second=node(g,1);second.id=2;g.nodes.push_back(second);const auto pcm=node(g,1).outputs[0].contract;
 g.nodes.push_back(group_selector(pcm));g.edges={{1,30,0,0},{1,30,1,1},{2,30,0,2},{2,30,1,3},{30,20,0,0},{30,20,1,1}};return g;
}
inline void switch_group(NumericProcessingGraph& g,GraphExecutor& e,graph_core::PreparedExecution& pending,PairedFeed& send,AlignedObserved& out){
 std::get<TransformProcessingParameters>(node(g,30).parameters).values[0].value=NumericLiteral{std::uint64_t{1}};
 prepare(e,g,pending);check(e.apply(std::move(pending))==Status::ok,"one Apply switches entire group");send.group(2,0,0,6);send.group(2,1,0,8);
 check(out.calls[0]==2&&out.stamp.discontinuity,"group Apply emits new discontinuity");
 for(std::size_t i=0;i<127;++i)check(out.samples[i]==7,"group Apply cannot mix queued old lane with new source");
}
inline void group_revision(){
 auto g=group_graph();GraphExecutor e(profile());graph_core::PreparedExecution pending;
 prepare(e,g,pending);check(e.apply(std::move(pending))==Status::ok,"group revision initial Apply");Feed feed(g);AlignedObserved out;PairedFeed send{feed,e,out};
 send.group(1,0,0,2);send.group(1,1,0,4);check(out.calls[0]==1&&out.values[0]==3,"old group matched mean");send.group(1,0,127,100);
 switch_group(g,e,pending,send,out);
 std::puts("selector whole-group single Apply/aligned stale-tail exclusion/noalloc PASS");
}
struct DeadlineObservation {std::size_t samples=0;unsigned calls=0,unavailable=0;bool discontinuity=false;float expected=3;};
inline void deadline_output(void* user,const NumericPortFrameView& frame){if(frame.identity.node!=20)return;auto& out=*static_cast<DeadlineObservation*>(user);
 if(!frame.frame.stamp.available){++out.unavailable;return;}const auto& view=std::get<NumericView>(frame.frame.payload);++out.calls;out.samples+=view.actual[0];out.discontinuity=frame.frame.stamp.discontinuity;
 for(std::size_t i=0;i<view.actual[0];++i){float actual=0;check(load_element(view,{0,i,0},actual)==Status::ok&&actual==out.expected,"deadline exact paired payload");}
}
inline NumericProcessingGraph deadline_graph(bool comparison=false){auto g=aligned_fixture(2,comparison);
 for(auto& n:g.nodes)for(auto* ports:{&n.inputs,&n.outputs})for(auto& port:*ports){auto c=std::get<NumericContract>(port.contract.view());if(c.shape.rank!=Rank::Vector)continue;c.shape.extents[0]={0,8192};port.contract=core_regression::own(c);}return g;
}
struct DeadlineFeed {NumericContract contract;std::vector<float> samples=std::vector<float>(8192);PlaneLayout plane{0,{4,0}};std::uint64_t sequence=0;
 explicit DeadlineFeed(const NumericProcessingGraph& g):contract(std::get<NumericContract>(g.nodes[0].outputs[0].contract.view())){}
 FrameStamp next_stamp(std::int64_t begin,std::size_t count,std::uint64_t generation,Ratio latency){FrameStamp stamp;stamp.sequence=stamp.source_sequence=++sequence;stamp.producer_epoch=17;stamp.generation=generation;stamp.has_sample_interval=true;stamp.sample_begin=begin;stamp.sample_count=count;stamp.timestamp_ticks=begin+std::int64_t(count)-1;stamp.latency_seconds=latency;
  return stamp;
 }
 void send(GraphExecutor& e,DeadlineObservation& out,PortId lane,std::int64_t begin,std::size_t count,float value,std::uint64_t generation=4,Ratio latency={0,1}){
  std::fill(samples.begin(),samples.end(),value);const auto stamp=next_stamp(begin,count,generation,latency);
  const auto before=allocations;check(e.process_numeric_ports(1,lane,{stamp,NumericView{&contract,std::as_bytes(std::span(samples)),std::span(&plane,1),{count,1},{},{}}},{},{deadline_output,nullptr,nullptr,&out})==Status::ok&&allocations==before,"deadline ingress noalloc");
 }
};
inline void activate_deadline(GraphExecutor& e,const NumericProcessingGraph& graph){graph_core::PreparedExecution pending;prepare(e,graph,pending);check(e.apply(std::move(pending))==Status::ok,"deadline Apply");}
inline NumericRuntimeProfile aligned_output_profile(){
    auto result=profile();
    // A long input is still one contiguous output window in these cases.
    // Reserve additional bounded windows for a split or boundary marker.
    result.max_windows_per_ingress=8;
    return result;
}
inline void deadline_boundary(const NumericProcessingGraph& g){ GraphExecutor boundary(aligned_output_profile());activate_deadline(boundary,g);DeadlineFeed feed(g);DeadlineObservation out;
 feed.send(boundary,out,0,0,4800,2);feed.send(boundary,out,0,4800,1,2);feed.send(boundary,out,1,0,1,4);
 check(out.samples==1&&boundary.mixer_input_stats(20,0)->underrun_samples==0,"exact100ms boundary still matches");
}
inline void deadline_expiration(const NumericProcessingGraph& g){ GraphExecutor expired(aligned_output_profile());activate_deadline(expired,g);DeadlineFeed late(g);DeadlineObservation out;
 late.send(expired,out,0,0,4800,2);late.send(expired,out,0,4800,2,2);late.send(expired,out,0,4802,1,2);
 check(expired.mixer_input_stats(20,0)->underrun_samples==2,"source deadline expires oldest unmatched prefix before capacity overflow");
 late.send(expired,out,1,0,2,4);check(out.calls==0,"late expired positions cannot revive");late.send(expired,out,1,2,127,4);
 check(out.samples==127&&out.discontinuity,"deadline recovers at matching live positions");
 // New generations reset watermark; old high-water cannot expire restarted data.
 late.send(expired,out,0,0,127,2,5);late.send(expired,out,1,0,127,4,5);check(out.samples==254&&out.discontinuity,"deadline watermark resets with generation");
}
inline void deadline_oversized(const NumericProcessingGraph& g){ GraphExecutor oversized(aligned_output_profile());activate_deadline(oversized,g);DeadlineFeed big(g);DeadlineObservation out;
 big.send(oversized,out,0,0,8192,2);big.send(oversized,out,1,0,8192,4);
 check(out.samples==8192&&oversized.mixer_input_stats(20,0)->dropped_samples==0&&oversized.mixer_input_stats(20,1)->dropped_samples==0,"matching oversized capture pair survives sequential lane delivery");
}
inline void deadline_comparison(){ auto comparison=deadline_graph(true);GraphExecutor metric(aligned_output_profile());activate_deadline(metric,comparison);DeadlineFeed energy(comparison);DeadlineObservation out;out.expected=0;
 energy.send(metric,out,0,0,512,1);energy.send(metric,out,1,0,512,1);check(out.calls==1,"deadline Comparison baseline");
 energy.send(metric,out,0,512,4800,1);energy.send(metric,out,0,5312,1,1);check(out.unavailable==0,"Comparison exact deadline retains current value");
 energy.send(metric,out,0,5313,1,1);check(out.unavailable>0&&out.calls==1,"deadline clears stale Comparison without waiting for gap/overflow");
}
inline void deadline_regressions(){auto g=deadline_graph();deadline_boundary(g);deadline_expiration(g);deadline_oversized(g);deadline_comparison(); std::puts("SourceAligned100ms source-interval deadline/boundary/late/generation/oversized8192/Comparison/noalloc PASS");
}
struct PhysicalObservation {std::size_t fs=0,n=0;unsigned fft=0,mel=0;bool full=false;};
inline void physical_fft(const NumericPortFrameView& frame,const NumericView& view,PhysicalObservation& out){++out.fft;check(view.actual[0]==out.n/2,"real FFT bin count");const auto& axis=view.contract->coordinates[0];check(axis.mode==CoordinateMode::Regular&&axis.unit==NumericUnit::Hertz&&axis.step==Ratio(out.fs,out.n),"real FFT Hz grid Fs/N");
  if(frame.frame.stamp.timestamp_ticks>=std::int64_t(out.n))for(std::size_t bin=0;bin<view.actual[0];++bin){
   float value=0;check(load_element(view,{0,bin,0},value)==Status::ok&&std::abs(value)<1e-5f,"constant has no positive-frequency energy");
  }
}
inline void physical_mel(const NumericView& view,PhysicalObservation& out){++out.mel;check(view.actual[0]==50&&view.coordinates.axes[0].size()==50*8,"real Mel centres complete");
  for(std::size_t band=0;band<50;++band){std::uint64_t bits=0;for(unsigned byte=0;byte<8;++byte)bits|=std::uint64_t(std::to_integer<unsigned>(view.coordinates.axes[0][band*8+byte]))<<(8*byte);
   const double actual=std::bit_cast<double>(bits),expected=700.*std::expm1(std::log1p(double(out.fs)/1400.)*double(band+1)/51.);
   check(std::isfinite(actual)&&std::abs(actual-expected)<1e-8,"real nonlinear Mel centre matches source Fs");}
}
inline void physical_dc(const NumericPortFrameView& frame,const NumericView& view,PhysicalObservation& out){
 if(frame.frame.stamp.timestamp_ticks<std::int64_t(out.n))return;
 float dc=0;check(load_element(view,{0,0,0},dc)==Status::ok&&std::abs(dc-.25f)<1e-5f,"separate signed DC matches the rectangular signal");out.full=true;
}
inline void physical_output(void* user,const NumericPortFrameView& frame){auto& out=*static_cast<PhysicalObservation*>(user);if(frame.identity.node!=4&&frame.identity.node!=6)return;
 check(frame.status==Status::ok&&frame.frame.stamp.available,"physical real frame available");const auto& view=std::get<NumericView>(frame.frame.payload);check(validate_view(frame.frame,limits)==Status::ok,"physical real frame validates");
 if(frame.identity.node==4&&frame.identity.port==2){
  physical_dc(frame,view,out);
  return;
 }
 if(frame.identity.port!=0)return;
 check(view.contract->clock.sample_rate==out.fs&&view.contract->clock.tick_seconds==Ratio(1,out.fs),"real FFT/Mel sample clock");
 if(frame.identity.node==4)physical_fft(frame,view,out);else physical_mel(view,out);
}
inline NumericProcessingGraph physical_graph(std::size_t fs,std::size_t n){ auto g=oracle_graph();geometry(g,fs,n,317);std::erase_if(g.nodes,[](const auto& node){return node.id!=1&&node.id!=2&&node.id!=6&&node.id!=10&&node.id!=11;});
 node(g,1).kind="NetworkInput";node(g,1).parameters=EndpointProcessingParameters{{{"sample_rate",NumericLiteral{std::uint64_t{fs}}}}};
 g.edges={{1,2,0,0}};core_regression::append_spectrum(g,2,3,4,n,std::uint32_t(fs));
 node(g,6).inputs[0].contract=node(g,4).outputs[0].contract;
 g.edges.insert(g.edges.end(),{{4,6,0,0},{4,10,0,0},{6,11,0,0}});
 g.configuration_bindings={{4,10,ConfigurationRole::FrequencyGrid,ConfigurationRole::FrequencyGrid},{6,11,ConfigurationRole::FrequencyGrid,ConfigurationRole::FrequencyGrid}};
 check(has_configuration_binding(g,10,ConfigurationRole::FrequencyGrid)&&has_configuration_binding(g,11,ConfigurationRole::FrequencyGrid),"matrix views explicit frequency association");
 return g;
}
inline void physical_feed(GraphExecutor& e,Feed& feed,PhysicalObservation& out,std::size_t n,std::size_t fs){ for(std::size_t sent=0;sent<n+fs/30;){const auto count=std::min<std::size_t>(317,n+fs/30-sent);auto frame=feed.frame(count);feed.samples.fill(.25f);const auto before=allocations;
  check(e.process_numeric_ports(1,frame,{},{physical_output,nullptr,nullptr,&out})==Status::ok&&allocations==before,"physical FFT/Mel matrix noalloc");sent+=count;}
}
inline void physical_grid_case(std::size_t fs,std::size_t n){auto g=physical_graph(fs,n); GraphExecutor e(profile());graph_core::PreparedExecution pending;prepare(e,g,pending);check(e.apply(std::move(pending))==Status::ok,"physical matrix Apply");Feed feed(g);PhysicalObservation out{fs,n};
 physical_feed(e,feed,out,n,fs); check(out.fft>0&&out.fft==out.mel&&out.full,"physical matrix real FFT and Mel both observed");}
inline void physical_grid_matrix(){for(std::size_t fs:{44100u,48000u,96000u})for(std::size_t n:{short_fft_size,std::size_t(fft_size)})physical_grid_case(fs,n); std::printf("actual FFT/Mel grids Fs44100/48000/96000 x N%zu/%zu explicit bindings/noalloc PASS\n",short_fft_size,std::size_t(fft_size));
}
struct StereoObservation {std::array<std::array<std::int64_t,128>,2> ends{};std::array<unsigned,2> count{};unsigned mixed=0;};
inline void stereo_mixed(const NumericPortFrameView& frame,float dc,StereoObservation& out){if(frame.frame.stamp.timestamp_ticks>=std::int64_t(fft_size)){check(std::abs(dc-3.f)<1e-5,"mixed PCM mixed-window rectangular FFT analytical DC3");++out.mixed;}
}
inline void stereo_dc(const NumericPortFrameView& frame,const NumericView& view,StereoObservation& out,unsigned lane){
 float dc=0;check(load_element(view,{0,0,0},dc)==Status::ok,"stereo DC access");
 if(frame.identity.node==4)stereo_mixed(frame,dc,out);
 else if(frame.frame.stamp.timestamp_ticks>=std::int64_t(short_fft_size))check(std::abs(dc-(lane?4.f:2.f))<1e-5,"separate short FFT preserves distinct lane DC");
}
inline void stereo_output(void* user,const NumericPortFrameView& frame){auto& out=*static_cast<StereoObservation*>(user);if(frame.identity.node!=104&&frame.identity.node!=404&&frame.identity.node!=4)return;
 check(frame.status==Status::ok&&frame.frame.stamp.available,"stereo numerical real FFT");
 const auto& view=std::get<NumericView>(frame.frame.payload);
 const unsigned lane=frame.identity.node==104?0:1;
 if(frame.identity.port==2){
  stereo_dc(frame,view,out,lane);
  return;
 }
 if(frame.identity.node==4 || frame.identity.port!=0)return;
 check(out.count[lane]<128&&view.actual[0]==short_fft_size/2,"paired short FFT observation bound");out.ends[lane][out.count[lane]++]=frame.frame.stamp.timestamp_ticks;
}
inline void stereo_branch(NumericProcessingGraph& g,std::size_t aperture,NodeId offset,NodeId from,PortId port){auto branch=oracle_graph();geometry(branch,48000,aperture,317);
  auto copy=node(branch,2);copy.id+=offset;g.nodes.push_back(std::move(copy));
  g.edges.push_back({from,2+offset,port,0});core_regression::append_spectrum(g,2+offset,3+offset,4+offset,aperture,48000);}
inline void stereo_send_lane(GraphExecutor& e,Feed& feed,StereoObservation& out,PortId lane,std::int64_t begin,std::size_t count){auto frame=feed.frame(count);feed.samples.fill(lane?4.f:2.f);frame.stamp.has_sample_interval=true;frame.stamp.sample_begin=begin;frame.stamp.sample_count=count;frame.stamp.timestamp_ticks=begin+std::int64_t(count)-1;
   const auto before=allocations;check(e.process_numeric_ports(1,lane,frame,{},{stereo_output,nullptr,nullptr,&out})==Status::ok&&allocations==before,"paired/mixed windows irregular packets noalloc");}
inline void stereo_feed(GraphExecutor& e,Feed& feed,StereoObservation& out){ std::int64_t begin=0;unsigned packet=0;
 while(begin<8192){const auto count=std::min<std::size_t>(packet++%2?193:127,8192-begin);
  for(PortId lane=0;lane<2;++lane)stereo_send_lane(e,feed,out,lane,begin,count);
  begin+=std::int64_t(count);
 }
}
inline void stereo_windows_and_mix(){auto g=aligned_fixture(2);
 stereo_branch(g,fft_size,0,20,0);stereo_branch(g,short_fft_size,100,1,0);stereo_branch(g,short_fft_size,400,1,1);
 GraphExecutor e(aligned_output_profile());graph_core::PreparedExecution pending;prepare(e,g,pending);check(e.apply(std::move(pending))==Status::ok,"paired/mixed windows Apply");Feed feed(g);StereoObservation out;
 stereo_feed(e,feed,out);
 check(out.count[0]>0&&out.count[0]==out.count[1]&&out.mixed>0,"separate and mixed windows emitted");
 for(unsigned i=0;i<out.count[0];++i)check(out.ends[0][i]==out.ends[1][i],"each paired short FFT has identical source window end");
 std::puts("stereo distinct DC2/DC4 short FFT identical ends/mixed window analytical DC3/irregular/noalloc PASS");
}
}
