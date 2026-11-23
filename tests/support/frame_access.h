#pragma once
#include <pipeline/session_frame_access.h>
#include <graph_core/detail/frame_bridge.h>
#include <graph_core/editor_contracts.h>
#include <graph_core/frame_contract.h>

namespace pipeline {
inline SessionStatus session_status(signal_contracts::Status status) noexcept {return SessionStatus(status);}
inline signal_contracts::Status core_status(SessionStatus status) noexcept {return signal_contracts::Status(status);}
inline bool operator==(SessionStatus left,signal_contracts::Status right) noexcept {return left==session_status(right);}
struct CoreFrameAccess {
    static signal_contracts::OwnedDataFrame& storage(SessionFrame& frame) noexcept {
        return graph_core::frames::InternalFrameAccess::storage(FrameLeaseAccess::lease(frame));
    }
    static const signal_contracts::OwnedDataFrame& storage(const SessionFrame& frame) noexcept {
        return graph_core::frames::InternalFrameAccess::storage(FrameLeaseAccess::lease(frame));
    }
};
struct CoreContractAccess {
    static signal_contracts::DataContract view(const SessionContract& contract) noexcept {
        const auto* owner=static_cast<const domain::OwnedProcessingContract*>(contract.owner_.get());
        return owner?owner->view():signal_contracts::DataContract{};
    }
};
inline signal_contracts::DataContract contract_view(const SessionContract& contract) noexcept {return CoreContractAccess::view(contract);}
inline signal_contracts::Status own_processing_contract(const signal_contracts::DataContract& contract,
    const signal_contracts::FrameLimits& limits,std::size_t max_bytes,SessionContract& out) {
    domain::OwnedProcessingContract core;
    const auto status=domain::own_processing_contract(contract,limits,max_bytes,core);
    if(status==signal_contracts::Status::ok)out=own_session_contract(std::move(core));
    return status;
}

inline signal_contracts::DataFrameView frame_view(const SessionFrame& frame) noexcept {
    return CoreFrameAccess::storage(frame).view();
}
inline signal_contracts::DataFrameView frame_view(const signal_contracts::OwnedDataFrame& frame) noexcept {
    return frame.view();
}
inline signal_contracts::Status retain_frame(const signal_contracts::DataFrameView& view,const signal_contracts::FrameLimits& limits,
    signal_contracts::BufferPool& payload,signal_contracts::BufferPool& metadata,SessionFrame& frame) noexcept {
    return signal_contracts::retain_frame(view,limits,payload,metadata,CoreFrameAccess::storage(frame));
}
}
