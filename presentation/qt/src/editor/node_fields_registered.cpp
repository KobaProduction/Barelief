#include <application/editor_contracts.h>
#include "node_field_builder.h"
#include "parameter_field_specs.h"
#include "numeric_graph_draft.h"
#include <application/editor_storage.h>
#include <algorithm>
#include <array>
#include <stdexcept>
using namespace application::editor_graph;using namespace application::editor_numeric;
namespace {
bool matches_parameter_kind(const ProcessingParameterValue& value,ParameterValueKind kind) {
    switch(kind) {
    case ParameterValueKind::Boolean:return std::holds_alternative<bool>(value);
    case ParameterValueKind::Integer:case ParameterValueKind::Number:return std::holds_alternative<NumericLiteral>(value);
    case ParameterValueKind::String:case ParameterValueKind::WindowFunction:return std::holds_alternative<std::string>(value);
    case ParameterValueKind::NumericArray:return std::holds_alternative<NumericArray>(value);
    case ParameterValueKind::FrameType:return false;
    }
    return false;
}
DType literal_dtype(const NumericLiteral& value) {
    return std::visit([](auto v){
        using T=decltype(v);
        if constexpr(std::is_same_v<T,std::int64_t>)return DType::Int64;
        else if constexpr(std::is_same_v<T,std::uint64_t>)return DType::UInt64;
        else if constexpr(std::is_same_v<T,float>)return DType::Float32;
        else return DType::Float64;
    },value);
}
void update_number_dtype(ConfiguredProcessingNode& node,std::string_view key,const ProcessingParameterValue& value) {
    if(node.kind!="Number" || key!="value")return;
    if(!numeric_editor::set_dtype(node,PortDirection::Output,0,literal_dtype(std::get<NumericLiteral>(value))))
        throw std::invalid_argument("number type");
}
QString parameter_choice_text(const ProcessingParameterValue& value) {
    const auto* number=std::get_if<NumericLiteral>(&value);
    return number?QString::number(std::visit([](auto v){return double(v);},*number),'g',16):QString::fromStdString(std::get<std::string>(value));
}
std::optional<int> parameter_literal_type(const ConfiguredProcessingNode& node,const ParameterDescriptor& descriptor,const ProcessingParameterValue& value) {
    if(descriptor.value_kind==ParameterValueKind::Integer)return application::editor_graph::numeric_constant_kind(node.kind)?1:0;
    if(descriptor.value_kind==ParameterValueKind::Number && !application::editor_graph::numeric_constant_kind(node.kind))return int(std::get<NumericLiteral>(value).index());
    return std::nullopt;
}
NumericArray parse_parameter_array(const QString& text) {
    NumericArray value;
    if(application::editor_storage::parse_numeric_array(text.toStdString(),value)!=Status::ok)throw std::invalid_argument("array values");
    return value;
}
}
ProcessingParameterValue NodeParameterModel::parameterValue(const ParameterDescriptor& descriptor) const {
    const auto* endpoint=std::get_if<EndpointProcessingParameters>(&_node.parameters);
    const auto& values=endpoint?endpoint->values:std::get<TransformProcessingParameters>(_node.parameters).values;
    const auto found=std::find_if(values.begin(),values.end(),[&](const auto& p){return p.key==descriptor.key;});
    if(found!=values.end())return found->value;
    if(descriptor.value_kind==ParameterValueKind::Integer)return NumericLiteral{std::int64_t(descriptor.default_number)};
    if(descriptor.value_kind==ParameterValueKind::Number)return NumericLiteral{descriptor.default_number};
    if(descriptor.value_kind==ParameterValueKind::Boolean)return descriptor.default_number!=0;
    if(descriptor.value_kind==ParameterValueKind::NumericArray)return NumericArray{std::vector<float>(descriptor.default_array.begin(),descriptor.default_array.end())};
    return std::string(descriptor.default_text);
}
void NodeParameterModel::putParameter(ConfiguredProcessingNode& n,std::string_view key,ProcessingParameterValue value) {
    update_number_dtype(n,key,value);
    auto* endpoint=std::get_if<EndpointProcessingParameters>(&n.parameters);
    auto& values=endpoint?endpoint->values:std::get<TransformProcessingParameters>(n.parameters).values;
    const auto found=std::find_if(values.begin(),values.end(),[&](const auto& p){return p.key==key;});
    if(found==values.end())values.push_back({std::string(key),std::move(value)});else found->value=std::move(value);
}
namespace {
bool streamed_onset_field(const ConfiguredProcessingNode& node,std::string_view key) {
    if(node.kind!="OnsetStrength" || node.inputs.empty())return false;
    const auto input=node.inputs.front().contract.view();const auto* numeric=std::get_if<NumericContract>(&input);
    if(!numeric || numeric->shape.rank!=Rank::Vector)return false;
    constexpr std::string_view batch_only[]{"n_fft","hop_length","center","detrend","aggregate"};
    return std::find(std::begin(batch_only),std::end(batch_only),key)!=std::end(batch_only);
}
bool matrix_offset_available(const ConfiguredProcessingNode& node) {
    const ResolvedProcessingNode resolved{node.id,node.kind,NodeRole::Processor,ProcessingOperation::Transform,
        node.inputs,node.outputs,&node.parameters,node.enabled};
    ProcessingParameterView field;
    if(resolve_processing_parameter(resolved,"method",field)!=Status::ok)return false;
    const auto* number=std::get_if<NumericLiteral>(&field);
    return number && std::visit([](auto value){return matrix_center_method(double(value))==MatrixCenterMethod::ManualOffset;},*number);
}
bool extraction_field_visible(std::string_view key,bool axis) {
    if(key=="mode")return true;
    constexpr std::array scalar{std::string_view{"channel_index"},std::string_view{"index"},std::string_view{"column"}};
    const bool element=std::find(scalar.begin(),scalar.end(),key)!=scalar.end();
    return axis?!element:element;
}
}
bool NodeParameterModel::specializedParameterVisible(const ParameterDescriptor& descriptor) const {
    if(_node.kind=="IndexExtract")return extraction_field_visible(descriptor.key,parameterNumber(NodeKind::IndexExtract,"mode")==1);
    if(_node.kind=="Mel" && parameterNumber(NodeKind::Mel,"fft_size")>0)
        return descriptor.key!="bin_hz" && descriptor.key!="frequencies_hz";
    const bool temporal=_node.kind=="TempoEstimate" || _node.kind=="DynamicBeatPath";
    if(temporal && parameterNumber(*node_kind(_node.kind),"sample_rate")>0)
        return descriptor.key!="frame_rate" && descriptor.key!="input_rate";
    return !streamed_onset_field(_node,descriptor.key);
}

