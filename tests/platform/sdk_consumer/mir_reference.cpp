// External consumer of the installed optional PortableDSP host component.
#include <mir_native_execution/reference_registry.h>
#include <mir_classical_ports/aubio/onset.h>
#include <algorithm>
#include <array>
#include <cstdlib>

namespace {
namespace rt=mir_native_runtime;
static_assert(sizeof(mir_classical_ports::aubio::OnsetPipeline)>0);
constexpr std::string_view compressor="mir.silvet.compressor";

bool run_compressor(const rt::Registry& registry) {
    rt::Session session;
    if(registry.open(compressor,{}, {16,16,4},session).code!=rt::Code::Ok)return false;
    const std::array packet{rt::NamedValue{"samples",rt::Float32Vector{.1f,.25f,-.1f}}};
    const auto result=session.execute(packet,rt::Event::Continue);
    if(result.error.code!=rt::Code::Ok || result.outputs.size()!=2)return false;
    const auto eof=session.execute({},rt::Event::EndOfStream);
    return eof.error.code==rt::Code::Ok && eof.outputs.empty();
}
bool essentia_registration_matches(const rt::Registry& registry) {
    const auto entries=registry.catalogue();
    const bool available=std::any_of(entries.begin(),entries.end(),[](const auto& entry){
        return entry.kind=="mir.essentia.pitch_yin_probabilities_hmm";
    });
    return available==bool(EXPECT_ESSENTIA);
}
}
int main() {
    std::shared_ptr<const rt::Registry> registry;
    if(mir_native_execution::make_reference_registry(registry).code!=rt::Code::Ok ||
       !run_compressor(*registry) || !essentia_registration_matches(*registry))return EXIT_FAILURE;
    dataflow_runtime::NumericRuntimeProfile profile{};
    if(mir_native_execution::install_reference_graph_operations(profile)!=signal_contracts::Status::ok ||
       !profile.operation_factory)return EXIT_FAILURE;
    return EXIT_SUCCESS;
}
