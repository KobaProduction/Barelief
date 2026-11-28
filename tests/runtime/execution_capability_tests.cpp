#include <dataflow_runtime/execution_capability.h>
#include <dataflow_runtime/numeric_operation.h>
#include <dsp_graph_adapters/factory.h>
#include <dsp_kernels/fourier_backend.h>
#include <domain/numeric/common_operations.h>
#include <domain/numeric/sequence_operations.h>
#include <cstdio>
#include <cstdlib>

namespace {
using namespace dataflow_runtime;
void require(bool value,const char* message) {
    if(!value){std::fprintf(stderr,"FAIL %s\n",message);std::exit(1);}
}
void builtins_have_exclusive_worker_contracts() {
    using O=domain::ProcessingOperation;
    for(unsigned index=0;index<=unsigned(O::NumericExtension);++index){
        const auto capability=execution_capability(O(index));
        require(execution_parallel_compatible(capability,1),"builtin runs on one exclusive worker");
        require(!capability.independent_invocations,"one prepared workspace is never shared by concurrent invocations");
        require(!capability.serial_reason.empty(),"exclusive capability explains its state/scratch boundary");
    }
    require(execution_capability(O::Source).work==ExecutionClass::Source,"source owns admission order");
    require(execution_capability(O::History).work==ExecutionClass::OrderedStream,"history has one writer");
    require(execution_capability(O::ArrayProduct).work==ExecutionClass::Join,"held product preserves causal joins");
    require(!execution_parallel_compatible(execution_capability(O(999)),4),"unknown builtin cannot silently enter worker profile");
}
void budget_and_affinity_are_admission_requirements() {
    auto capability=execution_capability(domain::ProcessingOperation::History);
    require(!execution_parallel_compatible(capability,0),"zero computing participants rejected");
    capability.backend_participants=2;
    require(!execution_parallel_compatible(capability,1),"backend participants charged to the same CPU budget");
    require(!execution_parallel_compatible(capability,2),"nested backend participants need scheduler permits before admission");
    capability.backend_participants=1;
    capability.affinity=ExecutionThreadAffinity::FixedLane;
    require(!execution_parallel_compatible(capability,4),"fixed affinity requires a lane adapter");
    capability.affinity=ExecutionThreadAffinity::AnyWorker;capability.backend_participants=0;
    require(!execution_parallel_compatible(capability,4),"unknown internal threads rejected");
}
ExecutionCapability describe(std::string_view kind,const NumericOperationFactory& factory) {
    NumericOperationNode node;node.id=1;node.kind=kind;
    std::shared_ptr<const NumericOperationDescriptor> descriptor;
    require(factory.describe(node,descriptor)==signal_contracts::Status::ok,"registered operation declares execution metadata");
    return execution_capability(descriptor->policy);
}
void registered_bindings_declare_capabilities() {
    const auto factory=dsp_graph_adapters::make_dsp_operation_factory();
    for(const auto& entry:domain::common_operation_catalogue()){
        const auto capability=describe(entry.kind,*factory);
        require(execution_parallel_compatible(capability,1),"common binding uses exclusive prepared scratch without nested workers");
    }
    for(const auto& entry:domain::sequence_operation_catalogue()){
        const auto capability=describe(entry.kind,*factory);
        require(execution_parallel_compatible(capability,1),"sequence binding has an explicit worker contract");
    }
    require(describe("FilterMatrixProjection",*factory).work==ExecutionClass::Pure,"projection has a pure invocation contract");
    const auto projection=describe("FilterMatrixProjection",*factory);
    require(projection.workspace==ExecutionWorkspace::PerInvocation && projection.independent_invocations,
        "audited projection owns separate cold-cloned mutable vectors per invocation");
    require(describe("TempogramSequence",*factory).work==ExecutionClass::IndependentWindow,"tempogram is a separate bounded batch");
    require(describe("RecursiveFilter",*factory).work==ExecutionClass::OrderedStream,"default recursive filter state stays ordered");
}
class UnknownBackend final:public dsp_kernels::FourierBackendFactory {
public:
    const char* id() const noexcept override {return "unknown-test-provider";}
    bool query(dsp_kernels::FourierBackendRequest request,dsp_kernels::FourierBackendResources& out) const noexcept override {
        out={64,64,0,0};
        return request==dsp_kernels::FourierBackendRequest{4,dsp_kernels::FourierBackendTransform::ComplexInverse};
    }
    std::unique_ptr<dsp_kernels::FourierBackend> prepare(dsp_kernels::FourierBackendRequest) const override {return {};}
};
void backend_defaults_do_not_claim_thread_safety() {
    UnknownBackend unknown;
    require(!unknown.execution_participants() && !unknown.execution_any_worker(),"unmodified external provider has no implicit single-thread declaration");
    const auto& reference=dsp_kernels::pocketfft_reference_backend();
    require(reference.execution_participants()==1 && reference.execution_any_worker(),"bundled FFTPACK declares its per-instance serial execution");
}
class NestedRows final:public dsp_graph_adapters::TempogramRowExecutor {
public:
    std::size_t participants() const noexcept override {return 2;}
    bool execute(void*,Task) const noexcept override {return false;}
};
void nested_pool_is_not_an_extra_computing_budget() {
    dsp_graph_adapters::DspOperationFactoryOptions options;
    options.tempogram_rows=std::make_shared<NestedRows>();
    const auto factory=dsp_graph_adapters::make_dsp_operation_factory(std::move(options));
    const auto batch=describe("TempogramSequence",*factory);
    require(!execution_parallel_compatible(batch,4),"nested row executor requires a continuation policy before shared-pool use");
    require(execution_parallel_compatible(describe("TempoEstimate",*factory),1),"unused row service does not restrict other operations");
}
NumericOperationNode inverse_node() {
    signal_contracts::NumericBufferContract contract;
    contract.shape.rank=signal_contracts::Rank::Vector;contract.shape.extents[0]={4,4};
    contract.representation.alignment=alignof(float);
    NumericOperationNode node;node.id=1;node.kind="InverseFourier";
    node.inputs={{0,domain::PortDirection::Input,contract},{1,domain::PortDirection::Input,contract}};
    node.outputs={{0,domain::PortDirection::Output,contract},{1,domain::PortDirection::Output,contract}};
    node.parameters=domain::TransformProcessingParameters{{{"fft_size",signal_contracts::NumericLiteral{std::uint64_t(4)}},
        {"backend_id",std::string("unknown-test-provider")}}};
    return node;
}
void selected_extension_provider_is_checked_in_the_actual_profile() {
    UnknownBackend provider;NumericOperationProfile profile{};
    profile.admission={8,8,4,8,64,65536,{1,128,1024,8192,64,1024}};
    profile.fourier_backend=&provider;
    const auto factory=dsp_graph_adapters::make_dsp_operation_factory();const auto node=inverse_node();
    require(factory->assess(node,profile).supported,"explicit serial composition may assess an external numerical provider");
    profile.bounded_worker_execution=true;
    require(!factory->assess(node,profile).supported,"actual selected extension backend cannot evade bounded worker admission");
    std::shared_ptr<const NumericOperationDescriptor> descriptor;
    require(factory->describe(node,descriptor)==signal_contracts::Status::ok,"describe keeps provider selection in the profile boundary");
    std::unique_ptr<PreparedNumericOperation> operation;
    require(factory->prepare(descriptor,profile,operation)==signal_contracts::Status::incompatible_contract && !operation,
        "bounded prepare refuses the provider before publishing a processor");
}
}
int main() {
    builtins_have_exclusive_worker_contracts();budget_and_affinity_are_admission_requirements();
    registered_bindings_declare_capabilities();backend_defaults_do_not_claim_thread_safety();
    nested_pool_is_not_an_extra_computing_budget();selected_extension_provider_is_checked_in_the_actual_profile();return 0;
}
