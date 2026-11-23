#pragma once
#include <core_app/numeric_default_graph.h>
#include <dataflow_runtime/runtime.h>
#include <dsp_kernels/dsp.h>
#include <array>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <new>
namespace canonical_test {
using namespace domain;using namespace signal_contracts;using namespace dataflow_runtime;
inline std::size_t allocations=0;
inline thread_local std::size_t* maximum_allocation=nullptr;
inline constexpr auto fft_size=std::min<std::uint32_t>(4096,dsp_kernels::max_fft_samples);
inline void check(bool value,const char* why){if(!value){std::fprintf(stderr,"FAIL %s\n",why);std::exit(1);}}
inline constexpr FrameLimits limits{8,32768,262144,16384,256,8192};
// Retained numerical oracles below explicitly use 60 Hz; the product default remains 120 Hz.
inline NumericProcessingGraph oracle_graph(){auto g=numeric_test_graph(fft_size);g.execution_interval={1,60};return g;}
// Two branches plus six auxiliary constants fit40nodes. Converter support
// adds its8192-byte reference stack reservation to the65536-byte graph budget.
// Owned graph DTOs include explicit window arrays and share the plan budget.
inline NumericRuntimeProfile profile(){
 constexpr std::size_t plan_budget=1048576;
 return {{40,64,8,16,256,plan_budget,limits},{{plan_budget,4*plan_budget,plan_budget,73728},0,8*plan_budget},{32768,8,262144,262144,262144},{true,true,true}};
}
inline ConfiguredProcessingNode& node(NumericProcessingGraph& g,NodeId id){auto it=std::find_if(g.nodes.begin(),g.nodes.end(),[&](const auto& n){return n.id==id;});check(it!=g.nodes.end(),"missing node");return *it;}
inline NumericContract adjusted_geometry(NumericContract contract,std::size_t rate,std::size_t window,std::size_t block){
 contract.clock={"local",{1,std::uint64_t(rate)},std::uint32_t(rate)};
 if(contract.semantic==Semantic::PCM)contract.shape.extents[0]={0,block};
 if(contract.semantic==Semantic::Window || contract.semantic==Semantic::Windowed)contract.shape.extents[0]={window,window};
 if(contract.shape.rank==Rank::Vector && contract.shape.axes[0]==Axis::Bin){
  const bool complex_plane=contract.quantity==Quantity::SpectrumReal || contract.quantity==Quantity::SpectrumImaginary;
  const auto count=window/2+unsigned(complex_plane);contract.shape.extents[0]={count,count};
  if(!complex_plane){contract.coordinates[0].step={std::int64_t(rate),std::uint64_t(window)};contract.coordinates[0].origin=contract.coordinates[0].step;}
 }
 return contract;
}
inline void source_geometry(ConfiguredProcessingNode& source_node,std::size_t rate){
 auto& source=std::get<EndpointProcessingParameters>(source_node.parameters).values;bool has_rate=false;
 for(auto& value:source){
  if(value.key=="sample_rate"){value.value=NumericLiteral{std::uint64_t(rate)};has_rate=true;}
  if(value.key=="maximum_hz")value.value=NumericLiteral{double(rate)*.3};
 }
 if(!has_rate)source.push_back({"sample_rate",NumericLiteral{std::uint64_t(rate)}});
}
template<class Field> inline void transform_geometry_field(Field& field,bool window_node,std::size_t rate,std::size_t window) {
 if(field.key=="size" && window_node)field.value=NumericLiteral{std::uint64_t(window)};
 if(field.key=="fft_size" && !window_node)field.value=NumericLiteral{std::uint64_t(window)};
 if(field.key=="sample_rate" && !window_node)field.value=NumericLiteral{std::uint64_t(rate)};
 if(field.key=="bin_hz" && !window_node)field.value=NumericLiteral{double(rate)/double(window)};
}
inline void transform_geometry(ConfiguredProcessingNode& configured,std::size_t rate,std::size_t window){
  if(configured.kind!="Window" && configured.kind!="WindowFunction" && configured.kind!="RealFourier" &&
     configured.kind!="AmplitudePhase" && configured.kind!="BarkWeighting" && configured.kind!="Mel")return;
  auto& values=std::get<TransformProcessingParameters>(configured.parameters).values;
  for(auto& field:values)transform_geometry_field(field,configured.kind=="Window" || configured.kind=="WindowFunction",rate,window);

}
inline NumericContract fixture_port_geometry(const ConfiguredProcessingNode& configured,const ProcessingPort& port,std::size_t rate,std::size_t window,std::size_t block){
 auto contract=adjusted_geometry(std::get<NumericContract>(port.contract.view()),rate,window,block);
 const bool window_output=port.direction==PortDirection::Output && (configured.kind=="Window" || configured.kind=="WindowFunction");
 const bool fixed_array=contract.shape.rank==Rank::Vector && contract.shape.axes[0]==Axis::Declared && contract.shape.extents[0].minimum==contract.shape.extents[0].maximum;
 if(contract.shape.rank==Rank::Vector && (fixed_array || window_output || configured.kind=="ArrayMultiply" || ((configured.kind=="RealFourier" || configured.kind=="Fourier") && port.direction==PortDirection::Input)))contract.shape.extents[0]={window,window};
 return contract;
}
inline void fixture_node_geometry(ConfiguredProcessingNode& configured,std::size_t rate,std::size_t window,std::size_t block){
 for(auto* ports:{&configured.inputs,&configured.outputs})for(auto& port:*ports){
  const auto contract=fixture_port_geometry(configured,port,rate,window,block);
  check(own_processing_contract(contract,limits,65536,port.contract)==Status::ok,"own adjusted contract");
 }
}
inline void bind_fixture_geometry(NumericProcessingGraph& graph,std::size_t rate,std::size_t window){
 NumericProcessingGraph evaluated,executable;
 const auto binding=resolve_numeric_parameter_bindings(graph,profile().admission,evaluated,executable);
 if(!binding)std::fprintf(stderr,"fixture geometry Fs=%zu N=%zu error=%u node=%d port=%u\n",rate,window,unsigned(binding.error),binding.node,unsigned(binding.port));
 check(bool(binding),"derive explicit fixture geometry");
 graph=std::move(evaluated);
}
inline void geometry(NumericProcessingGraph& graph,std::size_t rate,std::size_t window,std::size_t block){
 for(auto& configured:graph.nodes)fixture_node_geometry(configured,rate,window,block);
 for(auto& configured:graph.nodes)transform_geometry(configured,rate,window);
 source_geometry(node(graph,1),rate);
 bind_fixture_geometry(graph,rate,window);
}
struct Feed {
 NumericContract contract;std::array<float,317> samples{};std::array<PlaneLayout,1> planes{{{0,{4,0}}}};std::uint64_t sent=0,sequence=0,epoch=17;
 explicit Feed(const NumericProcessingGraph& g):contract(std::get<NumericContract>(g.nodes[0].outputs[0].contract.view())){}
 float sample(std::size_t index) const {
  double value=.15*std::sin(6.283185307179586*(sent+index)*512/contract.clock.sample_rate);
  for(std::size_t tone=0;tone<6;++tone){
   const auto hz=64*(tone+1);const auto phase=6.283185307179586*(sent+index)*hz/contract.clock.sample_rate;
   const auto amplitude=.003+.001*std::sin(double(sequence)*.07+tone);value+=amplitude*std::sin(phase);
  }
  return float(value);
 }
 FrameStamp next_stamp(std::size_t count){
  FrameStamp stamp;stamp.sequence=++sequence;stamp.source_sequence=sequence;stamp.producer_epoch=epoch;stamp.generation=4;
  stamp.timestamp_ticks=std::int64_t(sent);stamp.stream_id="canonical.audit";sent+=count;return stamp;
 }
 DataFrameView frame(std::size_t count){
  for(std::size_t index=0;index<count;++index)samples[index]=sample(index);
  const auto stamp=next_stamp(count);
  return {stamp,NumericView{&contract,std::as_bytes(std::span(samples)),planes,{count,1},{},{}}};
 }
 void process(GraphExecutor& e,std::size_t count,NumericRuntimeCallbacks callbacks={}){auto f=frame(count);const auto before=allocations;check(e.process_numeric_ports(1,f,{1,1},callbacks)==Status::ok,"source process");check(allocations==before,"hot path allocation");}
};
inline void print_contract(const NumericContract& contract){
 std::fprintf(stderr,"semantic=%d dtype=%d norm=%d clock=%.*s %lld/%llu rate=%u channels=",int(contract.semantic),int(contract.dtype),int(contract.representation.normalization),int(contract.clock.domain.size()),contract.clock.domain.data(),(long long)contract.clock.tick_seconds.numerator,(unsigned long long)contract.clock.tick_seconds.denominator,contract.clock.sample_rate);
 for(auto channel:contract.channel_order)std::fprintf(stderr,"%u,",channel);
 std::fprintf(stderr,"\n");
}
inline void print_invalid_node(const ConfiguredProcessingNode& configured,const ProcessingAdmissionLimits& admission){
 ResolvedProcessingNode resolved;const auto diagnostic=resolve_processing_node(configured,admission,resolved);
 if(diagnostic)return;
 std::fprintf(stderr,"node=%d kind=%s error=%d port=%u\n",configured.id,configured.kind.c_str(),int(diagnostic.error),unsigned(diagnostic.port));
 for(auto* ports:{&configured.inputs,&configured.outputs})for(const auto& port:*ports){
  const auto contract=port.contract.view();
  if(const auto* numeric=std::get_if<NumericContract>(&contract))print_contract(*numeric);
 }
}
inline void prepare(GraphExecutor& executor,const NumericProcessingGraph& graph,graph_core::PreparedExecution& output){
 const auto runtime_profile=profile();const auto status=executor.prepare_numeric(graph,{runtime_profile.admission,runtime_profile.resources},output);
 if(status!=Status::ok){
  std::fprintf(stderr,"prepare status=%d nodes=%zu edges=%zu\n",int(status),graph.nodes.size(),graph.edges.size());
  std::size_t owned=0;const auto footprint=processing_graph_owned_bytes(graph,runtime_profile.admission,owned);
  std::fprintf(stderr,"graph ownership status=%u bytes=%zu limit=%zu\n",unsigned(footprint),owned,runtime_profile.admission.max_owned_metadata_bytes);
  NumericProcessingGraph evaluated,executable;const auto binding=resolve_numeric_parameter_bindings(graph,runtime_profile.admission,evaluated,executable);
  std::fprintf(stderr,"bindings error=%u node=%d port=%u\n",unsigned(binding.error),binding.node,unsigned(binding.port));
  for(const auto& configured:graph.nodes)print_invalid_node(configured,runtime_profile.admission);
 }
 check(status==Status::ok&&bool(output),"prepare");
}
inline Status restart(GraphExecutor& e,const NumericProcessingGraph& g){graph_core::PreparedExecution pending;prepare(e,g,pending);return e.apply(std::move(pending));}
inline std::size_t rows(const GraphExecutor& e,NodeId id=7){DataFrameView f;std::uint64_t filled=0;check(e.plan()->history(id,0,*e.context(),f,&filled)==Status::ok,"history query");return std::size_t(filled);}
}
void* operator new(std::size_t n){
 ++canonical_test::allocations;
 if(auto* maximum=canonical_test::maximum_allocation)*maximum=std::max(*maximum,n);
 auto* p=std::malloc(n?n:1);if(!p)std::abort();return p;
}
void* operator new[](std::size_t n){return ::operator new(n);}
void operator delete(void* p)noexcept{std::free(p);}void operator delete[](void* p)noexcept{std::free(p);}
void operator delete(void* p,std::size_t)noexcept{std::free(p);}void operator delete[](void* p,std::size_t)noexcept{std::free(p);}



