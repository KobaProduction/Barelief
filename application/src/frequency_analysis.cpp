#include <application/frequency_analysis_core.h>
#include <algorithm>
#include <iterator>
#include <utility>

namespace application::frequency_analysis {
namespace core=graph_core::offline_analysis;
namespace {
template<class To,class From> To projection(const From& value) noexcept {
    return {decltype(To::representation)(value.representation),value.compensate,
        decltype(To::magnitude_norm)(value.magnitude_norm),decltype(To::zero_phase)(value.zero_phase),
        value.magnitude_exponent,value.real_endpoints};
}
template<class To,class From> To compatibility(const From& value) noexcept {
    return {value.sample_rate,value.fft_size,decltype(To::window)(value.window),
        value.coherent_gain,value.power_gain,value.include_dc,value.include_nyquist,
        decltype(To::channel_policy)(value.channel_policy),value.channel_index,
        projection<decltype(To::projection)>(value.projection),value.reference,value.floor_db,
        decltype(To::resampler_mode)(value.resampler_mode),value.resampler_quality,value.resampler_design_version};
}
template<class To,class From> To training(const From& value) noexcept {
    return {decltype(To::gain_mode)(value.gain_mode),value.silence_rms,value.min_gain,value.max_gain,
        value.smoothing_radius,value.hop,value.interval_numerator,value.interval_denominator};
}
template<class To,class From> To rms_band(From value) {
    return {value.index,value.frames,value.square_sum,std::move(value.mean_spectrum),std::move(value.peak_spectrum)};
}
template<class To,class From> To track(From value) {
    std::vector<typename To::RmsBand> bands;
    bands.reserve(value.rms_bands.size());
    for(auto& band:value.rms_bands)bands.push_back(rms_band<typename To::RmsBand>(std::move(band)));
    return {std::move(value.source),value.frames,value.active_frames,value.samples,value.rms,
        value.digital_silence_frames,value.quiet_frames,value.quiet_rms,value.minimum_frame_rms,value.maximum_frame_rms,
        value.measured_max_hz,std::move(value.quiet_mean_spectrum),std::move(value.quiet_peak_spectrum),
        std::move(value.mean_spectrum),std::move(value.peak_spectrum),std::move(value.frequency_presence),
        value.source_sample_rate,value.sample_rate,value.rms_statistics_version,std::move(bands)};
}
template<class To,class From> To options(const From& value) noexcept {
    return {decltype(To::aggregation)(value.aggregation),decltype(To::approximation)(value.approximation),
        value.percentile,value.regularization_db,value.max_gain,value.polynomial_degree,value.segments,
        decltype(To::knot_spacing)(value.knot_spacing),decltype(To::level_reference)(value.level_reference)};
}
template<class To,class From> To curve(From value) {
    return {options<decltype(To::options)>(value.options),value.minimum_hz,value.maximum_hz,value.fit_rmse_db,
        std::move(value.coefficients),std::move(value.knot_hz),std::move(value.log_amplitude),std::move(value.slopes),
        std::move(value.measured_spectrum),std::move(value.measurement_hz),std::move(value.mean_amplitude),
        std::move(value.contributors),value.edge_hz};
}
template<class To,class From> To profile(From value) {
    using Track=typename decltype(To::compositions)::value_type;
    using Curve=typename decltype(To::curve)::value_type;
    To result;
    result.compatibility=compatibility<decltype(To::compatibility)>(value.compatibility);
    result.training=training<decltype(To::training)>(value.training);
    result.gains=std::move(value.gains);
    result.mean_spectrum=std::move(value.mean_spectrum);
    result.peak_spectrum=std::move(value.peak_spectrum);
    result.frequency_presence=std::move(value.frequency_presence);
    if(value.curve)result.curve=curve<Curve>(std::move(*value.curve));
    result.compositions.reserve(value.compositions.size());
    for(auto& item:value.compositions)result.compositions.push_back(track<Track>(std::move(item)));
    return result;
}
template<class To,class From> To measurements(From value) {
    return {std::move(value.hz),std::move(value.mean_amplitude),std::move(value.maxima),
        std::move(value.contributors),value.edge_hz};
}
std::vector<core::CompositionStatistics> measurements_tracks(std::span<const CompositionStatistics> tracks) {
    std::vector<core::CompositionStatistics> result;
    result.reserve(tracks.size());
    for(const auto& item:tracks)result.push_back(track<core::CompositionStatistics>(item));
    return result;
}
core::CompositionStatistics track_rate(const CompositionStatistics& value) noexcept {
    core::CompositionStatistics result;
    result.sample_rate=value.sample_rate;
    result.measured_max_hz=value.measured_max_hz;
    return result;
}
core::FrequencyProfile evaluation_profile(const FrequencyProfile& value) {
    core::FrequencyProfile result;
    result.compatibility=detail::to_core(value.compatibility);
    if(value.curve)result.curve=curve<core::FrequencyCurve>(*value.curve);
    return result;
}
}
namespace detail {
core::ProfileCompatibility to_core(const ProfileCompatibility& value) noexcept {return compatibility<core::ProfileCompatibility>(value);}
core::ResamplerMode to_core(ResamplerMode value) noexcept {return core::ResamplerMode(value);}
core::CompositionStatistics to_core(CompositionStatistics value) {return track<core::CompositionStatistics>(std::move(value));}
CompositionStatistics::RmsBand from_core(core::CompositionStatistics::RmsBand value) {
    return rms_band<CompositionStatistics::RmsBand>(std::move(value));
}
}
const std::size_t max_fft_samples=core::max_fft_samples;
std::string_view window_function_name(WindowFunction value) noexcept {return core::window_function_name(core::WindowFunction(value));}
std::string_view spectrum_projection_name(SpectrumProjection value) noexcept {return core::spectrum_projection_name(core::SpectrumProjection(value));}
std::string_view resampler_mode_name(ResamplerMode value) noexcept {return core::resampler_mode_name(detail::to_core(value));}
bool parse_window_function(std::string_view text,WindowFunction& value) noexcept {
    core::WindowFunction parsed;
    if(!core::parse_window_function(text,parsed))return false;
    value=WindowFunction(parsed);return true;
}
bool parse_spectrum_projection(std::string_view text,SpectrumProjection& value) noexcept {
    core::SpectrumProjection parsed;
    if(!core::parse_spectrum_projection(text,parsed))return false;
    value=SpectrumProjection(parsed);return true;
}
bool parse_resampler_mode(std::string_view text,ResamplerMode& value) noexcept {
    core::ResamplerMode parsed;
    if(!core::parse_resampler_mode(text,parsed))return false;
    value=ResamplerMode(parsed);return true;
}
bool valid_profile_gain(float value) noexcept {return core::valid_profile_gain(value);}
bool valid_profile_settings(const ProfileCompatibility& frontend,const ProfileTraining& cadence,std::string& error) {
    return core::valid_profile_settings(detail::to_core(frontend),training<core::ProfileTraining>(cadence),error);
}
bool validate_profile(const FrequencyProfile& value,const ProfileCompatibility& frontend,std::string& error) {
    return core::validate_profile(profile<core::FrequencyProfile>(value),detail::to_core(frontend),error);
}
bool valid_frequency_curve(const FrequencyProfile& value) {return core::valid_frequency_curve(profile<core::FrequencyProfile>(value));}
bool valid_rms_bands(const CompositionStatistics& value) {return core::valid_rms_bands(detail::to_core(value));}
bool classify_quiet_frames(CompositionStatistics& value,int upper_db) {
    auto candidate=detail::to_core(value);
    if(!core::classify_quiet_frames(candidate,upper_db))return false;
    value=track<CompositionStatistics>(std::move(candidate));return true;
}
double measurement_rate(const CompositionStatistics& value,double fallback) noexcept {
    return core::measurement_rate(track_rate(value),fallback);
}
bool valid_measurement_grid(const CompositionStatistics& value,double fallback) noexcept {
    return core::valid_measurement_grid(track_rate(value),fallback);
}
bool measured_frequency(const CompositionStatistics& value,double fallback,double hz) noexcept {
    return core::measured_frequency(track_rate(value),fallback,hz);
}
double sample_measured_spectrum(std::span<const double> values,double rate,double hz) noexcept {
    return core::sample_measured_spectrum(values,rate,hz);
}
std::vector<ProfileMismatchReason> profile_mismatches(const FrequencyProfile& value,const ProfileCompatibility& frontend,ProfileMatchScope scope) {
    const auto reason=core::profile_mismatches(profile<core::FrequencyProfile>(value),detail::to_core(frontend),core::ProfileMatchScope(scope));
    std::vector<ProfileMismatchReason> result;result.reserve(reason.size());
    std::transform(reason.begin(),reason.end(),std::back_inserter(result),[](auto value){return ProfileMismatchReason(value);});
    return result;
}
WindowScaling profile_window_scaling(const ProfileCompatibility& value) noexcept {
    const auto scaling=core::profile_window_scaling(detail::to_core(value));return {scaling.samples,scaling.sum,scaling.sum_squares};
}
bool combine_frequency_measurements(const ProfileCompatibility& frontend,std::span<const CompositionStatistics> tracks,
    const FrequencyCurveOptions& requested,FrequencyMeasurements& result,std::string& error) {
    core::FrequencyMeasurements candidate;
    if(!core::combine_frequency_measurements(detail::to_core(frontend),measurements_tracks(tracks),
        options<core::FrequencyCurveOptions>(requested),candidate,error))return false;
    result=measurements<FrequencyMeasurements>(std::move(candidate));return true;
}
bool fit_frequency_measurements(const ProfileCompatibility& frontend,const FrequencyMeasurements& measured,
    const FrequencyCurveOptions& requested,FrequencyProfile& result,std::string& error) {
    core::FrequencyProfile candidate;
    if(!core::fit_frequency_measurements(detail::to_core(frontend),measurements<core::FrequencyMeasurements>(measured),
        options<core::FrequencyCurveOptions>(requested),candidate,error))return false;
    result=profile<FrequencyProfile>(std::move(candidate));return true;
}
bool update_frequency_curve_gains(FrequencyProfile& result,std::string& error) {
    auto candidate=profile<core::FrequencyProfile>(result);
    if(!core::update_frequency_curve_gains(candidate,error))return false;
    result=profile<FrequencyProfile>(std::move(candidate));return true;
}
bool resample_frequency_profile(const FrequencyProfile& value,const ProfileCompatibility& frontend,FrequencyProfile& result,std::string& error) {
    core::FrequencyProfile candidate;
    if(!core::resample_frequency_profile(profile<core::FrequencyProfile>(value),detail::to_core(frontend),candidate,error))return false;
    result=profile<FrequencyProfile>(std::move(candidate));return true;
}
bool build_frequency_curve(const ProfileCompatibility& frontend,std::span<const CompositionStatistics> tracks,
    const FrequencyCurveOptions& requested,FrequencyProfile& result,std::string& error) {
    core::FrequencyProfile candidate;
    if(!core::build_frequency_curve(detail::to_core(frontend),measurements_tracks(tracks),
        options<core::FrequencyCurveOptions>(requested),candidate,error))return false;
    result=profile<FrequencyProfile>(std::move(candidate));return true;
}
bool build_frequency_profile(const ProfileCompatibility& frontend,const ProfileTraining& cadence,
    std::span<const CompositionStatistics> tracks,FrequencyProfile& result,std::string& error) {
    core::FrequencyProfile candidate;
    if(!core::build_frequency_profile(detail::to_core(frontend),training<core::ProfileTraining>(cadence),
        measurements_tracks(tracks),candidate,error))return false;
    result=profile<FrequencyProfile>(std::move(candidate));return true;
}
struct FrequencyCurveEvaluator::Impl {
    core::PreparedCurve curve;
    explicit Impl(const FrequencyProfile& value):curve(evaluation_profile(value)){}
};
FrequencyCurveEvaluator::FrequencyCurveEvaluator(const FrequencyProfile& value)
    :curve_(value.curve?std::make_shared<const Impl>(value):nullptr){}
double FrequencyCurveEvaluator::gain(double hz) const noexcept {return curve_?curve_->curve.gain(hz):1.;}
double FrequencyCurveEvaluator::amplitude(double hz) const noexcept {return curve_?curve_->curve.amplitude(hz):0.;}
double frequency_curve_gain(const FrequencyProfile& value,double hz) {return FrequencyCurveEvaluator(value).gain(hz);}
double frequency_curve_amplitude(const FrequencyProfile& value,double hz) {return FrequencyCurveEvaluator(value).amplitude(hz);}
}
