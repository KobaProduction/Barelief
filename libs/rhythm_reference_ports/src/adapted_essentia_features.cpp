// SPDX-License-Identifier: AGPL-3.0-or-later
#include <rhythm_reference_ports/adapted_essentia.h>
#include <dsp_kernels/prepared_storage.h>
#include <dsp_kernels/log_compression.h>
#include <algorithm>
#include <cmath>

namespace rhythm_reference_ports {
namespace {
constexpr std::array<float,9> borders{40,413.16f,974.51f,1818.94f,3089.19f,5000,7874.4f,12198.29f,17181.13f};
bool information_bins(AdaptedEssentiaConfig c,std::size_t& first,std::size_t& stop) noexcept {
    const double step=double(c.sample_rate)/double(c.fft_size);
    first=std::size_t(std::round(c.information_low_hz/step));
    stop=std::size_t(std::round(c.information_high_hz/step))+1;
    return first<stop && stop<=c.fft_size/2+1;
}
TriangularSpectralBandConfig triangle(float rate,bool mel) noexcept {
    TriangularSpectralBandConfig c;c.sample_rate=rate;
    if(mel)c.weighting=TriangleWarp::Log10Mel;
    return c;
}
bool mel_edges(AdaptedEssentiaConfig c,std::span<float> values) noexcept {
    return warped_band_edges(values,c.mel_low_hz,c.mel_high_hz,TriangleWarp::Log10Mel);
}
bool project_bands(const PreparedTriangularSpectralBands& bank,std::span<const float> input,
                   std::span<float> output) noexcept {
    const auto supports=bank.supports();
    if(output.empty() || output.size()!=supports.size() || bank.weights().size()!=input.size()*output.size())return false;
    if(!std::all_of(input.begin(),input.end(),[](float value){return std::isfinite(value);}))return false;
    for(std::size_t band=0;band<output.size();++band){
        const auto extent=supports[band];
        const auto weights=bank.weights().subspan(band*input.size()+extent.first,extent.count);
        if(!dsp_kernels::project_filter_weights(input.subspan(extent.first,extent.count),weights,output[band],{false,false}))return false;
    }
    return true;
}
}
bool valid_adapted_essentia(AdaptedEssentiaConfig c) noexcept {
    return std::isfinite(c.sample_rate) && c.sample_rate>0 && c.fft_size>=2 && c.fft_size<=32768 &&
        !(c.fft_size%2) && c.hop_samples>0 && c.hop_samples<=c.fft_size &&
        c.erb.sample_rate==c.sample_rate && c.erb.bands>0 && c.erb.bands<=128 &&
        std::isfinite(c.information_low_hz) && c.information_low_hz>=0 &&
        std::isfinite(c.information_high_hz) && c.information_high_hz>c.information_low_hz && c.information_high_hz<=c.sample_rate/2 &&
        c.mel_bands>0 && c.mel_bands<=128 && std::isfinite(c.mel_low_hz) && c.mel_low_hz>=0 &&
        std::isfinite(c.mel_high_hz) && c.mel_high_hz>c.mel_low_hz && c.mel_high_hz<=c.sample_rate/2 &&
        borders.back()<=c.sample_rate/2 && trajectory_band_edges().back()<=c.sample_rate/2;
}
bool PreparedAdaptedEssentiaFeatures::prepare_mel(AdaptedEssentiaConfig c) {
    std::array<float,130> storage{};auto edges=std::span(storage).first(c.mel_bands+2);
    dsp_kernels::SpectralDescriptorConfig flux;flux.half_wave=true;
    flux.aggregation=dsp_kernels::SpectralAggregation::Sum;flux.compensated_sum=false;
    mel_values_.resize(c.mel_bands);
    return mel_edges(c,edges) && mel_.prepare(c.fft_size/2+1,edges,triangle(c.sample_rate,true)) &&
        mel_flux_.prepare(c.mel_bands,flux);
}
bool PreparedAdaptedEssentiaFeatures::prepare_pulse(AdaptedEssentiaConfig c) {
    using namespace dsp_kernels;
    const auto bins=c.fft_size/2+1,taps=pulse_onset_filter_taps(c.frame_rate());
    if(!taps)return false;
    SpectralDescriptorConfig descriptor;
    descriptor.method=SpectralDescriptor::Flux;
    descriptor.aggregation=SpectralAggregation::Sum;
    descriptor.compensated_sum=false;
    std::vector<float> numerator(taps),denominator(taps);
    denominator[0]=1;
    pulse_scaled_.resize(bins);pulse_compressed_.resize(bins);
    return pulse_onset_filter_coefficients(c.frame_rate(),numerator) &&
        pulse_difference_.prepare(bins,descriptor) &&
        pulse_filter_.prepare(numerator,denominator,SubnormalStatePolicy::FlushAfterFirst);
}
bool PreparedAdaptedEssentiaFeatures::prepare_trajectory(AdaptedEssentiaConfig c) {
    const auto bands=trajectory_band_edges().size()-2;
    trajectory_values_.resize(bands);trajectory_history_.resize(bands*3);
    return trajectory_bands_.prepare(c.fft_size/2+1,trajectory_band_edges(),triangle(c.sample_rate,false)) &&
        trajectory_flux_.prepare(bands,3,{8,2});
}
bool PreparedAdaptedEssentiaFeatures::configure(AdaptedEssentiaConfig c) {
    std::size_t first=0,stop=0;const auto bins=c.fft_size/2+1;config_=c;
    if(!valid_adapted_essentia(c) || !information_bins(c,first,stop))return false;
    squared_magnitude_.resize(bins);distances_.resize(bins);erb_values_.resize(c.erb.bands);
    return complex_.prepare(bins,{SpectralOnsetMethod::Complex,c.sample_rate}) &&
        rms_.prepare(bins,{SpectralOnsetMethod::Rms,c.sample_rate}) && hfc_.prepare(bins,{SpectralOnsetMethod::Hfc,c.sample_rate}) &&
        information_.prepare(bins,first,stop) && novelty_.prepare(bins,PolarNovelty::BeatEmphasis) &&
        erb_.prepare(bins,c.erb) && prepare_mel(c) && prepare_pulse(c) && prepare_trajectory(c) &&
        frequency_.prepare(bins,c.sample_rate,borders,false) && scaled_.prepare(default_tempo_band_gains,float(c.hop_samples));
}
bool PreparedAdaptedEssentiaFeatures::prepare(AdaptedEssentiaConfig c) {
    std::size_t bound=0;PreparedAdaptedEssentiaFeatures next;
    if(!storage_bytes(c,bound) || !next.configure(c) || next.workspace_bytes()>bound)return false;
    *this=std::move(next);return true;
}
void PreparedAdaptedEssentiaFeatures::reset() noexcept {
    complex_.reset();rms_.reset();hfc_.reset();information_.reset();novelty_.reset();
    mel_flux_.reset();pulse_difference_.reset();pulse_filter_.reset();scaled_.reset();trajectory_flux_.reset(true,BufferedMaximumReset::ConfiguredStart);
    std::fill(trajectory_history_.begin(),trajectory_history_.end(),0);
    frames_=0;previous_hfc_=0;ready_=false;
}
bool PreparedAdaptedEssentiaFeatures::spectral(std::span<const float> m,std::span<const float> p) noexcept {
    float mel=0;
    if(!complex_.process(m,p,odfs_[0]) || !rms_.process(m,p,odfs_[1]) ||
       !project_bands(mel_,squared_magnitude_,mel_values_) || !amplitude_decibels(mel_values_,mel_values_) ||
       !mel_flux_.process_values(mel_values_,mel) || !information_.process(m,odfs_[3]))return false;
    odfs_[2]=frames_?mel:0;
    return novelty_.process(m,p,distances_) && erb_.process(distances_,erb_values_);
}
bool PreparedAdaptedEssentiaFeatures::pulse_frame(std::span<const float> magnitude) noexcept {
    using namespace dsp_kernels;
    const float scale=1.f/float(config_.fft_size);
    for(std::size_t i=0;i<magnitude.size();++i)pulse_scaled_[i]=magnitude[i]*scale;
    float difference=0;
    return logarithmic_compression(pulse_scaled_,pulse_compressed_,1000,1,LogarithmBase::Natural) &&
        pulse_difference_.process_values(pulse_compressed_,difference) && pulse_filter_.process(difference,pulse_value_);
}
bool PreparedAdaptedEssentiaFeatures::bands(std::span<const float> m,std::span<const float> p) noexcept {
    float hfc=0,cumulative=0;
    if(!hfc_.process(m,p,hfc) || !frequency_.process(squared_magnitude_,band_power_) ||
       !scaled_.process(band_power_,std::span(legacy_).subspan(3),cumulative) || !pulse_frame(m))return false;
    legacy_[0]=hfc;legacy_[1]=std::max(0.f,hfc-previous_hfc_);legacy_[2]=odfs_[0];
    previous_hfc_=hfc;return true;
}
bool PreparedAdaptedEssentiaFeatures::trajectory_frame(std::span<const float> m) noexcept {
    if(!project_bands(trajectory_bands_,m,trajectory_values_))return false;
    const auto bands=trajectory_values_.size(),slot=frames_%3;
    std::copy(trajectory_values_.begin(),trajectory_values_.end(),trajectory_history_.begin()+std::ptrdiff_t(slot*bands));
    trajectory_value_=0;
    if(frames_<2)return true;
    return trajectory_flux_.process_pair(trajectory_values_,std::span(trajectory_history_).subspan(((frames_+1)%3)*bands,bands),trajectory_value_);
}
bool PreparedAdaptedEssentiaFeatures::process(std::span<const float> m,std::span<const float> p) noexcept {
    ready_=false;
    if(m.size()!=config_.fft_size/2+1 || p.size()!=m.size() ||
       !std::all_of(m.begin(),m.end(),[](float v){return std::isfinite(v) && v>=0;}) ||
       !std::all_of(p.begin(),p.end(),[](float v){return std::isfinite(v);}))return false;
    std::transform(m.begin(),m.end(),squared_magnitude_.begin(),[](float x){return x*x;});
    if(!spectral(m,p) || !bands(m,p) || !trajectory_frame(squared_magnitude_))return false;
    ++frames_;ready_=true;return true;
}
std::size_t PreparedAdaptedEssentiaFeatures::workspace_bytes() const noexcept {
    return complex_.workspace_bytes()+rms_.workspace_bytes()+hfc_.workspace_bytes()+information_.workspace_bytes()+novelty_.workspace_bytes()+
        erb_.workspace_bytes()+mel_.workspace_bytes()+mel_flux_.workspace_bytes()+pulse_difference_.workspace_bytes()+pulse_filter_.storage_bytes()+
        (pulse_scaled_.capacity()+pulse_compressed_.capacity())*sizeof(float)+trajectory_bands_.workspace_bytes()+
        trajectory_flux_.workspace_bytes()+frequency_.workspace_bytes()+scaled_.workspace_bytes()+
        (squared_magnitude_.capacity()+distances_.capacity()+erb_values_.capacity()+mel_values_.capacity()+trajectory_values_.capacity()+trajectory_history_.capacity())*sizeof(float);
}
namespace {
bool pulse_storage(AdaptedEssentiaConfig c,std::size_t bins,std::size_t& bytes) noexcept {
    using namespace dsp_kernels;
    using namespace dsp_kernels::prepared_storage;
    const auto taps=pulse_onset_filter_taps(c.frame_rate());
    std::size_t part=0;
    return taps && PreparedSpectralDescriptor::storage_bytes(bins,bytes) &&
        PreparedRecursiveFilter::storage_bytes(taps,taps,{},part) && add_bytes(bytes,part) &&
        add_array(bytes,bins+taps,2*sizeof(float));
}
bool band_storage(AdaptedEssentiaConfig c,std::size_t bins,std::size_t& bytes) noexcept {
    using namespace dsp_kernels::prepared_storage;std::size_t part=0;
    std::array<float,130> storage{};auto edges=std::span(storage).first(c.mel_bands+2);
    if(!mel_edges(c,edges) || !PreparedTriangularSpectralBands::storage_bytes(bins,edges,triangle(c.sample_rate,true),part) || !add_bytes(bytes,part) ||
       !dsp_kernels::PreparedSpectralDescriptor::storage_bytes(c.mel_bands,part) || !add_bytes(bytes,part) ||
       !pulse_storage(c,bins,part) || !add_bytes(bytes,part))return false;
    const auto bands=trajectory_band_edges().size()-2;
    if(!PreparedTriangularSpectralBands::storage_bytes(bins,trajectory_band_edges(),triangle(c.sample_rate,false),part) || !add_bytes(bytes,part) ||
       !PreparedBufferedBandFlux::storage_bytes(bands,3,{8,2},part) || !add_bytes(bytes,part) ||
       !PreparedFrequencyBandEnergy::storage_bytes(bins,c.sample_rate,borders,part) || !add_bytes(bytes,part) ||
       !PreparedBandTempoFeatures::storage_bytes(default_tempo_band_gains,float(c.hop_samples),part) || !add_bytes(bytes,part) ||
       !add_array(bytes,2*bins+c.erb.bands+c.mel_bands+4*bands,sizeof(float)))return false;
    return true;
}
}
bool PreparedAdaptedEssentiaFeatures::storage_bytes(AdaptedEssentiaConfig c,std::size_t& bytes) noexcept {
    using namespace dsp_kernels::prepared_storage;
    if(!valid_adapted_essentia(c))return false;
    std::size_t b=0,part=0,first=0,stop=0;const auto bins=c.fft_size/2+1;
    for(auto method:{SpectralOnsetMethod::Complex,SpectralOnsetMethod::Rms,SpectralOnsetMethod::Hfc})
        if(!PreparedSpectralOnset::storage_bytes(bins,{method,c.sample_rate},part) || !add_bytes(b,part))return false;
    if(!information_bins(c,first,stop) || !PreparedInformationGain::storage_bytes(bins,first,stop,part) || !add_bytes(b,part) ||
       !PreparedPolarNovelty::storage_bytes(bins,PolarNovelty::BeatEmphasis,part) || !add_bytes(b,part) ||
       !PreparedErbFilterBank::storage_bytes(bins,c.erb,part) || !add_bytes(b,part))return false;
    if(!band_storage(c,bins,b))return false;
    bytes=b;return true;
}
}
