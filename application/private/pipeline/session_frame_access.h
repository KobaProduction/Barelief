#pragma once

#include <graph_core/frame_contract.h>
#include <graph_core/frame_runtime.h>
#include <pipeline/numeric_delivery.h>

namespace pipeline {
struct FrameLeaseAccess {
    static graph_core::frames::OwnedFrame& lease(SessionFrame&) noexcept;
    static const graph_core::frames::OwnedFrame& lease(const SessionFrame&) noexcept;
    static graph_core::frames::DataContract contract(const SessionContract&) noexcept;
    static SessionContract own_contract(domain::OwnedProcessingContract);
};

SessionContract own_session_contract(domain::OwnedProcessingContract);

graph_core::frames::Status retain_numeric_delivery(std::shared_ptr<const NumericDeliveryContext>,DeliveryStamp,
    const graph_core::frames::View&,graph_core::frames::Status,graph_core::frames::Pool&,DeliveredNumericFrame&,
    bool compact_history_row=false) noexcept;
graph_core::frames::Status retain_numeric_history_row(std::shared_ptr<const NumericDeliveryContext>,DeliveryStamp,
    NumericHistoryEvent,const graph_core::frames::HistoryRow&,graph_core::frames::Pool&,DeliveredNumericHistoryRow&) noexcept;
}
