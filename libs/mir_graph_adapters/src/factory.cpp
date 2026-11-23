#include <mir_graph_adapters/factory.h>
#include <utility>

namespace mir_graph_adapters {
std::string_view registration_source_slug(const OperationRegistration& registration) noexcept {
    const auto* source=mir_reference_ports::source_pin(registration.library);
    return source?source->slug:std::string_view{};
}
namespace {
using namespace dataflow_runtime;
using namespace signal_contracts;
bool valid_registrations(const std::vector<OperationRegistration>& registrations) noexcept {
    for (std::size_t i=0;i<registrations.size();++i) {
        const auto& item=registrations[i];
        if (!item.factory || !mir_reference_ports::valid_operation_kind(item.library,item.kind)) return false;
        for (std::size_t j=0;j<i;++j) if (registrations[j].kind==item.kind) return false;
    }
    return true;
}
class MirOperationFactory final:public NumericOperationFactory {
public:
    explicit MirOperationFactory(MirOperationFactoryOptions options):options_(std::move(options)) {}
    Status describe(const NumericOperationNodeView& node,
        std::shared_ptr<const NumericOperationDescriptor>& output) const override {
        const auto* factory=owner(node.kind);
        return factory?factory->describe(node,output):Status::unavailable;
    }
    domain::ProcessingSupport assess(const NumericOperationNodeView& node,
        const NumericOperationProfile& profile) const noexcept override {
        const auto* factory=owner(node.kind);
        return factory?factory->assess(node,profile):domain::ProcessingSupport{};
    }
    Status prepare(std::shared_ptr<const NumericOperationDescriptor> descriptor,
        const NumericOperationProfile& profile,std::unique_ptr<PreparedNumericOperation>& output) const override {
        if (!descriptor) return Status::invalid_argument;
        const auto* factory=owner(descriptor->node.kind);
        return factory?factory->prepare(std::move(descriptor),profile,output):Status::unavailable;
    }
private:
    const NumericOperationFactory* owner(std::string_view kind) const noexcept {
        for (const auto& registration:options_.registrations)
            if (registration.kind==kind) return registration.factory.get();
        return options_.fallback.get();
    }
    MirOperationFactoryOptions options_;
};
}
signal_contracts::Status make_mir_operation_factory(MirOperationFactoryOptions options,
    std::shared_ptr<const dataflow_runtime::NumericOperationFactory>& output) {
    if (!valid_registrations(options.registrations)) return signal_contracts::Status::invalid_argument;
    auto next=std::make_shared<MirOperationFactory>(std::move(options));
    output=std::move(next);
    return signal_contracts::Status::ok;
}
}
