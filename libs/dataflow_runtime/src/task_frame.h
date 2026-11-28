#pragma once
#include "node_state.h"

namespace dataflow_runtime::detail {
// Cold-prepared capture for one publication. Computed arrays are copied into
// canonical storage. Unchanged input spans may retain their task's input loan.
// History stays borrowed under an explicit writer pin supplied by the graph
// scheduler, without snapshotting the entire ring on each row.
class TaskFrame final {
public:
    TaskFrame(const DataContract&,const NumericBuffer&,const FrameLimits&,bool ring_only=false);
    Status capture(const DataFrameView&,bool retain_input_view=false) noexcept;
    const DataFrameView& view() const noexcept {return frame_;}
    bool pinned_history() const noexcept {return pinned_history_;}
    void mark_discontinuity() noexcept {frame_.stamp.discontinuity=true;}
    std::size_t owned_bytes() const noexcept;
    static bool estimate(const DataContract&,const NumericBuffer&,const FrameLimits&,std::size_t&,bool ring_only=false) noexcept;
private:
    const DataContract contract_;
    NumericBuffer storage_;
    std::vector<char> stream_;
    DataFrameView frame_;
    bool pinned_history_=false;
    bool ring_only_=false;
    Status numeric(const NumericView&,bool retain_input_view) noexcept;
    Status copy_numeric(const NumericView&,const NumericContract&) noexcept;
    Status structured(std::span<const std::byte>) noexcept;
    Status ring(const NumericView&,const NumericContract&) noexcept;
    Status rebind(const NumericView&,const NumericContract&) noexcept;
    Status coordinates(const NumericView&,MutableNumericView&) noexcept;
    Status values(const NumericView&,MutableNumericView&) noexcept;
};
} // namespace dataflow_runtime::detail
