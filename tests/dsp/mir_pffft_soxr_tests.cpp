#include "mir_test_cases.h"
// SPDX-License-Identifier: AGPL-3.0-or-later
#include "fourier_profile.h"
#include <dataflow_runtime/runtime.h>
#include <domain/graph/node_factory.h>
#include <dsp_kernels/detail/prepared_reference_fourier.h>
#include <dsp_kernels/dsp.h>
#include <pffft_backend.h>
#include <soxr_backend.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <complex>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <new>
#include <numbers>
#include <type_traits>

namespace {
using namespace dataflow_runtime;
using namespace domain;
using namespace dsp_kernels;
using namespace signal_contracts;
constexpr std::string_view pffft_id="pffft_soxr_483453_scalar";
constexpr std::size_t fft_size=128;
std::size_t allocations=0;

void require(bool condition,const char* message) {
    if(condition)return;
    std::fprintf(stderr,"PFFFT/SoXR integration: %s\n",message);
    std::abort();
}

template<class Sample>
std::vector<Sample> tones(std::size_t count) {
    constexpr std::array frequencies{1.0,2.5,5.0,9.0,15.0,23.0};
    std::vector<Sample> output(count);
    for(std::size_t i=0;i<count;++i) {
        double value=0;
        const double position=double(i)/double(count);
        for(std::size_t k=0;k<frequencies.size();++k)
            value+=std::sin(2*std::numbers::pi*frequencies[k]*position+.2*k)/(8+k);
        output[i]=Sample(value*(.5+.5*position));
    }
    return output;
}

template<class Sample>
std::complex<double> reference_bin(std::span<const Sample> input,std::size_t bin) {
    std::complex<double> sum{};
    for(std::size_t n=0;n<input.size();++n) {
        const double phase=-2*std::numbers::pi*double(bin*n)/double(input.size());
        sum+=double(input[n])*std::complex<double>{std::cos(phase),std::sin(phase)};
    }
    return sum;
}

template<class Sample>
bool prepare_fft(PreparedFourierBackend& plan,FourierBackendTransform transform,std::size_t size=fft_size) {
    const auto& factory=desktop_fourier::pffft_backend_factory();
    const FourierBackendRequest request{size,transform};
    FourierBackendResources required;
    const bool queried=std::is_same_v<Sample,double>?PreparedFourierBackend::query64(request,factory,required)
                                                  :PreparedFourierBackend::query(request,factory,required);
    if(!queried)return false;
    const bool prepared=std::is_same_v<Sample,double>?plan.prepare64(request,factory):plan.prepare(request,factory);
    return prepared && plan.resources().owned_bytes<=required.owned_bytes;
}

template<class Sample>
void verify_bins(const std::vector<Sample>& input,const std::vector<Sample>& packed) {
    constexpr double tolerance=std::is_same_v<Sample,double>?2e-12:5e-6;
    for(std::size_t k=0;k<=input.size()/2;++k) {
        const std::complex<double> actual{packed[2*k],packed[2*k+1]};
        require(std::abs(actual-reference_bin<Sample>(input,k))<tolerance,"ordered raw real forward output");
    }
    require(packed[1]==0 && packed.back()==0,"real endpoints have zero imaginary part");
}

template<class Sample>
void fft_roundtrip() {
    auto input=tones<Sample>(fft_size);
    std::vector<Sample> packed(fft_size+2),restored(fft_size);
    PreparedFourierBackend forward,inverse;
    require(prepare_fft<Sample>(forward,FourierBackendTransform::RealForward),"typed real forward plan and resources");
    require(prepare_fft<Sample>(inverse,FourierBackendTransform::RealInverse),"typed real inverse plan and resources");
    PreparedFourierBackend clone(forward);
    require(clone.state_compatible(forward),"cold clone retains provider, geometry and precision");
    const auto before=allocations;
    require(clone.process(input,packed),"prepared forward");
    require(inverse.process(packed,restored),"prepared normalized inverse");
    require(allocations==before,"prepared FFT execution allocates nothing");
    verify_bins(input,packed);
    constexpr double tolerance=std::is_same_v<Sample,double>?1e-14:2e-6;
    for(std::size_t i=0;i<input.size();++i)
        require(std::abs(input[i]-restored[i])<tolerance,"one inverse normalization");
    const auto retained_packing=packed;
    input[2]=std::numeric_limits<Sample>::infinity();
    require(!forward.process(input,packed) && packed==retained_packing,"nonfinite input leaves fourier output unchanged");
    packed[1]=Sample(1);
    const auto retained=restored;
    require(!inverse.process(packed,restored) && restored==retained,"non-real DC rejects before writing");
}

void fft_admission() {
    auto& factory=desktop_fourier::pffft_backend_factory();
    FourierBackendResources resources;
    require(factory.id()==pffft_id,"stable profile identity");
    require(!PreparedFourierBackend::query({16,FourierBackendTransform::RealForward},factory,resources),"reject smaller unsupported size");
    require(!PreparedFourierBackend::query64({96,FourierBackendTransform::RealForward},factory,resources),"reject non-power-of-two size");
    require(!PreparedFourierBackend::query({fft_size,FourierBackendTransform::ComplexForward},factory,resources),"reject unsupported complex route");
    PreparedFourierBackend forward,other;
    require(prepare_fft<double>(forward,FourierBackendTransform::RealForward),"prepare double plan");
    require(prepare_fft<float>(other,FourierBackendTransform::RealForward),"prepare float plan");
    require(!forward.state_compatible(other),"different precision cannot transfer state");
    std::array<float,fft_size> wrong{};
    std::array<float,fft_size+2> wrong_output{};
    require(!forward.process(wrong,wrong_output),"double plan does not silently narrow");
}

NumericRuntimeProfile profile() {
    NumericRuntimeProfile result{{16,16,8,16,65536,1048576,{8,4096,65536,4096,256,4096}},
        {{1048576,1048576,1048576,65536},0,8388608},{4096,8,65536,65536,262144},{true,true,true}};
    result.music_enabled=true;
    return result;
}

NumericContract graph_input_contract(DType dtype) {
    static constexpr std::array<std::uint32_t,1> channels{0};
    NumericContract input;
    input.dtype=dtype;
    input.channel_order=channels;
    input.clock={"pffft-test",{1,48000},48000};
    input.shape.rank=Rank::Vector;
    input.shape.axes={Axis::Sample,Axis::None};
    input.shape.extents={ExtentBounds{fft_size,fft_size},ExtentBounds{}};
    input.representation.alignment=dtype==DType::Float64?alignof(double):alignof(float);
    return input;
}

ConfiguredProcessingNode graph_input_node(DType dtype) {
    OwnedProcessingContract owned;
    require(own_processing_contract(graph_input_contract(dtype),profile().admission.frame,65536,owned)==Status::ok,
        "own typed graph input");
    ConfiguredProcessingNode source;
    source.id=1;
    source.kind="NetworkInput";
    source.parameters=EndpointProcessingParameters{{{"sample_rate",NumericLiteral{std::uint64_t{48000}}}}};
    source.outputs={{0,PortDirection::Output,std::move(owned)}};
    return source;
}

NumericProcessingGraph graph(DType dtype) {
    NumericProcessingGraph result;
    result.graph_id="pffft-named-real-fourier";
    auto source=graph_input_node(dtype);
    ConfiguredProcessingNode transform;
    require(bool(make_processing_node("RealFourier",2,profile().admission,transform)),"make existing RealFourier node");
    transform.inputs={{0,PortDirection::Input,source.outputs[0].contract}};
    transform.parameters=TransformProcessingParameters{{{"fft_size",NumericLiteral{std::uint64_t{fft_size}}},
        {"backend_id",std::string(pffft_id)}}};
    require(bool(derive_processing_node_contracts(transform,profile().admission)),"derive RealFourier ports");
    result.nodes={std::move(source),std::move(transform)};
    result.edges={{1,2,0,0}};
    return result;
}

struct GraphOutput {
    std::array<bool,2> published{};
    static void observe(void* context,const NumericPortFrameView& item) {
        if(item.identity.node!=2 || item.status==Status::unavailable)return;
        auto& seen=*static_cast<GraphOutput*>(context);
        require(item.status==Status::ok && item.frame.stamp.available,"RealFourier publishes valid frame");
        const auto& output=std::get<NumericView>(item.frame.payload);
        require(output.contract->dtype==DType::Float32,"existing graph result contract is Float32");
        const auto port=item.identity.port;
        require(port<seen.published.size() && !seen.published[port],"one publication per spectral plane");
        const float expected=port==1?0.f:1.f;
        constexpr auto width=fft_size/2+1;
        require((output.actual==std::array<std::size_t,2>{width,1}),"split real/imaginary outputs include both endpoints");
        for(std::size_t bin=0;bin<width;++bin) {
            float value=0;
            require(load_element(output,{0,bin,0},value)==Status::ok && value==expected,"known impulse response on graph output");
        }
        seen.published[port]=true;
    }
};

template<class Sample>
void pulse(const PreparedGraph& graph_plan,RuntimeContext& runtime,const NumericContract& contract) {
    std::array<Sample,fft_size> input{};
    input[0]=Sample(1);
    const PlaneLayout plane{0,{sizeof(Sample),0}};
    FrameStamp stamp;
    stamp.sequence=stamp.source_sequence=stamp.producer_epoch=1;
    const DataFrameView frame{stamp,NumericView{&contract,std::as_bytes(std::span(input)),std::span(&plane,1),{fft_size,1}}};
    GraphOutput observed;
    const auto before=allocations;
    const auto status=graph_plan.process_numeric_ports(1,0,frame,runtime,{}, {GraphOutput::observe,nullptr,nullptr,&observed});
    require(status==Status::ok && observed.published[0] && observed.published[1],"both split ports publish impulse FFT");
    require(allocations==before,"named graph RealFourier allocates nothing per frame");
}

template<class Sample>
void graph_route(DType dtype) {
    auto definition=graph(dtype);
    auto options=profile();
    std::shared_ptr<const PreparedGraph> plan;
    std::unique_ptr<RuntimeContext> context;
    require(PreparedGraph::prepare_numeric(definition,options,plan,context)!=Status::ok && !plan && !context,
        "explicit backend rejects when absent");
    options.fourier_backend=research_fourier_backend(definition);
    require(options.fourier_backend.get()==&desktop_fourier::pffft_backend_factory(),"existing research selector installs PFFFT");
    require(PreparedGraph::prepare_numeric(definition,options,plan,context)==Status::ok,"real graph admits provider for input precision");
    const auto contract=std::get<NumericContract>(definition.nodes[0].outputs[0].contract.view());
    pulse<Sample>(*plan,*context,contract);
}

ResamplingWindowConfig resampling_config(std::size_t size,std::size_t factor,SoxrQuality quality,
    ResamplingWindowSampleType sample_type,std::size_t channels=1) {
    ResamplingWindowConfig config;
    config.input_samples=size;
    config.channels=channels;
    config.mode=ResamplingWindowMode::Soxr;
    config.reduction_factor=factor;
    config.soxr_quality=quality;
    config.window_sample_type=sample_type;
    require(soxr_window_output_size(size,factor,config.output_samples),"source power-of-two ratio");
    return config;
}

void prepare_window(PreparedResampler& plan,const ResamplingWindowConfig& config) {
    const auto& factory=desktop_resampling::soxr_backend_factory();
    ResamplerResources bound;
    require(!PreparedResampler::window_resource_requirements(config,nullptr,bound),"explicit SoXR factory required");
    require(PreparedResampler::window_resource_requirements(config,&factory,bound),"pure window resource query");
    require(plan.prepare_window(config,&factory),"prepare existing SoXR window mode");
    require(plan.resources().owned_bytes<=bound.owned_bytes,"window resource accounting");
    require(plan.window_output_samples(config.input_samples)==config.output_samples,"fixed complete output geometry");
}

void quick_tail_and_lifecycle() {
    const auto config=resampling_config(17,4,SoxrQuality::QQ,ResamplingWindowSampleType::Float32);
    PreparedResampler plan;
    prepare_window(plan,config);
    auto input=tones<float>(config.input_samples);
    std::array<float,5> output{},repeated{};
    std::size_t written=0;
    const auto before=allocations;
    require(plan.process_window(input,input.size(),output,output.size(),written) && written==output.size(),"QQ complete window");
    require(plan.process_window(input,input.size(),repeated,repeated.size(),written) && repeated==output,"each call starts fresh");
    require(allocations==before,"SoXR QQ execution allocates nothing");
    for(std::size_t i=0;i+1<output.size();++i)require(output[i]==input[4*i],"source QQ integer sample grid");
    require(output.back()==0.f,"source round count then librosa zero-tail fix");
    require(plan.produced()==10 && !plan.start_at(0,0),"independent windows have no streaming phase");
    plan.reset();
    require(plan.produced()==0,"reset clears batch counter");
}

void exact_identity_and_invalid_inputs() {
    auto config=resampling_config(17,1,SoxrQuality::VHQ,ResamplingWindowSampleType::Float64);
    PreparedResampler plan;
    prepare_window(plan,config);
    auto input=tones<double>(config.input_samples);
    input.front()=1.+std::ldexp(1.,-40);
    std::vector<double> output(input.size());
    std::size_t written=0;
    require(plan.process_window(input,input.size(),output,output.size(),written) && input==output,"ratio1 preserves Float64 payload");
    config.reduction_factor=3;
    require(!plan.prepare_window(config,&desktop_resampling::soxr_backend_factory()),"unsupported ratio rejects without replacing the prepared operation");
    input.back()=std::numeric_limits<double>::quiet_NaN();
    const auto retained=output;
    require(!plan.process_window(input,input.size(),output,output.size(),written) && !written && output==retained,
        "nonfinite input rejected before output");
}

void filtered_window() {
    auto config=resampling_config(1027,4,SoxrQuality::VHQ,ResamplingWindowSampleType::Float64,2);
    PreparedResampler plan;
    prepare_window(plan,config);
    auto input=tones<double>(2*config.input_samples);
    std::fill_n(input.begin()+config.input_samples,config.input_samples,0.);
    std::vector<double> output(2*config.output_samples,-1.);
    std::size_t written=0;
    const auto before=allocations;
    require(plan.process_window(input,config.input_samples,output,config.output_samples,written) && written==config.output_samples,
        "VHQ PFFFT source stages execute through PreparedResampler");
    require(allocations==before,"SoXR filtered execution allocates nothing");
    require(std::all_of(output.begin()+written,output.end(),[](double value){return value==0.;}),"second planar channel stays independent");
    require(std::any_of(output.begin(),output.begin()+written,[](double value){return std::abs(value)>0.01;}),"filter retains low-frequency signal");
}
template<class Function>
double microseconds_per_fft(Function process) {
    constexpr std::size_t repeats=1000;
    for(std::size_t i=0;i<32;++i)require(process(),"warm prepared FFT");
    const auto start=std::chrono::steady_clock::now();
    for(std::size_t i=0;i<repeats;++i)require(process(),"timed prepared FFT");
    const auto elapsed=std::chrono::steady_clock::now()-start;
    return std::chrono::duration<double,std::micro>(elapsed).count()/repeats;
}
void measure_float_fft(std::size_t size) {
    auto input=tones<float>(size);
    std::vector<float> output(size+2);
    PreparedFourierBackend pffft;
    PreparedRfft builtin;
    require(prepare_fft<float>(pffft,FourierBackendTransform::RealForward,size) && builtin.prepare(size),
        "prepare Float32 timing plans");
    const auto default_us=microseconds_per_fft([&]{return builtin.process(input,output);});
    const auto source_us=microseconds_per_fft([&]{return pffft.process(input,output);});
    std::printf("Real FFT Float32 N=%zu, builtin %.3f us, PFFFT scalar %.3f us\n",size,default_us,source_us);
}
void measure_double_fft(std::size_t size) {
    auto input=tones<double>(size);
    std::vector<double> output(size+2);
    PreparedFourierBackend pffft;
    dsp_kernels::detail::PreparedReferenceFourier builtin;
    require(prepare_fft<double>(pffft,FourierBackendTransform::RealForward,size) && builtin.prepare(size),
        "prepare Float64 timing plans");
    const auto default_us=microseconds_per_fft([&]{return builtin.forward(input,output);});
    const auto source_us=microseconds_per_fft([&]{return pffft.process(input,output);});
    std::printf("Real FFT Float64 N=%zu, builtin %.3f us, PFFFT scalar %.3f us\n",size,default_us,source_us);
}
}

