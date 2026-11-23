#include "array_extraction.h"
#include "node_state.h"
#include <dsp_kernels/array_transform.h>
#include <algorithm>

namespace dataflow_runtime::detail {
namespace {
dsp_kernels::ArraySelection sdk_selection(const AxisExtraction& selection) noexcept {
    const auto padding=selection.padding==ArrayPadding::Edge?dsp_kernels::ArrayPadding::Edge:
        dsp_kernels::ArrayPadding::Constant;
    return {selection.axis,selection.first,selection.length,selection.before,selection.after,
        selection.output_length,padding,selection.preserve_empty,selection.indices};
}
Status retain_coordinates(State& state,const NumericView& input,MutableNumericView& output,std::size_t selected) noexcept {
    const auto axis=1-selected;
    if(output.contract->coordinates[axis].mode!=CoordinateMode::ExplicitFloat64LE)return Status::ok;
    const auto bytes=output.actual[axis]*sizeof(double);
    if(input.coordinates.axes[axis].size()!=bytes)return Status::incompatible_contract;
    auto& storage=state.numeric_outputs[0].coordinates[axis];
    std::copy_n(input.coordinates.axes[axis].begin(),bytes,storage.begin());
    output.coordinates.axes[axis]={storage.data(),bytes};return Status::ok;
}
}
Status prepare_axis_extraction(PlanNode& node,const ResolvedProcessingNode& resolved) {
    auto& plan=*node.endpoint_plan;
    const auto& input=std::get<NumericContract>(node.numeric_input);
    if(!axis_extraction(resolved,input,plan.extraction) ||
       dsp_kernels::array_constant_bits(input,plan.extraction.constant,plan.extraction_constant)!=Status::ok)
        return Status::invalid_argument;
    plan.extraction_indices.assign(plan.extraction.indices.begin(),plan.extraction.indices.end());
    plan.extraction.indices=plan.extraction_indices;plan.axis_extraction=true;return Status::ok;
}
Status execute_axis_extraction(const PlanNode& node,State& state,const NumericView& input,MutableNumericView& output,const FrameLimits& limits) noexcept {
    const auto& plan=*node.endpoint_plan;
    output.actual=input.actual;
    output.actual[plan.extraction.axis]=extraction_length(plan.extraction,input.actual[plan.extraction.axis]);
    const auto coordinates=retain_coordinates(state,input,output,plan.extraction.axis);if(coordinates!=Status::ok)return coordinates;
    if(!node.node.enabled)return fill_silence(output,limits);
    return dsp_kernels::extract_numeric_array(input,output,sdk_selection(plan.extraction),plan.extraction_constant);
}
}
