// SPDX-License-Identifier: MIT
#include <mir_graph_adapters/placement.h>

namespace mir_graph_adapters {
bool placement_scalar_output(const OperationPlacement& placement,domain::PortId id,
    signal_contracts::NumericUnit unit,domain::ProcessingPort& result) {
    const auto input=placement.pcm_input.contract.view();
    const auto* pcm=std::get_if<signal_contracts::NumericContract>(&input);
    if(!pcm)return false;
    signal_contracts::NumericContract scalar;
    scalar.unit=unit;
    scalar.channel_order=pcm->channel_order;
    scalar.clock=pcm->clock;
    scalar.representation.alignment=alignof(float);
    domain::ProcessingPort port{id,domain::PortDirection::Output,{}};
    if(domain::own_processing_contract(scalar,placement.limits.frame,placement.limits.max_owned_metadata_bytes,
        port.contract)!=signal_contracts::Status::ok)return false;
    result=std::move(port);
    return true;
}
}
