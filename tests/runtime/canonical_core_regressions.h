#pragma once
#include <dsp_kernels/dsp.h>
#include "canonical_runtime_test_fixture.h"
#include "numeric_fourier_fixture.h"
#include <limits>
#include <bit>
namespace core_regression {
using namespace canonical_test;
inline OwnedProcessingContract own(const NumericContract& c){OwnedProcessingContract o;check(own_processing_contract(c,limits,65536,o)==Status::ok,"regression contract ownership");return o;}
inline void append_spectrum(NumericProcessingGraph& graph,NodeId input,NodeId fourier_id,NodeId amplitude_id,
                            std::size_t size,std::uint32_t rate){
 const auto contract=std::get<NumericContract>(node(graph,input).outputs[0].contract.view());
 auto fourier=numeric_test_builders::real_fourier(fourier_id,contract,size,profile().admission,check);
 auto amplitude=numeric_test_builders::amplitude_phase(amplitude_id,fourier,size,rate,NumericArray{std::vector<float>(size,1.f)},check);
 graph.nodes.push_back(std::move(fourier));graph.nodes.push_back(std::move(amplitude));
 graph.edges.insert(graph.edges.end(),{{input,fourier_id,0,0},{fourier_id,amplitude_id,0,0},{fourier_id,amplitude_id,1,1}});
}
inline NumericProcessingGraph short_window(std::size_t rate=48000,std::size_t size=1024,std::size_t block=4096){auto g=oracle_graph();std::erase_if(g.nodes,[](const auto& n){return n.id>2;});g.configuration_bindings.clear();g.edges={{1,2,0,0}};geometry(g,rate,size,block);return g;}
struct Collected {
 NodeId target=2;std::size_t count=0,width=0;Status last=Status::ok;bool available=true;
 std::array<std::int64_t,128> ticks{};std::array<bool,128> discontinuities{};
 std::vector<float> data=std::vector<float>(128*2048);
};
inline void copy_collected_samples(const NumericView& v,Collected& out){
 for(std::size_t p=0;p<v.planes.size();++p)for(std::size_t j=0;j<v.actual[0];++j)check(load_element(v,{p,j,0},out.data[out.count*2048+p*v.actual[0]+j])==Status::ok,"observe numeric output");
}
inline void collect(void* user,const NumericPortFrameView& f){auto& out=*static_cast<Collected*>(user);if(f.identity.node!=out.target || f.identity.port!=0)return;
 out.last=f.status;out.available=f.frame.stamp.available;if(f.status!=Status::ok)return;
 const auto& v=std::get<NumericView>(f.frame.payload);out.width=v.actual[0]*v.planes.size();check(out.width<=2048&&out.count<128,"bounded regression observations");
 out.ticks[out.count]=f.frame.stamp.timestamp_ticks;out.discontinuities[out.count]=f.frame.stamp.discontinuity;
 copy_collected_samples(v,out);++out.count;
}
struct Pcm {
 NumericContract contract;std::vector<float> data;std::array<PlaneLayout,1> planes;std::uint64_t offset=0,sequence=0;
 explicit Pcm(const NumericProcessingGraph& g):contract(std::get<NumericContract>(g.nodes.front().outputs[0].contract.view())),data(contract.shape.extents[0].maximum){planes={PlaneLayout{0,{4,0}}};}
 float sample(std::size_t p,std::size_t i,float constant)const {
  double value=constant;
  if(std::isnan(constant)){value=0;for(unsigned tone=0;tone<7;++tone)value+=.025*std::sin(6.283185307179586*(offset+i)*(73+tone*137+p*31)/contract.clock.sample_rate);}
  return float(value);
 }
 void fill(std::size_t n,float constant){
  const auto maximum=std::size_t(contract.shape.extents[0].maximum);
  for(std::size_t p=0;p<1;++p)for(std::size_t i=0;i<n;++i)data[p*maximum+i]=sample(p,i,constant);
 }
 FrameStamp next_stamp(std::size_t n){
  FrameStamp stamp;stamp.sequence=stamp.source_sequence=++sequence;stamp.producer_epoch=17;stamp.generation=4;stamp.timestamp_ticks=std::int64_t(offset);offset+=n;
  return stamp;
 }
 Status send(GraphExecutor& e,std::size_t n,Collected& c,float constant=std::numeric_limits<float>::quiet_NaN()){
  const auto maximum=std::size_t(contract.shape.extents[0].maximum);
  check(n<=maximum,"PCM fixture packet exceeds allocated contract capacity");
  fill(n,constant);const auto stamp=next_stamp(n);
  const auto before=allocations;const auto status=e.process_numeric_ports(1,{stamp,NumericView{&contract,std::as_bytes(std::span(data)),planes,{n,1},{},{}}},{},{collect,nullptr,nullptr,&c});
  check(allocations==before,"new regression hot allocation");return status;
 }
};
inline Collected partition(std::size_t partition_size,bool random=false){auto g=short_window(44101,512);g.execution_interval={1,37};GraphExecutor e(profile());graph_core::PreparedExecution prepared;prepare(e,g,prepared);check(e.apply(std::move(prepared))==Status::ok&&e.running(),"Apply auto-runs partition");Pcm pcm(g);Collected c;std::uint32_t seed=123;
 while(pcm.offset<44101){c.count=0;seed=seed*1664525+1013904223;const auto size=random?1+seed%4096:partition_size;check(pcm.send(e,std::min<std::size_t>(size,44101-pcm.offset),c)==Status::ok,"partition processing");}
 check(c.count==1,"one accumulation per input packet");return c;
}
inline void compare_partition(const Collected& got,const Collected& expected,bool random){
 if(!random)check(got.count==expected.count&&got.width==expected.width,"partition count/shape");
 for(std::size_t row=0;row<got.count;++row){
  for(std::size_t j=0;j<got.width;++j)check(got.data[row*2048+j]==expected.data[row*2048+j],random?"random partition PCM":"partition fixed-vector PCM equivalence");
 }
}
inline void partition_equivalence(){
 const auto expected=partition(4096);
 for(auto size:{std::size_t{1},std::size_t{256}})compare_partition(partition(size),expected,false);
 compare_partition(partition(0,true),expected,true);
}
inline void reject_low_interval(){ auto low=short_window();node(low,1).kind="NetworkInput";node(low,1).parameters=EndpointProcessingParameters{{{"sample_rate",NumericLiteral{std::uint64_t{30}}}}};geometry(low,30,1024,4096);std::array<std::size_t,64> workspace{};ProcessingGraphAdmission admission;const auto p=profile();const auto rejected=admit_processing_graph(low,p.admission,PreparedGraph::numeric_capabilities(p),workspace,admission);check(bool(rejected),"generic accumulator does not depend on the graph interval or sample rate");
}
struct GapScenario {
 NumericProcessingGraph g=short_window();GraphExecutor e{profile()};graph_core::PreparedExecution prepared;Pcm pcm{g};Collected c;
 void start(){prepare(e,g,prepared);check(e.apply(std::move(prepared))==Status::ok,"gap initial Apply");}
 void gap(){ check(pcm.send(e,256,c,.5f)==Status::ok&&c.count==1,"first partial packet is accumulated");
 FrameStamp absent;absent.sequence=0;absent.producer_epoch=17;absent.generation=4;absent.available=false;
 auto missing=NumericView{&pcm.contract,{},pcm.planes,{0,1},{},{}};check(e.process_numeric_ports(1,{absent,missing},{},{collect,nullptr,nullptr,&c})==Status::ok&&!c.available,"unavailable direct source");
 check(pcm.send(e,800,c,-.25f)==Status::ok&&c.count==2,"gap recovery schedule");
 for(std::size_t p=0;p<1;++p)for(std::size_t j=0;j<1024;++j)check(c.data[2048+p*1024+j]==(j<224?0.f:-.25f),"unavailable source clears the retained accumulator payload");
}
 void bypass(){ node(g,2).enabled=false;const auto p=profile();check(e.prepare_numeric(g,{p.admission,p.resources},prepared)!=Status::ok&&e.running(),"generic accumulator has no bypass and active plan is retained");
}
 void resume(){ node(g,2).enabled=true;prepare(e,g,prepared);check(e.apply(std::move(prepared))==Status::ok,"window resume Apply");check(pcm.send(e,800,c,-.125f)==Status::ok&&c.count==3,"resume schedule");for(std::size_t p=0;p<1;++p)for(std::size_t j=0;j<1024;++j)check(c.data[4096+p*1024+j]==(j<224?-.25f:-.125f),"resume excludes bypass PCM");
}
 void invalid_intervals(){ for(const Ratio bad:{Ratio{0,1},Ratio{1,0},Ratio{2,120},Ratio{1,1001},Ratio{61,1}}){auto invalid=g;invalid.execution_interval=bad;check(e.prepare_numeric(invalid,{profile().admission,profile().resources},prepared)!=Status::ok&&e.running(),"invalid interval cannot replace active graph");}
}
};
inline void interval_partition_gap_bypass(){partition_equivalence();GapScenario scenario;scenario.start();scenario.gap();scenario.bypass();scenario.resume();scenario.invalid_intervals();reject_low_interval();}
inline ConfiguredProcessingNode regression_source(NumericProcessingGraph& base,const NumericContract& input){
 auto source=node(base,1);source.kind="NetworkInput";source.parameters=EndpointProcessingParameters{};source.outputs[0].contract=own(input);return source;
}
inline ConfiguredProcessingNode regression_transform(NumericProcessingGraph& base,const char* kind,const NumericContract& input,const NumericContract& output,NodeId id){
 auto transform=node(base,15);transform.id=id;transform.kind=kind;transform.parameters=TransformProcessingParameters{};
 transform.inputs[0].contract=own(input);transform.outputs[0].contract=own(output);return transform;
}
inline NumericProcessingGraph transform_graph(const char* kind,NumericContract input,NumericContract output,NodeId id=5){
 auto base=oracle_graph();NumericProcessingGraph g;g.graph_id="transform.regression";
 auto source=regression_source(base,input);auto transform=regression_transform(base,kind,input,output,id);
 g.nodes={source,transform};g.edges={{1,id,0,0}};return g;
}
inline NumericProcessingGraph extreme_mixer_graph(const NumericContract& mono){ auto g=transform_graph("Mixer",mono,mono);auto second=node(g,1);second.id=13;g.nodes.push_back(second);g.edges.push_back({13,5,0,1});
 auto& mixer=node(g,5);mixer.inputs.push_back({1,PortDirection::Input,own(mono)});mixer.parameters=MixerProcessingParameters{};g.configuration_bindings.push_back({16,5});
 ConfiguredProcessingNode clock;clock.id=16;clock.kind="SampleClock";clock.parameters=SampleClockProcessingParameters{};g.nodes.push_back(clock);g.execution_interval={1,60};
 return g;
}
inline NumericContract mixer_metadata_drift(NumericContract c,int mutation){
 if(mutation==0)c.clock.sample_rate=44100;
 if(mutation==1)c.dtype=DType::Float64;
 if(mutation==2)c.coordinates[0].step={1,1};
 if(mutation==3)c.coordinates[0].mode=CoordinateMode::ExplicitFloat64LE;
 return c;
}
inline void reject_mixer_metadata(const NumericProcessingGraph& g,const NumericContract& mono){
 for(int mutation=0;mutation<4;++mutation){auto bad=g;node(bad,5).outputs[0].contract=own(mixer_metadata_drift(mono,mutation));ResolvedProcessingNode resolved;check(!resolve_processing_node(node(bad,5),profile().admission,resolved),"Mixer real metadata drift rejected");}
}
inline void check_extreme_payload(const Collected& c){for(std::size_t j=0;j<256;++j)check(c.data[j]==std::numeric_limits<float>::max(),"Mean/RMS FLT_MAX oracle");}
inline void extreme_mixer_mode(NumericProcessingGraph& g,const NumericContract& mono,MixerMode mode,std::span<const float> data,const PlaneLayout& plane){std::get<MixerProcessingParameters>(node(g,5).parameters).mode=mode;
  auto settings=profile();settings.max_windows_per_ingress=1;
  GraphExecutor e(settings);graph_core::PreparedExecution prepared;prepare(e,g,prepared);check(e.apply(std::move(prepared))==Status::ok,"extreme Mixer Apply");Collected c;c.target=5;FrameStamp stamp;stamp.sequence=stamp.source_sequence=1;stamp.sample_count=800;stamp.has_sample_interval=true;
  const auto before=allocations;auto frame=DataFrameView{stamp,NumericView{&mono,std::as_bytes(std::span(data)),std::span(&plane,1),{256,1},{},{}}};
  check(e.process_numeric_ports(1,frame,{},{collect,nullptr,nullptr,&c})==Status::ok&&e.process_numeric_ports(13,frame,{},{collect,nullptr,nullptr,&c})==Status::ok&&c.count==0,"Mixer inputs queue without hidden output clock");
  check(e.process_clock(16,stamp,{},{collect,nullptr,nullptr,&c})==Status::ok&&c.count==1&&allocations==before,"clocked extreme Mixer success/noalloc");check_extreme_payload(c);
 }
struct GainBypassScenario {
 NumericProcessingGraph identity;GraphExecutor e{profile()};graph_core::PreparedExecution prepared;
 std::array<float,256> values;PlaneLayout layout{0,{4,0}};FrameStamp stamp;Collected c;DataFrameView frame;
 void prepare_identity(const NumericContract& mono){ identity=transform_graph("SpectrumGain",mono,mono);node(identity,5).parameters=TransformProcessingParameters{{{"gain",NumericLiteral{2.}}}};node(identity,5).enabled=false;prepare(e,identity,prepared);check(e.apply(std::move(prepared))==Status::ok,"identity bypass Apply");values.fill(3);stamp.sequence=1;c.target=5;
}
 void disabled(const NumericContract& mono){ frame=DataFrameView{stamp,NumericView{&mono,std::as_bytes(std::span(values)),std::span(&layout,1),{256,1},{},{}}};check(e.process_numeric_ports(1,frame,{},{collect,nullptr,nullptr,&c})==Status::ok&&c.data[0]==3,"same-contract bypass forwards instead of computes/mutes");
}
 void enabled(){ node(identity,5).enabled=true;prepare(e,identity,prepared);check(e.apply(std::move(prepared))==Status::ok,"gain resume");frame.stamp.sequence=2;check(e.process_numeric_ports(1,frame,{},{collect,nullptr,nullptr,&c})==Status::ok&&c.data[2048]==6,"active Gain computes");
}
 void add_sink(NumericProcessingGraph& base,const NumericContract& mono){ auto sink=node(base,8);sink.id=8;sink.kind="NetworkOutput";sink.inputs[0].contract=own(mono);sink.outputs.clear();identity.nodes.push_back(sink);identity.edges.push_back({5,8,0,0});prepare(e,identity,prepared);check(e.apply(std::move(prepared))==Status::ok,"downstream error sink Apply");
}
 void overflow(){ values.fill(std::numeric_limits<float>::max());frame.stamp.sequence=3;c.target=8;check(e.process_numeric_ports(1,frame,{},{nullptr,collect,nullptr,&c})==Status::overflow&&c.last==Status::unavailable&&!c.available,"executor retains transform error while downstream sink is unavailable");
}
};
inline void merge_metadata_extremes_and_bypass(){
 auto base=oracle_graph();geometry(base,48000,512,4096);const auto mono=std::get<NumericContract>(node(base,15).outputs[0].contract.view());
 auto g=extreme_mixer_graph(mono);reject_mixer_metadata(g,mono);
 std::array<float,256> data;data.fill(std::numeric_limits<float>::max());PlaneLayout plane{0,{4,0}};
 for(const auto mode:{MixerMode::WeightedMean,MixerMode::WeightedRMS})extreme_mixer_mode(g,mono,mode,data,plane);
 GainBypassScenario gain;gain.prepare_identity(mono);gain.disabled(mono);gain.enabled();gain.add_sink(base,mono);gain.overflow();
}
struct NormalizedPcmScenario {
 NumericProcessingGraph base;const std::array<std::uint32_t,1> channels{0};NumericContract pcm,integer,window;
 GraphExecutor e{profile()};graph_core::PreparedExecution prepared;std::array<std::int16_t,800> samples;
 std::array<PlaneLayout,1> planes{{{0,{2,0}}}};FrameStamp stamp;Collected c;bool dc_seen=false;
 static void observe(void* user,const NumericPortFrameView& frame){
  auto& self=*static_cast<NormalizedPcmScenario*>(user);collect(&self.c,frame);
  if(frame.identity.node!=4 || frame.identity.port!=2)return;
  float dc=0;check(load_element(std::get<NumericView>(frame.frame.payload),{0,0,0},dc)==Status::ok && std::abs(dc+1.f)<1e-6,"normalized negative PCM retains signed DC");
  self.dc_seen=true;
 }
 void geometry(){base=short_window(48000,512,800);pcm=std::get<NumericContract>(node(base,1).outputs[0].contract.view());pcm.channel_order=channels;pcm.clock.domain="local";integer=pcm;integer.dtype=DType::Int16;integer.representation.normalization=Normalization::SignedUnit;integer.representation.alignment=2;pcm.representation.normalization=Normalization::FloatUnit;pcm.unit=NumericUnit::NormalizedAmplitude;
}
 void contracts(){ node(base,1).kind="NetworkInput";node(base,1).parameters=EndpointProcessingParameters{};node(base,1).outputs[0].contract=own(integer);node(base,2).inputs[0].contract=own(pcm);window=std::get<NumericContract>(node(base,2).outputs[0].contract.view());window.channel_order=channels;window.clock.domain="local";window.representation.normalization=Normalization::FloatUnit;window.unit=pcm.unit;node(base,2).outputs[0].contract=own(window);
}
 void converter(){ ConfiguredProcessingNode converter;converter.id=16;converter.kind="Converter";ConversionPolicy policy;policy.scaling.mode=ScaleMode::PcmNormalize;converter.parameters=ConverterProcessingParameters{policy};converter.inputs={{0,PortDirection::Input,own(integer)}};converter.outputs={{0,PortDirection::Output,own(pcm)}};
 base.nodes.push_back(std::move(converter));}
 void fft(){base.edges={{1,16,0,0},{16,2,0,0}};append_spectrum(base,2,3,4,512,48000);
}
 void activate(){ prepare(e,base,prepared);check(e.apply(std::move(prepared))==Status::ok,"PcmNormalize native FFT pipeline");samples.fill(-32768);stamp.sequence=1;c.target=4;
}
 void process(){ check(e.process_numeric_ports(1,{stamp,NumericView{&integer,std::as_bytes(std::span(samples)),planes,{800,1},{},{}}},{},{observe,nullptr,nullptr,this})==Status::ok&&c.count==1&&dc_seen,"normalized PCM FFT emitted");
 for(std::size_t bin=0;bin<c.width;++bin)check(std::abs(c.data[bin])<1e-6,"normalized constant has no positive-frequency amplitude");
}
 void bypass(){ node(base,4).enabled=false;prepare(e,base,prepared);check(e.apply(std::move(prepared))==Status::ok,"different-contract FFT bypass");stamp.sequence=2;check(e.process_numeric_ports(1,{stamp,NumericView{&integer,std::as_bytes(std::span(samples)),planes,{800,1},{},{}}},{},{collect,nullptr,nullptr,&c})==Status::ok&&c.count==2,"disabled FFT emits typed spectrum");for(std::size_t i=0;i<c.width;++i)check(c.data[2048+i]==0,"different-contract typed spectrum zeros");
}
};
inline void normalized_pcm_fft(){NormalizedPcmScenario s;s.geometry();s.contracts();s.converter();s.fft();s.activate();s.process();s.bypass();}
struct MelCoordinateScenario {
 std::array<float,256> data;std::array<double,256> frequencies;PlaneLayout plane{0,{4,0}};
 Collected regular,explicit_result;
 void initialize(){
  for(std::size_t i=0;i<data.size();++i){data[i]=float(1+i%13)/17;frequencies[i]=double(i+1)*48000/512;}
  regular.target=explicit_result.target=5;
 }
 NumericProcessingGraph graph(const NumericContract& c,const NumericContract& output,unsigned mode)const {
  auto g=transform_graph("Mel",c,output);NumericArray declared;
  if(mode)for(const auto hz:frequencies)declared.values.push_back(float(hz));
  node(g,5).parameters=TransformProcessingParameters{{{"bands",NumericLiteral{std::uint64_t(output.shape.extents[0].maximum)}},{"sample_rate",NumericLiteral{std::uint64_t{48000}}},{"bin_hz",NumericLiteral{48000./512.}},{"first_bin",NumericLiteral{std::uint64_t{1}}},{"frequencies_hz",std::move(declared)}}};
  return g;
 }
 void run_mode(NumericContract c,const NumericContract& output,unsigned mode){
  if(mode)c.coordinates[0].mode=CoordinateMode::ExplicitFloat64LE;
  auto g=graph(c,output,mode);GraphExecutor e(profile());graph_core::PreparedExecution pending;
  prepare(e,g,pending);check(e.apply(std::move(pending))==Status::ok,"Mel coordinate mode Apply");
  FrameStamp stamp;stamp.sequence=1;
  NumericView view{&c,std::as_bytes(std::span(data)),std::span(&plane,1),{256,1},{},{}};
  if(mode)view.coordinates.axes[0]=std::as_bytes(std::span(frequencies));
  auto& result=mode?explicit_result:regular;
  check(e.process_numeric_ports(1,{stamp,view},{},{collect,nullptr,nullptr,&result})==Status::ok&&result.count==1,"Mel coordinate mode process");
 }
 static double boundary(std::size_t i,std::size_t bands){return 700*(std::pow(1+24000./700,double(i)/double(bands+1))-1);}
 double expected_band(std::size_t band,std::size_t bands)const {
  const auto left=boundary(band,bands),center=boundary(band+1,bands),right=boundary(band+2,bands);double expected=0;
  for(std::size_t i=0;i<data.size();++i)expected+=data[i]*std::max(0.,std::min((frequencies[i]-left)/(center-left),(right-frequencies[i])/(right-center)));
  return expected;
 }
 void compare()const {
  const auto bands=regular.width;
  for(std::size_t band=0;band<bands;++band){const auto expected=expected_band(band,bands);
   check(std::abs(regular.data[band]-expected)<1e-5*std::max(1.,expected)&&std::abs(explicit_result.data[band]-expected)<1e-5*std::max(1.,expected),"regular/explicit independent magnitude-Hz Mel oracle");
  }
 }
};
inline void mel_coordinate_equivalence(){
 auto defaults=oracle_graph();geometry(defaults,48000,512,4096);
 const auto input=std::get<NumericContract>(node(defaults,6).inputs[0].contract.view());
 const auto output=std::get<NumericContract>(node(defaults,6).outputs[0].contract.view());
 MelCoordinateScenario s;s.initialize();for(unsigned mode=0;mode<2;++mode)s.run_mode(input,output,mode);s.compare();
}
struct RetainedHistoryOracle {
 ClockContract clock;std::string clock_domain;std::array<float,100> values{};
 void capture(const NumericView& old){
  clock=old.contract->clock;clock_domain=clock.domain;
  for(std::size_t r=0;r<2;++r)for(std::size_t j=0;j<50;++j)check(load_element(old,{0,old.actual[0]-2+r,j},values[r*50+j])==Status::ok,"retained history oracle");
 }
 void compare(const NumericView& retained)const {
  check(retained.contract->clock.domain==clock_domain&&retained.contract->clock.tick_seconds==clock.tick_seconds&&retained.contract->clock.sample_rate==clock.sample_rate,"cadence does not falsify signal clock");
  for(std::size_t r=0;r<2;++r)for(std::size_t j=0;j<50;++j){float actual=0;check(load_element(retained,{0,retained.actual[0]-2+r,j},actual)==Status::ok&&actual==values[r*50+j],"interval Apply retains history values");}
 }
};
inline RetainedHistoryOracle history_oracle(GraphExecutor& e){
 DataFrameView before;check(e.plan()->history(7,0,*e.context(),before)==Status::ok,"history before interval change");
 RetainedHistoryOracle expected;expected.capture(std::get<NumericView>(before.payload));return expected;
}
inline void compare_retained_history(GraphExecutor& e,const RetainedHistoryOracle& expected){
 DataFrameView after;check(e.plan()->history(7,0,*e.context(),after)==Status::ok,"history after interval Apply");expected.compare(std::get<NumericView>(after.payload));
}
inline void verify_new_interval(GraphExecutor& e,Pcm& pcm,Collected& c){
 const auto count=c.count;check(pcm.send(e,800,c)==Status::ok&&c.count==count+1&&rows(e)==2,"graph interval does not gate an input packet");check(pcm.send(e,800,c)==Status::ok&&c.count==count+2&&rows(e)==3&&c.ticks[count+1]==2400,"new interval actual sample timestamp");
}
inline void interval_change_retains_history(){
 auto g=oracle_graph();geometry(g,48000,512,4096);GraphExecutor e(profile());graph_core::PreparedExecution pending;
 prepare(e,g,pending);check(e.apply(std::move(pending))==Status::ok,"cadence history Apply");Pcm pcm(g);Collected c;c.target=6;
 check(pcm.send(e,1600,c)==Status::ok&&rows(e)==1,"initial cadence rows");const auto expected=history_oracle(e);
 g.execution_interval={1,30};prepare(e,g,pending);check(e.apply(std::move(pending))==Status::ok&&rows(e)==1,"interval Apply keeps compatible History");
 compare_retained_history(e,expected);verify_new_interval(e,pcm,c);
}
inline void reject_expansion_bounds(){graph_core::PreparedExecution pending;
 auto bounded=profile();bounded.max_windows_per_ingress=1;GraphExecutor limited(bounded);auto g=short_window();check(limited.prepare_numeric(g,{bounded.admission,bounded.resources},pending)==Status::ok&&bool(pending),"generic Window emits once per ingress");
 bounded=profile();bounded.max_callback_deliveries_per_ingress=1;GraphExecutor callbacks(bounded);check(callbacks.prepare_numeric(g,{bounded.admission,bounded.resources},pending)==Status::ok&&bool(pending),"one accumulator callback fits the explicit callback budget");
}
inline void widen_clock(NumericProcessingGraph& g){ for(auto& n:g.nodes)for(auto* ports:{&n.inputs,&n.outputs})for(auto& port:*ports){auto c=std::get<NumericContract>(port.contract.view());c.clock.tick_seconds={INT64_MAX,1};port.contract=own(c);}
}
inline void wide_clock_and_expansion_bounds(){auto g=short_window();node(g,1).kind="NetworkInput";node(g,1).parameters=EndpointProcessingParameters{};
 widen_clock(g);
 GraphExecutor e(profile());graph_core::PreparedExecution pending;prepare(e,g,pending);check(e.apply(std::move(pending))==Status::ok,"wide physical clock Apply");Pcm pcm(g);Collected out;check(pcm.send(e,800,out,.1f)==Status::ok&&out.count==1&&out.ticks[0]==0,"wide clock product divide returns representable zero tick");
 reject_expansion_bounds();
}
inline void detached_initial(GraphExecutor& e,GraphExecutor& foreign,const NumericProcessingGraph& g,graph_core::PreparedExecution& pending,const NumericRuntimeProfile& p){auto empty=e.snapshot_preparation_base();check(e.prepare_numeric_detached(g,{p.admission,p.resources},empty,pending)==Status::ok,"detached empty Prepare");check(foreign.register_prepared(pending,empty)==Status::invalid_argument&&bool(pending),"foreign detached registration refused atomically");check(e.register_prepared(pending,empty)==Status::ok&&e.apply(std::move(pending))==Status::ok,"detached owner Apply");
}
inline void detached_refresh(GraphExecutor& e,NumericProcessingGraph& g,graph_core::PreparedExecution& pending,const NumericRuntimeProfile& p){
 Pcm pcm(g);Collected out;out.target=6;
 check(pcm.send(e,1600,out)==Status::ok,"detached base accumulation");
 const auto earlier=rows(e);
 {
  auto base=e.snapshot_preparation_base();node(g,9).enabled=false;
  check(e.prepare_numeric_detached(g,{p.admission,p.resources},base,pending)==Status::ok,"owning detached snapshot preparation");
  check(pcm.send(e,1600,out)==Status::ok,"processing continues after detached snapshot");
  check(e.register_prepared(pending,base)==Status::ok,"register the prepared candidate from the completed cold snapshot");
 }
 const auto latest=rows(e);
 check(latest>earlier,"live History advanced while the detached candidate used its earlier snapshot");
 const auto expected=history_oracle(e);
 check(e.apply(std::move(pending))==Status::ok,"detached Apply refreshes the stale candidate within the peak budget");
 check(rows(e)==latest,"detached Apply retains the latest compatible History count");
 compare_retained_history(e,expected);
}
inline void detached_stale(GraphExecutor& e,const NumericProcessingGraph& g,graph_core::PreparedExecution& pending,const NumericRuntimeProfile& p){ auto stale=e.snapshot_preparation_base();graph_core::PreparedExecution old;check(e.prepare_numeric_detached(g,{p.admission,p.resources},stale,old)==Status::ok,"stale candidate prepared");prepare(e,g,pending);check(e.apply(std::move(pending))==Status::ok,"intervening owner Apply");check(e.register_prepared(old,stale)==Status::would_block&&bool(old)&&e.running(),"stale detached base refused without consumption");
}
inline void detached_preparation_ownership(){auto g=oracle_graph();geometry(g,48000,fft_size,4096);GraphExecutor e(profile()),foreign(profile());graph_core::PreparedExecution pending;const auto p=profile();detached_initial(e,foreign,g,pending,p);detached_refresh(e,g,pending,p);detached_stale(e,g,pending,p);}
struct BurstObservation {
 std::size_t begin=0,count=0;float peak=0;
 float sample(std::int64_t index)const {
  static constexpr std::array<float,4> wave{.25f,0,-.25f,0};
  return index>=std::int64_t(begin)&&index<std::int64_t(begin+96)?wave[std::size_t(index)%4]:0.f;
 }
 double expected(std::int64_t window_begin)const {
  static constexpr std::array<int,4> cosine{1,0,-1,0},sine{0,1,0,-1};double re=0,im=0;
  for(std::size_t j=0;j<512;++j){const auto value=sample(window_begin+std::int64_t(j));re+=value*cosine[j%4];im-=value*sine[j%4];}
  return 2*std::hypot(re,im)/512.;
 }
 static void output(void* user,const NumericPortFrameView& event){
  if(event.identity.node!=4 || event.identity.port!=0)return;
  auto& self=*static_cast<BurstObservation*>(user);check(event.status==Status::ok&&event.frame.stamp.available,"burst FFT remains available");
  const auto& view=std::get<NumericView>(event.frame.payload);float value=0;
  check(load_element(view,{0,127,0},value)==Status::ok,"read12kHz bin from non-DC amplitude");
  check(event.frame.stamp.has_sample_interval&&event.frame.stamp.sample_count==512,"burst output declares exact512-sample aperture");
  check(std::abs(value-self.expected(event.frame.stamp.sample_begin))<1e-6,"burst every-window bin matches independent direct DFT");
  self.peak=std::max(self.peak,value);++self.count;
 }
};
struct BurstStream {
 const NumericContract& contract;BurstObservation& observation;std::size_t sent=0,sequence=0;std::array<float,256> samples{};std::array<PlaneLayout,1> planes{{{0,{4,0}}}};
 void send(GraphExecutor& executor,std::size_t count){
  for(std::size_t i=0;i<count;++i)samples[i]=observation.sample(std::int64_t(sent+i));
  FrameStamp stamp;stamp.sequence=stamp.source_sequence=++sequence;stamp.producer_epoch=1;stamp.generation=1;
  stamp.timestamp_ticks=stamp.sample_begin=std::int64_t(sent);stamp.sample_count=count;stamp.has_sample_interval=true;
  const DataFrameView frame{stamp,NumericView{&contract,std::as_bytes(std::span(samples)),planes,{count,1},{},{}}};
  const auto before=allocations;
  check(executor.process_numeric_ports(1,frame,{},{BurstObservation::output,nullptr,nullptr,&observation})==Status::ok&&allocations==before,"burst partition processing has no allocation");
  sent+=count;
 }
};
inline void burst_partition(std::size_t begin,std::size_t partition){
 auto graph=short_window(48000,512,256);graph.execution_interval={1,120};
 append_spectrum(graph,2,3,4,512,48000);
 GraphExecutor executor(profile());graph_core::PreparedExecution pending;prepare(executor,graph,pending);
 check(executor.apply(std::move(pending))==Status::ok,"burst explicit mono Window/FFT Apply");
 auto contract=std::get<NumericContract>(node(graph,1).outputs[0].contract.view());BurstObservation observation{begin};BurstStream stream{contract,observation};
 while(stream.sent<1600)stream.send(executor,std::min(partition,1600-stream.sent));
 check(observation.count==(1600+partition-1)/partition&&observation.peak>.02f,"2ms12kHz burst survives every source packet phase");
}
inline void short_high_frequency_burst(){
 for(const auto begin:{399u,401u,650u})for(const auto partition:{127u,256u})burst_partition(begin,partition);
}
inline void run(){short_high_frequency_burst();interval_partition_gap_bypass();merge_metadata_extremes_and_bypass();normalized_pcm_fft();mel_coordinate_equivalence();interval_change_retains_history();wide_clock_and_expansion_bounds();detached_preparation_ownership();}
}
