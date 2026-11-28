#include <rhythm_graph_adapters/factory.h>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace dataflow_runtime;
void require(bool value,const char* message) {
    if(!value){std::fprintf(stderr,"FAIL %s\n",message);std::exit(1);}
}
ExecutionCapability describe(std::string_view kind,const NumericOperationFactory& factory) {
    NumericOperationNode node;node.id=1;node.kind=kind;
    std::shared_ptr<const NumericOperationDescriptor> descriptor;
    require(factory.describe(node,descriptor)==signal_contracts::Status::ok,"registered source binding describes its execution policy");
    return execution_capability(descriptor->policy);
}
class UnknownResampler final:public dsp_kernels::ResamplerBackendFactory {
public:
    std::unique_ptr<dsp_kernels::ResamplerBackend> prepare(const dsp_kernels::ResamplerConfig&) const override {return {};}
};
void external_window_provider_does_not_gain_implicit_thread_policy() {
    rhythm_graph_adapters::RhythmOperationFactoryOptions options;
    options.window_resampler=std::make_shared<UnknownResampler>();
    const auto factory=rhythm_graph_adapters::make_rhythm_operation_factory(std::move(options));
    const auto direct=describe("BTrackHistoryResample",*factory);
    const auto adapted=describe("AdaptedBTrackHistoryResample",*factory);
    require(!execution_parallel_compatible(direct,4) && !execution_parallel_compatible(adapted,4),"both resampler routes refuse unknown provider participants and affinity");
    const auto history=describe("BTrackHistory",*factory);
    require(execution_parallel_compatible(history,1),"unrelated source state does not inherit unused provider restrictions");
    require(history.work==ExecutionClass::OrderedStream,"reference continuing history has one writer");
}
}
int main() {external_window_provider_does_not_gain_implicit_thread_policy();return 0;}
