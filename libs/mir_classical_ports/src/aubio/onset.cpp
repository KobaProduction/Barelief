// SPDX-License-Identifier: GPL-3.0-or-later
#include <mir_classical_ports/aubio/onset.h>
#include <utility>
#include <mir_classical_ports/aubio/spectral.h>
namespace mir_classical_ports::aubio {
namespace {
template<SpectralStatistic Statistic>
bool statistical_descriptor(std::span<const float> magnitude,std::span<const float>,float& value) noexcept {
    return spectral_statistic(Statistic,magnitude,value);
}
}
bool onset_source_config(std::string_view name,OnsetConfig& config) noexcept {
    config.source_descriptor=nullptr;
    if(onset_method(name,config.method))return true;
    using S=SpectralStatistic;
    static constexpr std::pair<std::string_view,rhythm_reference_ports::SourceOnsetDescriptorCallback> callbacks[]={
        {"centroid",statistical_descriptor<S::Centroid>},{"spread",statistical_descriptor<S::Spread>},
        {"skewness",statistical_descriptor<S::Skewness>},{"kurtosis",statistical_descriptor<S::Kurtosis>},
        {"slope",statistical_descriptor<S::Slope>},{"decrease",statistical_descriptor<S::Decrease>},
        {"rolloff",statistical_descriptor<S::Rolloff>}};
    for(auto callback:callbacks)if(callback.first==name){config.method=rhythm_reference_ports::OnsetRecipe::Energy;config.source_descriptor=callback.second;return true;}
    return false;
}
bool onset_method(std::string_view name,rhythm_reference_ports::OnsetRecipe& out) noexcept {
    using M=rhythm_reference_ports::OnsetRecipe;
    static constexpr std::pair<std::string_view,M> names[]={{"energy",M::Energy},{"hfc",M::FrequencyContent},{"default",M::FrequencyContent},{"old_default",M::OldDefault},{"complex",M::Complex},{"complexdomain",M::Complex},{"phase",M::Phase},{"wphase",M::WeightedPhase},{"kl",M::KullbackLeibler},{"mkl",M::ModifiedKullbackLeibler},{"specdiff",M::SpectralDifference},{"specflux",M::SpectralFlux}};
    for(auto item:names)if(item.first==name){out=item.second;return true;}return false;
}
}
