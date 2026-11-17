#include <dataflow_runtime/numeric_operation_binding.h>
#include "mir_test_cases.h"
#include <mir_graph_adapters/profile.h>
#include <mir_reference_ports/source_catalogue.h>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace {
using namespace dataflow_runtime;
using namespace mir_graph_adapters;
using namespace mir_reference_ports;
using signal_contracts::Status;
void check(bool condition) {
    if (!condition) { std::fputs("MIR foundation assertion failed\n",stderr); std::abort(); }
}
struct Calls { unsigned describe=0,assess=0,prepare=0; };
class ProbeFactory final:public NumericOperationFactory {
public:
    explicit ProbeFactory(std::shared_ptr<Calls> calls,Status result=Status::ok)
        :calls_(std::move(calls)),result_(result) {}
    Status describe(const NumericOperationNodeView& node,
        std::shared_ptr<const NumericOperationDescriptor>& output) const override {
        ++calls_->describe;
        if (result_!=Status::ok) return result_;
        auto descriptor=std::make_shared<NumericOperationDescriptor>();
        descriptor->node.kind=node.kind;
        descriptor->factory_identity=this;
        output=std::move(descriptor);
        return Status::ok;
    }
    domain::ProcessingSupport assess(const NumericOperationNodeView&,
        const NumericOperationProfile&) const noexcept override {
        ++calls_->assess;
        return {};
    }
    Status prepare(std::shared_ptr<const NumericOperationDescriptor>,const NumericOperationProfile&,
        std::unique_ptr<PreparedNumericOperation>&) const override {
        ++calls_->prepare;
        return result_;
    }
private:
    std::shared_ptr<Calls> calls_;
    Status result_;
};
void source_scope() {
    for (const auto& group:reference_groups()) check(source_pin(group.library)!=nullptr);
    check(valid_operation_kind(SourceLibrary::Essentia,"mir.essentia.spectral_peaks"));
    check(!valid_operation_kind(SourceLibrary::Aubio,"mir.essentia.spectral_peaks"));
    check(!valid_operation_kind(SourceLibrary::Essentia,"mir.essentia."));
    check(!valid_operation_kind(SourceLibrary::Essentia,"SpectralPeaks"));
}
void exact_owner_and_fallback() {
    auto source_calls=std::make_shared<Calls>(),fallback_calls=std::make_shared<Calls>();
    auto source=std::make_shared<ProbeFactory>(source_calls),fallback=std::make_shared<ProbeFactory>(fallback_calls);
    std::shared_ptr<const NumericOperationFactory> factory;
    check(make_mir_operation_factory({fallback,{{SourceLibrary::Essentia,"mir.essentia.spectral_peaks",source}}},factory)==Status::ok);
    NumericOperationNodeView node; node.kind="mir.essentia.spectral_peaks";
    std::shared_ptr<const NumericOperationDescriptor> descriptor;
    check(factory->describe(node,descriptor)==Status::ok && descriptor->factory_identity==source.get());
    NumericOperationProfile profile; std::unique_ptr<PreparedNumericOperation> operation;
    factory->assess(node,profile);
    check(factory->prepare(descriptor,profile,operation)==Status::ok);
    check(source_calls->describe==1 && source_calls->assess==1 && source_calls->prepare==1);
    check(fallback_calls->describe==0 && fallback_calls->assess==0 && fallback_calls->prepare==0);
    node.kind="ExistingOperation";
    check(factory->describe(node,descriptor)==Status::ok && descriptor->factory_identity==fallback.get());
    check(fallback_calls->describe==1);
}
void invalid_registration_and_no_masking() {
    auto source_calls=std::make_shared<Calls>(),fallback_calls=std::make_shared<Calls>();
    auto source=std::make_shared<ProbeFactory>(source_calls,Status::incompatible_contract);
    auto fallback=std::make_shared<ProbeFactory>(fallback_calls);
    std::shared_ptr<const NumericOperationFactory> factory=fallback;
    const OperationRegistration registration{SourceLibrary::Aubio,"mir.aubio.tss",source};
    check(make_mir_operation_factory({fallback,{registration,registration}},factory)==Status::invalid_argument);
    check(factory==fallback);
    check(make_mir_operation_factory({fallback,{{SourceLibrary::Aubio,"mir.essentia.tss",source}}},factory)==Status::invalid_argument);
    check(factory==fallback);
    check(make_mir_operation_factory({fallback,{registration}},factory)==Status::ok);
    NumericOperationNodeView node; node.kind=registration.kind;
    std::shared_ptr<const NumericOperationDescriptor> descriptor;
    check(factory->describe(node,descriptor)==Status::incompatible_contract);
    check(source_calls->describe==1 && fallback_calls->describe==0);
}
void profile_install_is_atomic_and_explicit() {
    auto calls=std::make_shared<Calls>();
    auto fallback=std::make_shared<ProbeFactory>(calls);
    NumericRuntimeProfile profile; profile.operation_factory=fallback;
    profile.history_enabled=false; profile.music_enabled=false; profile.max_windows_per_ingress=7;
    check(install_mir_operations(profile,{{SourceLibrary::Aubio,"wrong",fallback}})==Status::invalid_argument);
    check(profile.operation_factory==fallback && profile.max_windows_per_ingress==7);
    check(install_mir_operations(profile,{})==Status::ok && profile.operation_factory!=fallback);
    check(!profile.history_enabled && !profile.music_enabled && profile.max_windows_per_ingress==7);
    NumericOperationNodeView node; node.kind="PriorOperation";
    std::shared_ptr<const NumericOperationDescriptor> descriptor;
    check(profile.operation_factory->describe(node,descriptor)==Status::ok && calls->describe==1);
}
}
int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--library-owned-stable-ids", [] { source_scope(); }},
        {"--exact-dispatch-and-atomic-install", [] { exact_owner_and_fallback(); invalid_registration_and_no_masking(); profile_install_is_atomic_and_explicit(); }}
    });
}