bool NodeParameterModel::parameterVisible(const ParameterDescriptor& descriptor) const {
    if(descriptor.classification!=ParameterClassification::Processing || descriptor.key=="enabled" || descriptor.value_kind==ParameterValueKind::FrameType)return false;
    if(_bound_parameters.contains(QString::fromUtf8(descriptor.key.data(),int(descriptor.key.size()))))return false;
    if(_node.kind=="AudioSource" && descriptor.key=="sample_rate")return false;
    if(_node.kind=="InputSelector" && descriptor.key=="channels_per_stream")return false;
    if(descriptor.key=="window_coefficients")return false;
    return specializedParameterVisible(descriptor);
}
void NodeParameterModel::append_registered_fields() {
    const auto kind=node_kind(_node.kind);
    if(!std::holds_alternative<EndpointProcessingParameters>(_node.parameters) &&
       !std::holds_alternative<TransformProcessingParameters>(_node.parameters))return;
    const auto descriptors=kind?parameter_descriptors(*kind):std::span<const ParameterDescriptor>(_research_parameters);
    if(_fixed_source_contract)_field_section=Section::Processing;
    for(const auto& descriptor:descriptors)if(parameterVisible(descriptor))appendParameterField(descriptor);
}
void NodeParameterModel::appendParameterField(const ParameterDescriptor& descriptor) {
    const auto key=QString::fromUtf8(descriptor.key.data(),int(descriptor.key.size()));
    const auto title=numeric_editor::parameter_title(key,QString::fromStdString(_node.kind));
    if(!matches_parameter_kind(parameterValue(descriptor),descriptor.value_kind)) {
        appendInvalidParameter(title,key);
        return;
    }
    const auto spec=numeric_editor::parameter_choices(_node,key);
    if(!spec.values.empty())appendParameterChoice(descriptor,title,spec.values,spec.labels);
    else appendParameterValue(descriptor,title);
    configureParameterAvailability(descriptor);
}
void NodeParameterModel::appendInvalidParameter(const QString& title,const QString& key) {
    auto field=makeField(title,key,Editor::Caption);
    field.pinnable=false;
    field.translate_value=true;
    field.read=[]()->Value{return QStringLiteral("Invalid parameters");};
    _fields.push_back(std::move(field));
}
void NodeParameterModel::configureParameterAvailability(const ParameterDescriptor& descriptor) {
    auto& field=_fields.back();
    if(const auto bounds=processing_parameter_numeric_bounds(_node,descriptor.key)){field.numeric_minimum=bounds->minimum;field.numeric_maximum=bounds->maximum;}
    else if(_fixed_source_contract && field.editor==Editor::Literal) {
        field.numeric_minimum=descriptor.minimum;
        field.numeric_maximum=descriptor.maximum;
    }
    if(_node.kind=="MatrixCenter" && descriptor.key=="offset")field.available=[this]{return matrix_offset_available(_node);};
    field.help=numeric_editor::parameter_help(QString::fromStdString(_node.kind),field.key);
}

