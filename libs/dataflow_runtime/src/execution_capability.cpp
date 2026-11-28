#include <dataflow_runtime/execution_capability.h>
#include <dataflow_runtime/numeric_operation.h>
#include <algorithm>
#include <array>

namespace dataflow_runtime {
namespace {
using O=domain::ProcessingOperation;
using C=ExecutionClass;
struct Entry {O operation;C work;};
constexpr Entry inventory[]{
    {O::Source,C::Source},{O::Sink,C::Sink},{O::Transform,C::OrderedStream},
    {O::Converter,C::Pure},{O::Splitter,C::Pure},{O::Switch,C::Join},
    {O::Gate,C::Join},{O::Reduce,C::Pure},{O::History,C::OrderedStream},
    {O::WLEDEncoder,C::OrderedStream},{O::InputSelector,C::Join},
    {O::Extract,C::Pure},{O::Mixer,C::Join},{O::Clock,C::Source},
    {O::ChannelComparison,C::Join},{O::MatrixTranspose,C::Pure},
    {O::MatrixWindowFunction,C::Pure},{O::MatrixFFT,C::Pure},
    {O::MatrixRow,C::Pure},{O::MatrixCenter,C::Pure},
    {O::MusicTransform,C::OrderedStream},{O::Fourier,C::Pure},
    {O::ComplexPolar,C::Join},{O::Metadata,C::Pure},{O::Axis,C::Pure},
    {O::ArrayFill,C::Pure},{O::ArrayProduct,C::Join},{O::ArrayConcat,C::Join},
    {O::SpectrumPeak,C::Pure},{O::MatrixAutocorrelation,C::Pure},
    {O::TempoEvidence,C::OrderedStream},{O::NumericExtension,C::OrderedStream}};
std::string_view reason(C work) noexcept {
    if(work==C::Pure)return "exclusive prepared workspace; concurrent clones require separate storage";
    if(work==C::Join)return "causal input versions and delivery order require an exclusive strand";
    if(work==C::Source)return "source admission and clock order require an exclusive strand";
    if(work==C::Sink)return "publication order requires an exclusive strand";
    return "continuing state requires an exclusive strand";
}
}
ExecutionCapability execution_capability(domain::ProcessingOperation operation) noexcept {
    const auto found=std::find_if(std::begin(inventory),std::end(inventory),
        [operation](const Entry& entry){return entry.operation==operation;});
    ExecutionCapability result;
    if(found==std::end(inventory)){
        result.backend_participants=0;result.affinity=ExecutionThreadAffinity::Unknown;
        result.serial_reason="operation has no execution capability";return result;
    }
    result.work=found->work;result.affinity=ExecutionThreadAffinity::AnyWorker;
    result.backend_participants=1;result.serial_reason=reason(result.work);return result;
}
ExecutionCapability execution_capability(const NumericOperationPolicy& policy) noexcept {
    return policy.execution;
}
bool execution_parallel_compatible(const ExecutionCapability& capability,std::size_t workers) noexcept {
    return workers && capability.backend_participants==1 &&
        capability.affinity==ExecutionThreadAffinity::AnyWorker;
}
}
