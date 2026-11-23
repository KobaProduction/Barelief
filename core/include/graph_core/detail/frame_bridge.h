#pragma once
#include <graph_core/frame.h>
#include <signal_contracts/data_frame.h>

// Implementation boundary shared by the Core executor, exchange and lease pool.
namespace graph_core::frames {
struct InternalFrameAccess {
    static signal_contracts::OwnedDataFrame& storage(OwnedFrame&) noexcept;
    static const signal_contracts::OwnedDataFrame& storage(const OwnedFrame&) noexcept;
    static OwnedFrame own(signal_contracts::OwnedDataFrame) noexcept;
};
namespace detail {
View own_view(const signal_contracts::DataFrameView&) noexcept;
Stamp own_stamp(const signal_contracts::FrameStamp&) noexcept;
signal_contracts::FrameStamp wire_stamp(const Stamp&) noexcept;
NumericContract own_contract(const signal_contracts::NumericContract&) noexcept;
signal_contracts::NumericContract wire_contract(const NumericContract&) noexcept;
DataContract own_contract(const signal_contracts::DataContract&) noexcept;
signal_contracts::DataContract wire_contract(const DataContract&) noexcept;
signal_contracts::FrameLimits wire_limits(const Limits&) noexcept;
Limits own_limits(const signal_contracts::FrameLimits&) noexcept;
AxisCoordinates own_axis(const signal_contracts::AxisCoordinates&) noexcept;
struct WireView {
    signal_contracts::DataFrameView frame;
    signal_contracts::DataContract contract;
    signal_contracts::Status assign(const View&,std::span<signal_contracts::PlaneLayout>) noexcept;
};
}
}
