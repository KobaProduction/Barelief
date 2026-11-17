#include <dsp_kernels/prepared_resampler.h>
#include <algorithm>
#include <array>
#include <type_traits>
#include <cmath>
#include <functional>
namespace dsp_kernels {
namespace {
template<class Sample>
bool finite_window_channels(std::span<const Sample> values,std::size_t count,std::size_t stride,std::size_t channels) noexcept {
    for(std::size_t channel=0;channel<channels;++channel)
        for(Sample value:values.subspan(channel*stride,count))if(!std::isfinite(value))return false;
    return true;
}
template<class Sample>
bool compatible_buffers(std::span<const Sample> input,std::span<Sample> output,bool identity) noexcept {
    if(input.empty() || output.empty() || (identity && input.data()==output.data()))return true;
    const std::less<const Sample*> before;
    return !before(input.data(),output.data()+output.size()) || !before(output.data(),input.data()+input.size());
}
bool expand_segment(float first,float last,std::size_t factor,std::span<float> output) noexcept {
    const float delta=(last-first)/float(factor);
    if(!std::isfinite(delta))return false;
    for(std::size_t j=0;j<factor;++j){
        const float value=first+delta*float(j);
        if(!std::isfinite(value))return false;
        output[j]=value;
    }
    return true;
}
bool expand_channel(std::span<const float> input,std::size_t factor,std::span<float> output) noexcept {
    if(input.empty())return true;
    if(factor==1){
        if(input.data()!=output.data())std::copy(input.begin(),input.end(),output.begin());
        return true;
    }
    for(std::size_t i=0;i+1<input.size();++i)
        if(!expand_segment(input[i],input[i+1],factor,output.subspan(i*factor,factor)))return false;
    output.back()=input.back();return true;
}
bool external_window(ResamplingWindowMode mode) noexcept {
    return mode==ResamplingWindowMode::SincBestQuality || mode==ResamplingWindowMode::Soxr;
}
bool admitted_window_resources(const ResamplerResources& actual,const ResamplerResources& bound) noexcept {
    return actual.owned_bytes<=bound.owned_bytes && actual.coefficient_bytes<=bound.coefficient_bytes &&
        actual.state_bytes<=bound.state_bytes;
}
std::unique_ptr<ResamplerBackend> prepare_external_window(const ResamplingWindowConfig& config,
    const ResamplerBackendFactory& factory) {
    if(config.mode!=ResamplingWindowMode::Soxr)return factory.prepare_window(config);
    ResamplerResources bound;
    if(!factory.query_window(config,bound) || bound.owned_bytes>SIZE_MAX-sizeof(PreparedResampler))return {};
    auto backend=factory.prepare_window(config);
    if(!backend || !admitted_window_resources(backend->resources(),bound))return {};
    return backend;
}
struct QualityName {SoxrQuality quality;std::string_view id,source_alias;};
constexpr std::array soxr_quality_names{
    QualityName{SoxrQuality::QQ,"soxr_qq","QQ"},
    QualityName{SoxrQuality::LQ,"soxr_lq","LQ"},
    QualityName{SoxrQuality::MQ,"soxr_mq","MQ"},
    QualityName{SoxrQuality::HQ,"soxr_hq","HQ"},
    QualityName{SoxrQuality::VHQ,"soxr_vhq","VHQ"}
};
}
bool parse_soxr_quality(std::string_view name,SoxrQuality& quality) noexcept {
    for(const auto& profile:soxr_quality_names){
        if(name!=profile.id && name!=profile.source_alias)continue;
        quality=profile.quality;
        return true;
    }
    return false;
}
std::string_view soxr_quality_name(SoxrQuality quality) noexcept {
    for(const auto& profile:soxr_quality_names)
        if(profile.quality==quality)return profile.id;
    return {};
}
bool PreparedResampler::prepare_window(const ResamplingWindowConfig& config,const ResamplerBackendFactory* factory) {
    if(!valid_resampling_window(config))return false;
    PreparedResampler next;next.window_config_=config;next.window_mode_=true;
    if(external_window(config.mode)){
        if(!factory)return false;
        next.backend_=prepare_external_window(config,*factory);
        if(!next.backend_)return false;
        next.factory_=factory;
    }
    next.prepared_=true;
    next.reset();*this=std::move(next);return true;
}
bool PreparedResampler::window_resource_requirements(const ResamplingWindowConfig& config,
    const ResamplerBackendFactory* factory,ResamplerResources& resources) noexcept {
    resources={};
    if(!valid_resampling_window(config))return false;
    if(external_window(config.mode) &&
       (!factory || !factory->query_window(config,resources)))return false;
    if(resources.owned_bytes>SIZE_MAX-sizeof(PreparedResampler))return false;
    resources.owned_bytes+=sizeof(PreparedResampler);return true;
}
bool PreparedResampler::process_window(std::span<const float> input,std::size_t stride,
    std::span<float> output,std::size_t capacity,std::size_t& written) noexcept {
    written=0;
    if(window_mode_ && window_config_.mode==ResamplingWindowMode::EndpointLinear)
        return process_window_prefix(input,window_config_.input_samples,stride,output,capacity,written);
    return process_external_window(input,stride,output,capacity,written);
}
bool PreparedResampler::process_window(std::span<const double> input,std::size_t stride,
    std::span<double> output,std::size_t capacity,std::size_t& written) noexcept {
    return process_external_window(input,stride,output,capacity,written);
}
namespace {
template<class Sample>
bool valid_external_buffers(const ResamplingWindowConfig& config,std::span<const Sample> input,std::size_t stride,
    std::span<Sample> output,std::size_t capacity) noexcept {
    const auto sample_type=std::is_same_v<Sample,double>?ResamplingWindowSampleType::Float64:ResamplingWindowSampleType::Float32;
    if(config.window_sample_type!=sample_type || stride<config.input_samples || capacity<config.output_samples ||
       stride>input.size()/config.channels || capacity>output.size()/config.channels)return false;
    if(config.mode==ResamplingWindowMode::Soxr && !compatible_buffers(input,output,false))return false;
    return finite_window_channels(input,config.input_samples,stride,config.channels);
}
bool valid_window_count(const ResamplingWindowConfig& config,std::size_t written) noexcept {
    if(config.mode==ResamplingWindowMode::Soxr)return written==config.output_samples;
    return written<=config.output_samples;
}
}
template<class Sample>
bool PreparedResampler::process_external_window(std::span<const Sample> input,std::size_t stride,
    std::span<Sample> output,std::size_t capacity,std::size_t& written) noexcept {
    written=0;
    if(!prepared_ || !window_mode_ || !backend_)return false;
    const auto& config=window_config_;
    if(produced_>UINT64_MAX-config.output_samples || !valid_external_buffers(config,input,stride,output,capacity))return false;
    if(!backend_->process_window(input,stride,output,capacity,written) || !valid_window_count(config,written) ||
        !finite_window_channels(std::span<const Sample>(output),written,capacity,config.channels))return reject_output(written);
    produced_+=written;
    return true;
}
std::size_t PreparedResampler::window_output_samples(std::size_t count) const noexcept {
    if(!prepared_ || !window_mode_ || count>window_config_.input_samples)return 0;
    if(external_window(window_config_.mode))
        return count==window_config_.input_samples?window_config_.output_samples:0;
    std::size_t output=0;
    return endpoint_expansion_size(count,window_config_.expansion_factor,output)?output:0;
}
bool PreparedResampler::process_window_prefix(std::span<const float> input,std::size_t count,std::size_t stride,
    std::span<float> output,std::size_t capacity,std::size_t& written) noexcept {
    written=0;
    if(!prepared_ || !window_mode_ || window_config_.mode!=ResamplingWindowMode::EndpointLinear)return false;
    ProcessBuffers buffers{input,count,stride,output,capacity,written};
    return process_endpoint_window(buffers);
}
bool PreparedResampler::expand_endpoint_channels(ProcessBuffers& buffers,std::size_t count) noexcept {
    const auto& c=window_config_;
    for(std::size_t channel=0;channel<c.channels;++channel)
        if(!expand_channel(buffers.input.subspan(channel*buffers.stride,buffers.count),c.expansion_factor,
            buffers.output.subspan(channel*buffers.capacity,count)))return reject_output(buffers.written);
    buffers.written=count;produced_+=count;
    return true;
}
bool PreparedResampler::process_endpoint_window(ProcessBuffers& buffers) noexcept {
    const auto& c=window_config_;const auto count=window_output_samples(buffers.count);
    if(buffers.count>c.input_samples || (buffers.count && !count) ||
       buffers.stride<buffers.count || buffers.capacity<count || buffers.stride>buffers.input.size()/c.channels ||
       buffers.capacity>buffers.output.size()/c.channels || produced_>UINT64_MAX-count)return false;
    if(!buffers.count)return true;
    const bool identity=c.expansion_factor==1 && buffers.stride==buffers.capacity;
    if(!compatible_buffers(buffers.input,buffers.output,identity) ||
       !finite_window_channels(buffers.input,buffers.count,buffers.stride,c.channels))return false;
    return expand_endpoint_channels(buffers,count);
}
}
