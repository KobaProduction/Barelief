#pragma once
#include "node_state.h"

namespace dataflow_runtime::detail {
struct HistoryPublicationCommitPlan {
    std::size_t slot=absent;
    std::uint64_t next_version=0;
    HistoryPublication publication;
    std::string_view stream;
    std::span<const PlaneLayout> planes;
};
std::size_t history_port_count(const PlanNode&) noexcept;
std::size_t history_port_slot(const PlanNode&,PortId) noexcept;
std::uint64_t history_owner_generation(const PlanNode&,const State&,PortId) noexcept;
std::uint64_t history_owner_version(const PlanNode&,const State&,PortId) noexcept;
bool history_state_usable(const State&) noexcept;
Status initialize_empty_history(const PlanNode&,const State&,PortId,DataFrameView&,std::uint64_t*,std::uint64_t*) noexcept;
bool history_metadata_bytes(const PlanNode&,const FrameLimits&,std::size_t&) noexcept;
void prepare_history_metadata(const PlanNode&,State&,const FrameLimits&);
HistoryPublication capture_history_publication(const PlanNode&,State&,PortId,const DataFrameView&,
    const DataFrameView&,HistoryPublication,DeliveryStamp,std::uint64_t) noexcept;
Status commit_history_publication(const PlanNode&,State&,PortId,HistoryPublication&,std::string_view,std::span<const PlaneLayout>,bool advance_version=true) noexcept;
Status preflight_history_publication(const PlanNode&,const State&,PortId,HistoryPublication,
    std::string_view,std::span<const PlaneLayout>,HistoryPublicationCommitPlan&) noexcept;
void apply_history_publication(const PlanNode&,State&,PortId,const HistoryPublicationCommitPlan&,HistoryPublication&) noexcept;
Status query_history_publication(std::span<const PlanNode>,std::span<const State>,std::size_t,PortId,
    DataFrameView&,std::uint64_t*,std::uint64_t*,graph_core::frames::HistoryStorageRevision* =nullptr) noexcept;
graph_core::frames::HistoryStorageRevision direct_history_storage(const PlanNode&,PortId,std::uint64_t) noexcept;
}
