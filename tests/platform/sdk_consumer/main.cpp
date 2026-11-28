#include <embedded_support/synthetic_pipeline.h>
#include <graph_core/control_exchange.h>
#include <dataflow_runtime/runtime.h>
#include <dataflow_runtime/execution_capability.h>
#include <cstdio>
struct Clock final:graph_core::ControlClock {std::uint64_t now_ms() const noexcept override{return 1;}};
namespace frame=graph_core::frames;
struct Delivery {
 frame::Runtime* executor;bool delivered=false;frame::Status status=frame::Status::ok;
 static void output(void* context,const frame::PortFrame& output){
  auto& d=*static_cast<Delivery*>(context);if(output.kind!="NetworkOutput")return;
  const auto* value=std::get_if<frame::NumericView>(&output.frame.payload);
  d.delivered=value&&value->contract&&value->contract->semantic==frame::Semantic::PCM&&value->contract->dtype==frame::DType::Float32&&value->contract->representation.encoding==frame::StorageEncoding::FixedLittleEndian&&value->actual[0]==256&&value->planes.size()==1;
 }
 static void input(void* opaque,const frame::View& source){
  auto& d=*static_cast<Delivery*>(opaque);
  d.status=d.executor->process_frame(0,0,source,{1,1},{nullptr,output,nullptr,&d});
 }
};
int sdk_source_frames(dataflow_runtime::GraphExecutor& executor,const embedded_support::Profile& profile){
    embedded_support::SyntheticPipeline source;
    if(source.prepare_source(profile,"sdk-source")!=signal_contracts::Status::ok)return 3;
    Delivery delivery{&executor};
    source.tick_frame(Delivery::input,&delivery);
    if(delivery.status!=frame::Status::ok || !delivery.delivered)return 4;
    return 0;
}
int sdk_control_session(){
    Clock clock;graph_core::control_exchange::SessionConfig config;config.endpoint_authorized=true;config.device_identity="sdk-consumer";config.client_identity=1;
    graph_core::control_exchange::Session control(config,clock);
    return control.open(1)==graph_core::frames::Status::ok?0:5;
}
bool installed_execution_contract(){
    const auto capability=dataflow_runtime::execution_capability(domain::ProcessingOperation::History);
    return capability.work==dataflow_runtime::ExecutionClass::OrderedStream &&
        capability.read_side==dataflow_runtime::ExecutionReadSide::QuiescentExclusive &&
        dataflow_runtime::execution_parallel_compatible(capability,1) &&
        !dataflow_runtime::execution_parallel_compatible(capability,0);
}
bool sdk_profile_admitted(const embedded_support::Profile& profile) {
    const auto admission=embedded_support::admit(profile,10);
    if(admission.status==signal_contracts::Status::ok)return true;
    std::fprintf(stderr,"SDK admission refused: status=%d frame=%zu wire=%zu required=%llu allowed=%llu reserved=%zu\n",
        int(admission.status),admission.frame_bytes,admission.wire_bytes,(unsigned long long)admission.required_bytes_per_second,
        (unsigned long long)admission.allowed_bytes_per_second,admission.reserved_bytes);
    return false;
}
bool sdk_graph_running(dataflow_runtime::GraphExecutor& executor,const domain::NumericProcessingGraph& graph,
        const dataflow_runtime::NumericRuntimeProfile& runtime) {
    graph_core::PreparedExecution prepared;
    const graph_core::NumericRuntimeLimits limits{runtime.admission,runtime.resources};
    return executor.prepare_numeric(graph,limits,prepared)==signal_contracts::Status::ok &&
        executor.apply(std::move(prepared))==signal_contracts::Status::ok && executor.running();
}
int main() {
    if(!installed_execution_contract())return 6;
    const embedded_support::Profile profile{};
    const auto effective=embedded_support::device_profile(profile);
    if(!sdk_profile_admitted(profile))return 1;
    auto graph=embedded_support::default_processing_graph(profile,"sdk-source");
    dataflow_runtime::GraphExecutor executor(effective.runtime);
    if(!sdk_graph_running(executor,graph,effective.runtime))return 2;
    const auto processing=sdk_source_frames(executor,profile);if(processing)return processing;
    return sdk_control_session();
}
