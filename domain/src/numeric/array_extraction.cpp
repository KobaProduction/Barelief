#include <domain/numeric/array_extraction.h>
#include <dsp_kernels/array_transform.h>
#include <cmath>
#include <algorithm>

namespace domain {
using namespace signal_contracts;
namespace {
dsp_kernels::ArraySelection sdk_selection(const AxisExtraction& selection) noexcept {
    const auto padding=selection.padding==ArrayPadding::Edge?dsp_kernels::ArrayPadding::Edge:
        dsp_kernels::ArrayPadding::Constant;
    return {selection.axis,selection.first,selection.length,selection.before,selection.after,
        selection.output_length,padding,selection.preserve_empty,selection.indices};
}
bool number(const ResolvedProcessingNode& node,const char* key,double& result) noexcept {
    ProcessingParameterView field;
    if(resolve_processing_parameter(node,key,field)!=Status::ok)return false;
    const auto* literal=std::get_if<NumericLiteral>(&field);if(!literal)return false;
    result=std::visit([](auto value){return double(value);},*literal);
    return std::isfinite(result);
}
bool size(const ResolvedProcessingNode& node,const char* key,std::size_t& result) noexcept {
    double value=0;if(!number(node,key,value) || value<0 || value>2147483647. || std::floor(value)!=value)return false;
    result=std::size_t(value);return true;
}
bool constant_value(const ResolvedProcessingNode& node,NumericLiteral& result) noexcept {
    ProcessingParameterView field;
    if(resolve_processing_parameter(node,"constant",field)!=Status::ok)return false;
    const auto* literal=std::get_if<NumericLiteral>(&field);if(!literal || validate_literal(*literal)!=Status::ok)return false;
    result=*literal;return true;
}
bool extraction_indices(const ResolvedProcessingNode& node,std::size_t maximum,AxisExtraction& result) noexcept {
    ProcessingParameterView field;
    if(resolve_processing_parameter(node,"indices",field)!=Status::ok)return false;
    const auto* indices=std::get_if<std::span<const float>>(&field);if(!indices)return false;
    result.indices=*indices;
    for(float index:result.indices)
        if(!std::isfinite(index) || std::floor(index)!=index || double(index)>=double(maximum) || double(index)<-double(maximum))return false;
    return true;
}
bool extraction_geometry(const ResolvedProcessingNode& node,const NumericContract& input,AxisExtraction& result) noexcept {
    if(input.shape.rank!=Rank::Vector && input.shape.rank!=Rank::Matrix)return false;
    if(!size(node,"axis",result.axis) || result.axis>2)return false;
    if(result.axis==2)result.axis=input.shape.rank==Rank::Matrix?1:0;
    if(input.shape.rank==Rank::Vector && result.axis)return false;
    const auto maximum=input.shape.extents[result.axis].maximum;
    return maximum && maximum<=PTRDIFF_MAX && size(node,"first",result.first) && result.first<=maximum &&
        size(node,"length",result.length) && result.length<=maximum-result.first && extraction_indices(node,std::size_t(maximum),result);
}
bool enabled(const ResolvedProcessingNode& node,std::string_view key) noexcept {
    ProcessingParameterView field;
    return resolve_processing_parameter(node,key,field)==Status::ok &&
        std::holds_alternative<bool>(field) && std::get<bool>(field);
}
bool extraction_padding(const ResolvedProcessingNode& node,std::size_t maximum,AxisExtraction& result) noexcept {
    std::size_t padding=0;
    if(!size(node,"pad_before",result.before) || !size(node,"pad_after",result.after) ||
       !size(node,"output_length",result.output_length) || !size(node,"padding",padding) || padding>1 ||
       !constant_value(node,result.constant))return false;
    result.padding=ArrayPadding(padding);
    result.preserve_empty=enabled(node,"preserve_empty");
    if(result.preserve_empty && (!result.indices.empty() || result.output_length))return false;
    std::size_t length=0;
    const auto selected=dsp_kernels::array_selected_count(sdk_selection(result),maximum);
    return (selected || result.before || result.after) &&
        dsp_kernels::array_selection_length(sdk_selection(result),maximum,length);
}
Status element_contract(const ResolvedProcessingNode& node,const NumericContract& input,NumericContract& result) noexcept {
    std::size_t channel=0,row=0,column=0;
    if(!size(node,"channel_index",channel) || !size(node,"index",row) || !size(node,"column",column) ||
       input.shape.rank==Rank::Scalar || channel>=input.channel_order.size() || row>=input.shape.extents[0].maximum ||
       (input.shape.rank==Rank::Vector?column!=0:column>=input.shape.extents[1].maximum))return Status::invalid_argument;
    auto output=input;output.shape={};output.coordinates={};output.channel_order=input.channel_order.subspan(channel,1);
    result=output;return Status::ok;
}
Status retain_bin_grid(const NumericContract& input,const AxisExtraction& selection,NumericContract& output) noexcept {
    const auto axis=selection.axis;
    auto grid=input.coordinates[axis];
    if(input.shape.axes[axis]!=Axis::Bin || grid.mode!=CoordinateMode::Regular ||
       grid.origin.numerator || grid.step.numerator<=0 || !grid.step.denominator ||
       !selection.indices.empty() || selection.before || selection.after || selection.output_length)return Status::incompatible_contract;
    if(std::uint64_t(selection.first)>std::uint64_t(INT64_MAX)/std::uint64_t(grid.step.numerator))return Status::overflow;
    grid.origin={std::int64_t(selection.first)*grid.step.numerator,grid.step.denominator};
    output.shape.axes[axis]=Axis::Bin;
    output.coordinates[axis]=grid;
    output.semantic=input.semantic;
    output.history_element=input.history_element;
    return Status::ok;
}
Status axis_contract(const NumericContract& input,const AxisExtraction& selection,NumericContract& result) noexcept {
    auto output=input;const auto axis=selection.axis;
    const auto maximum=extraction_length(selection,std::size_t(input.shape.extents[axis].maximum));
    const auto minimum=extraction_length(selection,std::size_t(input.shape.extents[axis].minimum));
    output.shape.axes[axis]=axis?Axis::Component:Axis::Declared;
    output.shape.extents[axis]={minimum,std::max(std::size_t{1},maximum)};
    output.coordinates[axis]={};output.semantic=Semantic::Numeric;output.history_element=Semantic::Numeric;
    result=output;return Status::ok;
}
}
bool extraction_mode(const ResolvedProcessingNode& node,ExtractionMode& result) noexcept {
    std::size_t mode=0;if(!size(node,"mode",mode) || mode>1)return false;
    result=ExtractionMode(mode);return true;
}
std::size_t extraction_selected(const AxisExtraction& selection,std::size_t actual) noexcept {
    return dsp_kernels::array_selected_count(sdk_selection(selection),actual);
}
std::size_t extraction_length(const AxisExtraction& selection,std::size_t actual) noexcept {
    std::size_t length=0;
    return dsp_kernels::array_selection_length(sdk_selection(selection),actual,length)?length:0;
}
bool axis_extraction(const ResolvedProcessingNode& node,const NumericContract& input,AxisExtraction& result) noexcept {
    return extraction_geometry(node,input,result) && extraction_padding(node,std::size_t(input.shape.extents[result.axis].maximum),result);
}
Status extraction_output_contract(const ConfiguredProcessingNode& node,const NumericContract& input,NumericContract& result) noexcept {
    const ResolvedProcessingNode resolved{node.id,node.kind,NodeRole::Processor,ProcessingOperation::Extract,node.inputs,node.outputs,&node.parameters,node.enabled};
    if(input.shape.rank!=Rank::Vector && input.shape.rank!=Rank::Matrix)return Status::invalid_argument;
    ExtractionMode mode;if(!extraction_mode(resolved,mode))return Status::invalid_argument;
    const bool preserve=enabled(resolved,"preserve_bin_grid");
    if(mode==ExtractionMode::Element)
        return preserve || enabled(resolved,"preserve_empty")?Status::invalid_argument:element_contract(resolved,input,result);
    AxisExtraction selection;if(!axis_extraction(resolved,input,selection))return Status::invalid_argument;
    const auto status=axis_contract(input,selection,result);
    return status==Status::ok && preserve?retain_bin_grid(input,selection,result):status;
}
}