void* operator new(std::size_t bytes) {
    ++allocations;
    if(auto* storage=std::malloc(bytes?bytes:1))return storage;
    throw std::bad_alloc();
}
void operator delete(void* storage) noexcept {std::free(storage);}
void operator delete(void* storage,std::size_t) noexcept {std::free(storage);}

namespace {
void endpoint_window_regression() {
    constexpr ResamplingWindowConfig config{4,7,1,ResamplingWindowMode::EndpointLinear,2};
    constexpr std::array input{0.f,1.f,4.f,9.f};
    constexpr std::array expected{0.f,.5f,1.f,2.5f,4.f,6.5f,9.f};
    std::array<float,7> output{};
    PreparedResampler plan;
    std::size_t written=0;
    require(plan.prepare_window(config),"prepare existing endpoint window");
    require(plan.process_window(input,input.size(),output,output.size(),written) && written==output.size() && output==expected,
        "existing endpoint mode preserves interpolation and final endpoint");
}
}

int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--pffft-real", [] { fft_admission(); fft_roundtrip<float>(); fft_roundtrip<double>(); }},
        {"--named-graph-route", [] { graph_route<float>(signal_contracts::DType::Float32); graph_route<double>(signal_contracts::DType::Float64); }},
        {"--soxr-complete-window", [] { quick_tail_and_lifecycle(); exact_identity_and_invalid_inputs(); filtered_window(); }},
        {"--endpoint-window", [] { endpoint_window_regression(); }},
        {"--benchmark", [] { measure_float_fft(2048); measure_double_fft(2048); }}
    });
}
