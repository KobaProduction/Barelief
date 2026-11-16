#include <domain/numeric/temporal_operations.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace domain {
using namespace signal_contracts;
namespace {
using C=ParameterClassification;using V=ParameterValueKind;
constexpr ParameterDescriptor rates[]{
    {"input_rate",C::Processing,V::Number,.000001,192000,120,{}},
    {"sample_rate",C::Processing,V::Number,0,192000,0,{}},
    {"hop_samples",C::Processing,V::Integer,1,65536,512,{}},
    {"input_origin_s",C::Processing,V::Number,-1e9,1e9,0,{}}};
constexpr ParameterDescriptor windows[]{
    {"window_length",C::Processing,V::Integer,2,16384,384,{}},
    {"hop",C::Processing,V::Integer,1,65536,1,{}},
    {"function",C::Processing,V::WindowFunction,0,0,0,"hann"},
    {"coefficients",C::Processing,V::NumericArray,0,0,0,{}},
    {"periodic",C::Processing,V::Boolean,0,1,1,{}},
    {"center",C::Processing,V::Boolean,0,1,1,{}},
    {"tail",C::Processing,V::Integer,0,3,0,{}},
    {"odd_center_ceil",C::Processing,V::Boolean,0,1,0,{}},
    {"empty_centered_frame",C::Processing,V::Boolean,0,1,0,{}}};
constexpr ParameterDescriptor sequence_ramp[]{{"acf_padding",C::Processing,V::Integer,0,4,1,{}}};
constexpr ParameterDescriptor sequence_acf_fft[]{
    {"acf_fft_size",C::Processing,V::Integer,0,65536,0,{}},
    {"acf_fft_length",C::Processing,V::Integer,0,1,1,{}}};
constexpr ParameterDescriptor correlation[]{
    {"spectrum_divisor",C::Processing,V::Number,1e-20,1e20,1,{}},
    {"spectral_exponent",C::Processing,V::Number,.000001,16,2,{}},
    {"inverse_scale",C::Processing,V::Number,1e-20,1e20,1,{}},
    {"correlation_normalization",C::Processing,V::Integer,0,2,0,{}},
    {"inverse_output",C::Processing,V::Integer,0,1,0,{}},
    {"transform",C::Processing,V::Integer,0,2,2,{}}};
constexpr ParameterDescriptor normalization[]{
    {"normalization",C::Processing,V::Integer,0,4,1,{}},
    {"norm_exponent",C::Processing,V::Number,.000001,32,2,{}}};
constexpr ParameterDescriptor sequence[]{
    {"method",C::Processing,V::Integer,0,2,0,{}},
    {"interpolation_kind",C::Processing,V::Integer,0,8,0,{}},
    {"spline_order",C::Processing,V::Integer,0,16,1,{}},
    {"fill_below",C::Processing,V::Number,-1e30,1e30,0,{}},
    {"fill_above",C::Processing,V::Number,-1e30,1e30,0,{}},
    {"extrapolate",C::Processing,V::Boolean,0,1,0,{}},
    {"bounds_error",C::Processing,V::Boolean,0,1,0,{}},
    {"keep_infinite_coordinates",C::Processing,V::Boolean,0,1,0,{}},
    {"source_linear",C::Processing,V::Boolean,0,1,0,{}}};
template<std::size_t A,std::size_t B>
constexpr auto join(const ParameterDescriptor (&a)[A],const ParameterDescriptor (&b)[B]) {
    std::array<ParameterDescriptor,A+B> result{};
    std::copy_n(a,A,result.begin());std::copy_n(b,B,result.begin()+A);return result;
}
template<std::size_t A,std::size_t B>
constexpr auto join(const std::array<ParameterDescriptor,A>& a,const ParameterDescriptor (&b)[B]) {
    std::array<ParameterDescriptor,A+B> result{};
    std::copy(a.begin(),a.end(),result.begin());std::copy_n(b,B,result.begin()+A);return result;
}
template<std::size_t N,std::size_t A>
constexpr auto prefix(const ParameterDescriptor (&a)[A]) {
    static_assert(N<=A);std::array<ParameterDescriptor,N> result{};
    std::copy_n(a,N,result.begin());return result;
}
template<std::size_t A,std::size_t B>
constexpr auto join(const ParameterDescriptor (&a)[A],const std::array<ParameterDescriptor,B>& b) {
    std::array<ParameterDescriptor,A+B> result{};
    std::copy_n(a,A,result.begin());std::copy(b.begin(),b.end(),result.begin()+A);return result;
}
constexpr auto sequence_windows=prefix<8>(windows);
constexpr auto sequence_parameters=join(join(join(join(join(join(rates,sequence_windows),sequence_ramp),sequence_acf_fft),correlation),normalization),sequence);

const ParameterDescriptor* descriptor(std::string_view key) noexcept {
    const auto descriptors=tempogram_sequence_parameters();
    const auto found=std::find_if(descriptors.begin(),descriptors.end(),[&](const auto& value){return value.key==key;});
    return found==descriptors.end()?nullptr:&*found;
}
template<class T> bool number(const ResolvedProcessingNode& node,std::string_view key,T& result) noexcept {
    ProcessingParameterView value;
    if(resolve_processing_parameter(node,key,value)!=Status::ok)return false;
    const auto* literal=std::get_if<NumericLiteral>(&value);const auto* rule=descriptor(key);
    if(!literal || !rule)return false;
    const auto n=std::visit([](auto v){return double(v);},*literal);
    if(!std::isfinite(n) || n<rule->minimum || n>rule->maximum || (rule->value_kind==V::Integer && std::floor(n)!=n))return false;
    result=T(n);return true;
}
bool flag(const ResolvedProcessingNode& node,std::string_view key,bool& result) noexcept {
    ProcessingParameterView value;if(resolve_processing_parameter(node,key,value)!=Status::ok)return false;
    const auto* p=std::get_if<bool>(&value);if(!p)return false;
    result=*p;return true;
}
bool window_coefficients(const ResolvedProcessingNode& n,TemporalOperationParameters& p) noexcept {
    ProcessingParameterView function,coefficients;
    if(resolve_processing_parameter(n,"function",function)!=Status::ok || resolve_processing_parameter(n,"coefficients",coefficients)!=Status::ok)return false;
    const auto* text=std::get_if<std::string_view>(&function);const auto* values=std::get_if<std::span<const float>>(&coefficients);
    if(!text || !parse_window_function(*text,p.function) || !values)return false;
    p.coefficients=*values;
    return (p.coefficients.empty() || p.coefficients.size()==p.window_length) &&
        std::all_of(p.coefficients.begin(),p.coefficients.end(),[](float x){return std::isfinite(x);});
}
bool window(const ResolvedProcessingNode& n,TemporalOperationParameters& p) noexcept {
    if(!number(n,"window_length",p.window_length) || !number(n,"hop",p.hop) || !number(n,"tail",p.tail) ||
       !flag(n,"center",p.center) || !flag(n,"periodic",p.periodic) || !flag(n,"odd_center_ceil",p.odd_center_ceil))return false;
    return window_coefficients(n,p) && !(p.center && p.tail==1) && !(!p.center && p.tail==2);
}
bool correlation_settings(const ResolvedProcessingNode& n,TemporalOperationParameters& p) noexcept {
    return number(n,"acf_fft_size",p.fft_size) && number(n,"acf_fft_length",p.fft_length) &&
        number(n,"spectrum_divisor",p.spectrum_divisor) && number(n,"spectral_exponent",p.spectral_exponent) && number(n,"inverse_scale",p.inverse_scale) &&
        number(n,"correlation_normalization",p.correlation_normalization) && number(n,"inverse_output",p.inverse_output) && number(n,"transform",p.transform);
}
bool interpolation_settings(const ResolvedProcessingNode& n,TemporalOperationParameters& p) noexcept {
    return number(n,"method",p.method) && number(n,"interpolation_kind",p.interpolation_kind) && number(n,"spline_order",p.spline_order) &&
        number(n,"fill_below",p.fill_below) && number(n,"fill_above",p.fill_above) && flag(n,"extrapolate",p.extrapolate) &&
        flag(n,"bounds_error",p.bounds_error) && flag(n,"keep_infinite_coordinates",p.keep_infinite_coordinates) && flag(n,"source_linear",p.source_linear);
}
NumericContract output_base(const NumericContract& input,Rank rank,std::size_t rows,std::size_t columns,Axis row_axis,Axis column_axis) noexcept {
    auto c=input;c.semantic=Semantic::Numeric;c.history_element=Semantic::Numeric;c.quantity=Quantity::Unspecified;c.unit=NumericUnit::Values;
    c.representation={};c.representation.alignment=alignof(float);c.dtype=DType::Float32;
    c.shape={rank,{row_axis,column_axis},{ExtentBounds{0,rows},ExtentBounds{columns,columns}}};
    c.coordinates={};return c;
}
void axis(NumericContract& c,std::size_t dimension,NumericUnit unit) noexcept {
    c.coordinates[dimension]={CoordinateMode::ExplicitFloat64LE,unit,{0,1},{0,1}};
}
NumericContract vector(const NumericContract& input,std::size_t size,Axis kind,NumericUnit unit) noexcept {
    auto c=output_base(input,Rank::Vector,size,1,kind,Axis::None);axis(c,0,unit);return c;
}
std::size_t sequence_frames(const TemporalOperationParameters& p,std::size_t count) noexcept {
    const auto frames=temporal_frame_count(p,count);
    return p.method==1?frames:std::min(count,frames);
}
NumericContract sequence_vector_contract(const NumericContract& input,const TemporalOperationParameters& p,std::size_t bins,std::size_t columns) noexcept {
    return vector(input,p.method?bins:columns-1,p.method?Axis::Bin:Axis::Time,p.method?NumericUnit::Hertz:NumericUnit::Seconds);
}

NumericContract sequence_contract(const NumericContract& input,const TemporalOperationParameters& p,PortId port) noexcept {
    const auto bins=p.window_length/2+1,columns=p.method?p.window_length/2+1:p.window_length;
    if(port==7)return sequence_vector_contract(input,p,bins,columns);
    const auto width=port==0?columns:(port==3 || port==4)?bins:p.window_length;
    const bool frequency=(port==0 && p.method) || port==3 || port==4;
    auto c=output_base(input,Rank::Matrix,sequence_frames(p,std::size_t(input.shape.extents[0].maximum)),width,Axis::Time,frequency?Axis::Bin:Axis::Time);
    axis(c,0,NumericUnit::Seconds);axis(c,1,frequency?NumericUnit::Hertz:NumericUnit::Seconds);return c;
}
bool close_coordinate(double a,double b) noexcept {
    return std::abs(a-b)<=8*std::numeric_limits<double>::epsilon()*std::max({1.,std::abs(a),std::abs(b)});
}
bool regular_coordinates(const AxisCoordinates& axis,const TemporalOperationParameters& p) noexcept {
    if(axis.mode!=CoordinateMode::Regular)return true;
    if(!axis.origin.denominator || !axis.step.denominator)return false;
    const bool seconds=axis.unit==NumericUnit::Seconds;
    return close_coordinate(double(axis.origin.numerator)/double(axis.origin.denominator),seconds?p.input_origin_s:0) &&
        close_coordinate(double(axis.step.numerator)/double(axis.step.denominator),seconds?1/p.input_rate:1);
}
bool native_input(const NumericContract& c) noexcept {
    return c.dtype==DType::Float32 && c.shape.rank==Rank::Vector && c.channel_order.size()==1 &&
        c.representation.encoding==StorageEncoding::Native && c.representation.layout==ChannelLayout::Planar &&
        !c.representation.valid_bits && c.representation.normalization==Normalization::None;
}
Status make_outputs(const NumericContract& input,const TemporalOperationParameters& p,std::vector<OwnedProcessingContract>& output) {
    std::vector<OwnedProcessingContract> result(8);
    for(PortId port=0;port<result.size();++port){
        const auto c=sequence_contract(input,p,port);
        if(!c.shape.extents[0].maximum)return Status::incompatible_contract;
        const auto status=own_processing_contract(c,FrameLimits{1,SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX},SIZE_MAX,result[port]);
        if(status!=Status::ok)return status;
    }
    output=std::move(result);return Status::ok;
}
}
std::span<const ParameterDescriptor> tempogram_sequence_parameters() noexcept {return sequence_parameters;}
namespace {
bool sequence_settings(const ResolvedProcessingNode& n,TemporalOperationParameters& p) noexcept {
    return number(n,"input_rate",p.input_rate) && number(n,"input_origin_s",p.input_origin_s) &&
        window(n,p) && number(n,"acf_padding",p.padding) && correlation_settings(n,p) && interpolation_settings(n,p) &&
        number(n,"normalization",p.normalization) && number(n,"norm_exponent",p.norm_exponent) &&
        (!p.fft_size || p.fft_size>=2*p.window_length-1);
}
}
bool tempogram_sequence_settings(const ResolvedProcessingNode& n,TemporalOperationParameters& output) noexcept {
    TemporalOperationParameters p;
    double fs=0;std::size_t hop=0;
    if(!sequence_settings(n,p) || !number(n,"sample_rate",fs) || !number(n,"hop_samples",hop) || !hop)return false;
    if(fs)p.input_rate=fs/double(hop);
    output=p;return true;
}
std::size_t temporal_frame_count(const TemporalOperationParameters& p,std::size_t count) noexcept {
    if(p.window_length<2 || p.window_length>16384 || !p.hop || p.hop>65536 || p.tail>3 || count>65536)return 0;
    if(!count)return p.empty_centered_frame && p.center && p.tail==0 && p.window_length%2==0?1:0;
    const auto offset=p.window_length/2+std::size_t(p.odd_center_ceil && p.window_length%2);
    if(p.tail==3)return 1+(count-1)/p.hop;
    if(p.tail==1)return std::min(count<=p.window_length?1:2+(count-p.window_length-1)/p.hop,1+(count-1)/p.hop);
    if(p.tail==2){const auto terminal=count+offset-p.window_length/2;return std::min(1+terminal/p.hop+std::size_t(terminal%p.hop!=0),1+(count+offset-1)/p.hop);}
    const auto padded=count+(p.center?offset+p.window_length/2:0);
    return padded<p.window_length?0:1+(padded-p.window_length)/p.hop;
}
bool temporal_input_contract(const NumericContract& c,const TemporalOperationParameters& p) noexcept {
    if(validate_contract(DataContract{c},FrameLimits{1,SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX,SIZE_MAX})!=Status::ok)return false;
    if(!native_input(c))return false;
    if(!c.shape.extents[0].maximum || c.shape.extents[0].maximum>65536 || c.shape.extents[0].minimum>c.shape.extents[0].maximum)return false;
    const auto& axis=c.coordinates[0];
    return (axis.mode==CoordinateMode::None || axis.unit==NumericUnit::Seconds || axis.unit==NumericUnit::Values || axis.unit==NumericUnit::Frames) && regular_coordinates(axis,p);
}
Status tempogram_sequence_contracts(const ConfiguredProcessingNode& node,const NumericContract& input,std::vector<OwnedProcessingContract>& output) noexcept {
    const ResolvedProcessingNode resolved{node.id,node.kind,NodeRole::Processor,ProcessingOperation::MusicTransform,node.inputs,node.outputs,&node.parameters,node.enabled};
    TemporalOperationParameters p;
    if(!tempogram_sequence_settings(resolved,p) || !temporal_input_contract(input,p))return Status::incompatible_contract;
#if defined(__cpp_exceptions)
    try {
#endif
        return make_outputs(input,p,output);
#if defined(__cpp_exceptions)
    } catch(const std::bad_alloc&){return Status::exhausted;}catch(const std::length_error&){return Status::exhausted;}
#endif
}
}
