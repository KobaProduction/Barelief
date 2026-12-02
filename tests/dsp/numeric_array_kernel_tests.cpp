#include <dsp_kernels/array_math.h>
#include <dsp_kernels/array_transform.h>
#include <dsp_kernels/fourier_transform.h>
#include <dsp_kernels/prepared_resampler.h>

#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <type_traits>

namespace {
using namespace dsp_kernels;
using namespace signal_contracts;

void require(bool condition,const char* scenario) {
    if(condition)return;
    std::cerr << scenario << '\n';
    std::exit(1);
}

void arithmetic_uses_explicit_lane_order() {
    const std::array input{6.f,4.f, 3.f,-0.f, -2.f,1.f};
    ArrayMathOptions options{ArrayMath::Add,2,3,0,0,{}};
    double result=0;
    require(array_math_at(options,input,0,result)==Status::ok && result==7,"sum lane-major column 0");
    require(array_math_at(options,input,1,result)==Status::ok && result==5,"sum lane-major column 1");
    options.floor=4;
    require(array_math_at(options,input,1,result)==Status::ok && result==4,"floor uses the declared reference, before sum correction");

    options={ArrayMath::Divide,2,2,0,0,{}};
    require(array_math_at(options,input,0,result)==Status::ok && result==2,"left lane is the numerator");
    require(array_math_at(options,input,1,result)==Status::invalid_argument && result==2,"negative zero denominator preserves result");
    options.left_lane=1;
    require(array_math_at(options,input,0,result)==Status::ok && result==0.5,"reversed numerator changes quotient");
    options.operation=ArrayMath::Subtract;
    require(array_math_at(options,input,0,result)==Status::ok && result==-3,"subtraction respects the selected left lane");
}

void arithmetic_handles_large_and_invalid_operands() {
    const std::array factors{0x1p800,0x1p800,0x1p-500,0x1p-500};
    ArrayMathOptions options{ArrayMath::Multiply,1,4,0,0,{}};
    double result=0;
    require(array_math_at(options,factors,0,result)==Status::ok && result==0x1p600,"scaled product recovers from intermediate overflow");
    options.lane_count=2;
    require(array_math_at(options,factors,0,result)==Status::overflow && result==0x1p600,"unrepresentable product preserves result");
    const std::array invalid{1.0,std::numeric_limits<double>::quiet_NaN()};
    require(array_math_at(options,invalid,0,result)==Status::invalid_argument && result==0x1p600,"nonfinite input rejected");
    require(array_math_at(options,factors,1,result)==Status::invalid_argument,"lane stride bounds the selected column");
}
void float32_prefix_is_bit_exact() {
    constexpr auto tiny=std::numeric_limits<float>::denorm_min();
    constexpr auto maximum=std::numeric_limits<float>::max();
    const std::array inputs{1.25f,-0.f,0.f,tiny,maximum,1.f, 2.f,3.f,-4.f,-.5f,1.f,2.f};
    const std::array expected{2.5f,-0.f,-0.f,-0.f,maximum};
    std::array<float,5> output{};
    const ArrayMathOptions options{ArrayMath::Multiply,6,2,0,0,{}};
    require(array_math_float32(options,inputs,output)==Status::ok,"write shortened Float32 output with padded lanes");
    for(std::size_t i=0;i<output.size();++i)
        require(std::bit_cast<std::uint32_t>(output[i])==std::bit_cast<std::uint32_t>(expected[i]),"preserve exact Float32 product bits");
}
void float32_batch_rejects_invalid_columns() {
    std::array operands{1.f,std::numeric_limits<float>::max(),3.f, 2.f,2.f,2.f};
    std::array output{9.f,9.f,9.f};
    const ArrayMathOptions options{ArrayMath::Multiply,3,2,0,0,{}};
    require(array_math_float32(options,operands,output)==Status::overflow && output==std::array{2.f,9.f,9.f},"overflow leaves failing column and suffix untouched");
    operands[1]=std::numeric_limits<float>::quiet_NaN();
    require(array_math_float32(options,operands,output)==Status::invalid_argument,"reject NaN operand");
    require(array_math_float32(options,operands,std::span(operands).subspan(1,3))==Status::invalid_argument && std::isnan(operands[1]),"reject aliased output before modifying operands");
    require(array_math_float32(options,std::span(operands).first(5),output)==Status::invalid_argument,"reject incomplete lane storage");
}

NumericContract matrix(std::size_t rows,std::size_t columns,DType dtype=DType::UInt64) {
    static constexpr std::array<std::uint32_t,1> channels{0};
    NumericContract contract;
    contract.dtype=dtype;
    contract.shape={Rank::Matrix,{Axis::Declared,Axis::Component},{{{rows,rows},{columns,columns}}}};
    contract.channel_order=channels;
    return contract;
}

constexpr std::uint64_t high=UINT64_C(0x8000000000000001);

struct MatrixSource {
    NumericContract contract=matrix(2,3);
    PlaneLayout plane{0,{3*sizeof(std::uint64_t),sizeof(std::uint64_t)}};
    std::array<std::uint64_t,6> values{high,2,3,4,5,6};
    NumericView view() const noexcept {return {&contract,std::as_bytes(std::span(values)),std::span(&plane,1),{2,3},{},{}};}
};

template<std::size_t Rows,std::size_t Columns,class Sample=std::uint64_t>
struct MatrixDestination {
    NumericContract contract=matrix(Rows,Columns,std::is_same_v<Sample,float>?DType::Float32:DType::UInt64);
    PlaneLayout plane{0,{Columns*sizeof(Sample),sizeof(Sample)}};
    std::array<Sample,Rows*Columns> values{};
    MutableNumericView view() noexcept {return {&contract,std::as_writable_bytes(std::span(values)),std::span(&plane,1),{Rows,Columns},{},{}};}
};

void copy_float32_vector_uses_actual_extent_and_layout() {
    static constexpr std::array<std::uint32_t,1> channels{0};
    constexpr auto width=sizeof(std::uint32_t);
    constexpr std::uint32_t guard=0xffffffffu,negative_zero=0x80000000u,nan_payload=0x7fc01234u,tiny=1u;
    NumericContract contract;
    contract.semantic=Semantic::Numeric;
    contract.shape={Rank::Vector,{Axis::Declared,Axis::None},{{{0,4},{1,1}}}};
    contract.channel_order=channels;
    contract.representation.alignment=alignof(std::uint32_t);

    const PlaneLayout packed_source{width,{width,0}},strided_source{width,{2*width,0}};
    const PlaneLayout packed_target{2*width,{width,0}},strided_target{2*width,{2*width,0}};
    const std::array<std::uint32_t,9> packed{0,negative_zero,nan_payload,tiny,0,0,0,0,0};
    const std::array<std::uint32_t,9> strided{0,negative_zero,0,nan_payload,0,tiny,0,0,0};
    const std::array<std::uint32_t,9> packed_expected{guard,guard,negative_zero,nan_payload,tiny,guard,guard,guard,guard};
    const std::array<std::uint32_t,9> strided_expected{guard,guard,negative_zero,guard,nan_payload,guard,tiny,guard,guard};
    std::array<std::uint32_t,9> destination;
    const auto copy=[&](const auto& words,const PlaneLayout& from,const PlaneLayout& to) {
        destination.fill(guard);
        const NumericView input{&contract,std::as_bytes(std::span(words)),std::span(&from,1),{3,1},{},{}};
        MutableNumericView output{&contract,std::as_writable_bytes(std::span(destination)),std::span(&to,1),{3,1},{},{}};
        return copy_numeric_array(input,output);
    };
    require(copy(packed,packed_source,packed_target)==Status::ok && destination==packed_expected,
            "packed Float32 copy preserves bits and writes only the actual extent at the destination offset");
    require(copy(strided,strided_source,packed_target)==Status::ok && destination==packed_expected,
            "Float32 copy falls back to logical values for a strided source");
    require(copy(packed,packed_source,strided_target)==Status::ok && destination==strided_expected,
            "Float32 copy preserves the gaps in a strided destination");
}

void transpose_preserves_uint64_bits() {
    const MatrixSource source;
    MatrixDestination<3,2> target;
    auto output=target.view();
    require(copy_numeric_array(source.view(),output,true)==Status::ok,"transpose accepts swapped shape");
    require(target.values==std::array<std::uint64_t,6>{high,4,2,5,3,6},"transpose preserves logical rows and all integer bits");
    require(copy_numeric_array(source.view(),output)==Status::incompatible_contract,"plain copy requires the original shape");
}

void extraction_honors_indices_and_padding() {
    const MatrixSource source;
    MatrixDestination<2,5> target;
    auto output=target.view();
    const std::array indices{-1.f,0.f,-1.f};
    ArraySelection selection{1,0,0,1,0,5,dsp_kernels::ArrayPadding::Constant,false,indices};
    std::uint64_t padding=0;
    require(array_constant_bits(target.contract,NumericLiteral{UINT64_MAX},padding)==Status::ok && padding==UINT64_MAX,
            "UInt64 padding encodes without a Float64 round trip");
    require(extract_numeric_array(source.view(),output,selection,padding)==Status::ok,"extract reordered columns with constant padding");
    require(target.values==std::array<std::uint64_t,10>{padding,3,high,3,padding,padding,6,4,6,padding},
            "negative indices and trailing expansion apply independently per row");
    selection.padding=dsp_kernels::ArrayPadding::Edge;
    require(extract_numeric_array(source.view(),output,selection,padding)==Status::ok,"extract with edge padding");
    require(target.values==std::array<std::uint64_t,10>{3,3,high,3,3,6,6,4,6,6},"padding repeats selected edges");
    selection.output_length=3;
    std::size_t length=88;
    require(!array_selection_length(selection,3,length) && length==88,"output length cannot truncate selected values or padding");
}

void center_and_window_each_row_independently() {
    MatrixDestination<2,3,float> source;
    MatrixDestination<2,3,float> target;
    source.values={0.f,3.f,9.f,-3.f,-3.f,3.f};
    auto output=target.view();
    const auto input=source.view().view();
    require(center_float32_rows(input,output,RowCenter::Mean)==Status::ok,"center rows by their own mean");
    require(target.values==std::array{-4.f,-1.f,5.f,-2.f,-2.f,4.f},"row mean preserves relative offsets");
    require(center_float32_rows(input,output,RowCenter::Midrange)==Status::ok,"center rows by their own midrange");
    require(target.values==std::array{-4.5f,-1.5f,4.5f,-3.f,-3.f,3.f},"midrange uses per-row endpoints");
    const std::array coefficients{.5f,2.f,0.f};
    require(window_float32_rows(input,output,coefficients)==Status::ok,"apply an explicit window across columns");
    require(target.values==std::array{0.f,6.f,0.f,-1.5f,-6.f,0.f},"each row uses the same coefficients");
}

void resampler_starts_on_the_rational_output_grid(std::int64_t first,std::int64_t output_tick,float first_sample) {
    PreparedResampler resampler;
    require(resampler.prepare({ResamplerMode::LinearDiagnostic,48000,32000,1,5}),"prepare linear resampler");
    require(resampler.start_at_input_tick(first)==Status::ok && resampler.anchor_ticks()==output_tick,"anchor on first output tick at or after input");
    const std::array ramp{float(first),float(first+1),float(first+2),float(first+3)};
    std::array<float,8> output{};
    std::size_t count=0;
    require(resampler.process(ramp,ramp.size(),ramp.size(),output,output.size(),count),"process a ramp with fractional grid origin");
    require(count && output[0]==first_sample,"first output sample evaluates the ramp at its published tick");
}

void resampler_bounds_the_anchor_tick() {
    PreparedResampler resampler;
    require(resampler.prepare({ResamplerMode::LinearDiagnostic,48000,96000,1,5}),"prepare 2x resampler");
    require(resampler.start_at_input_tick(INT64_MAX)==Status::overflow && !resampler.anchored(),"overflow leaves resampler unanchored");
    require(resampler.start_at_input_tick(INT64_MIN/2)==Status::ok && resampler.anchor_ticks()==INT64_MIN,"exact minimum output tick is valid");
}

class ComplexPairBackend final:public FourierBackend {
public:
    explicit ComplexPairBackend(FourierBackendRequest request):request_(request) {}
    bool process(std::span<const float> input,std::span<float> output) noexcept override {
        if(!fourier_backend_call_valid(request_,input,output))return false;
        const float scale=request_.transform==FourierBackendTransform::ComplexInverse?0.5f:1.f;
        output[0]=(input[0]+input[2])*scale;
        output[1]=(input[1]+input[3])*scale;
        output[2]=(input[0]-input[2])*scale;
        output[3]=(input[1]-input[3])*scale;
        return true;
    }
    FourierBackendResources resources() const noexcept override {return {sizeof(*this),sizeof(*this),0,0};}
    std::unique_ptr<FourierBackend> clone() const override {return std::make_unique<ComplexPairBackend>(*this);}
private:
    FourierBackendRequest request_;
};

class ComplexPairFactory final:public FourierBackendFactory {
public:
    const char* id() const noexcept override {return "test-complex-pair";}
    bool query(FourierBackendRequest request,FourierBackendResources& resources) const noexcept override {
        using Direction=FourierBackendTransform;
        if(request.samples!=2 || (request.transform!=Direction::ComplexForward && request.transform!=Direction::ComplexInverse))return false;
        resources={sizeof(ComplexPairBackend),sizeof(ComplexPairBackend),0,0};
        return true;
    }
    std::unique_ptr<FourierBackend> prepare(FourierBackendRequest request) const override {
        FourierBackendResources ignored;
        if(!query(request,ignored))return {};
        return std::make_unique<ComplexPairBackend>(request);
    }
};

void split_fourier_provider_matches_builtin_transform() {
    const ComplexPairFactory factory;
    const std::array time_real{2.f,4.f},time_imaginary{6.f,8.f};
    const std::array frequency_real{6.f,-2.f},frequency_imaginary{14.f,-2.f};
    const std::array<const FourierBackendFactory*,2> providers{nullptr,&factory};
    for(const auto* selected:providers){
        PreparedFourierTransform transform;
        std::array<float,4> result{};
        require(transform.prepare(2,selected),"prepare both complex transform directions");
        require(transform.process(time_real,time_imaginary,result),"pack two split complex lanes");
        require(result==std::array{6.f,14.f,-2.f,-2.f},"forward packing and coefficient order");
        require(transform.process(frequency_real,frequency_imaginary,result,true),"use the selected inverse");
        require(result==std::array{2.f,6.f,4.f,8.f},"inverse applies 1/N exactly once");
        require(transform.process(time_real,{},result),"absent imaginary lane denotes zero");
        require(result==std::array{6.f,0.f,-2.f,0.f},"zero-filled complex lanes");
    }
}

void split_fourier_rejects_aliased_staging() {
    const ComplexPairFactory factory;
    PreparedFourierBackend transform;
    const FourierBackendRequest request{2,FourierBackendTransform::ComplexForward};
    require(transform.prepare(request,factory),"prepare named complex provider");
    std::array<float,4> staging{1.f,2.f,3.f,4.f},output{8.f,8.f,8.f,8.f};
    const auto real=std::span<const float>(staging).first(2);
    require(!transform.process_split(real,{},staging,output),"staging may not overwrite split inputs while packing");
    require(staging==std::array{1.f,2.f,3.f,4.f} && output==std::array{8.f,8.f,8.f,8.f},
            "rejected split call preserves input and output");
}

}

int main() {
    arithmetic_uses_explicit_lane_order();
    arithmetic_handles_large_and_invalid_operands();
    float32_prefix_is_bit_exact();
    float32_batch_rejects_invalid_columns();
    copy_float32_vector_uses_actual_extent_and_layout();
    transpose_preserves_uint64_bits();
    extraction_honors_indices_and_padding();
    center_and_window_each_row_independently();
    resampler_starts_on_the_rational_output_grid(1,1,1.5f);
    resampler_starts_on_the_rational_output_grid(-2,-1,-1.5f);
    resampler_bounds_the_anchor_tick();
    split_fourier_provider_matches_builtin_transform();
    split_fourier_rejects_aliased_staging();
}