void NodeParameterModel::appendParameterChoice(const ParameterDescriptor& descriptor,const QString& title,const QStringList& values,const QStringList& labels) {
    const auto key=QString::fromUtf8(descriptor.key.data(),int(descriptor.key.size()));
    auto f=makeField(title,key,Editor::Choice);
    for(int i=0;i<values.size();++i)f.options.push_back({labels.value(i,values[i]),i,true});
    f.read=[this,descriptor,values]()->Value{return int(values.indexOf(parameter_choice_text(parameterValue(descriptor))));};
    f.write=[this,descriptor,values](const Value& value){return writeParameterChoice(descriptor,values,std::get<int>(value));};
    _fields.push_back(std::move(f));
}
bool NodeParameterModel::writeParameterChoice(const ParameterDescriptor& descriptor,const QStringList& values,int index) {
    if(index<0 || index>=values.size())return false;
    auto node=_node;
    if(descriptor.value_kind==ParameterValueKind::Integer)putParameter(node,descriptor.key,NumericLiteral{values[index].toLongLong()});
    else putParameter(node,descriptor.key,values[index].toStdString());
    return commit(std::move(node));
}
void NodeParameterModel::appendBooleanParameter(const ParameterDescriptor& descriptor,const QString& title,const QString& key) {
    boolean(title,key,[this,descriptor](const auto&){return std::get<bool>(parameterValue(descriptor));},
        [key](auto& node,bool value){putParameter(node,key.toStdString(),value);});
}
void NodeParameterModel::appendTextParameter(const ParameterDescriptor& descriptor,const QString& title,const QString& key) {
    const bool array=descriptor.value_kind==ParameterValueKind::NumericArray;
    text(title,key,[this,descriptor,array](const auto&){
        const auto value=parameterValue(descriptor);
        return array?numeric_editor::numeric_array_text(std::get<NumericArray>(value)):QString::fromStdString(std::get<std::string>(value));
    },[key,array](auto& node,const QString& value){
        if(array)putParameter(node,key.toStdString(),parse_parameter_array(value));
        else putParameter(node,key.toStdString(),value.toStdString());
    });
}
void NodeParameterModel::appendNonNumericParameter(const ParameterDescriptor& descriptor,const QString& title,const QString& key) {
    if(descriptor.value_kind==ParameterValueKind::Boolean)appendBooleanParameter(descriptor,title,key);
    else appendTextParameter(descriptor,title,key);
}
void NodeParameterModel::appendParameterValue(const ParameterDescriptor& descriptor,const QString& title) {
    const auto key=QString::fromUtf8(descriptor.key.data(),int(descriptor.key.size()));
    auto get=[this,descriptor](const auto&){return parameterValue(descriptor);};
    auto put=[key](auto& n,ProcessingParameterValue value){putParameter(n,key.toStdString(),std::move(value));};
    if(descriptor.value_kind==ParameterValueKind::Integer || descriptor.value_kind==ParameterValueKind::Number){
        literal(title,key,[get](const auto& n){return std::get<NumericLiteral>(get(n));},[put](auto& n,NumericLiteral v){put(n,v);},parameter_literal_type(_node,descriptor,parameterValue(descriptor)));
    }else appendNonNumericParameter(descriptor,title,key);
}
