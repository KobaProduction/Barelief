// SPDX-License-Identifier: AGPL-3.0-or-later
#include <mir_classical_bindings/factories.h>
#include <mir_classical_ports/gist/pipeline.h>
#include "parameters.h"
namespace mir_classical_bindings {
namespace {
using namespace detail;namespace g=mir_classical_ports::gist;
constexpr std::string_view kinds[]={"mir.gist.pipeline.float32","mir.gist.pipeline.float64"};
constexpr const char* names[]={"rootMeanSquare","peakEnergy","zeroCrossingRate","spectralCentroid","spectralCrest","spectralFlatness","spectralRolloff","spectralKurtosis","energyDifference","spectralDifference","spectralDifferenceHWR","complexSpectralDifference","highFrequencyContent","pitch"};
bool is_double(std::string_view kind){if(kind==kinds[0])return false;if(kind==kinds[1])return true;reject("unknown Gist pipeline");}
template<class T> class Processor final:public FrameProcessorWithoutFlush {
public:
    Processor(const Settings& s,std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> factory):factory_(std::move(factory)),
        pipeline_(required_setting<std::int32_t>(s,"frame_size"),required_setting<std::int32_t>(s,"sample_rate"),*factory_,g::WindowType(setting<std::int32_t>(s,"window_type",g::HanningWindow))){
        if(pipeline_.getAudioFrameSize()<2)reject("complete Gist features require nonempty half spectrum");
        pipeline_.yin().setMaxFrequency(setting<T>(s,"max_frequency",T(1500)));
    }
    std::vector<Output> advance(std::span<const NamedValue> values,Event) override {
        const auto& pcm=input<std::vector<T>>(values,"pcm");if(!pipeline_.process(pcm))reject("Gist frame extent rejected");
        T features[]={pipeline_.rootMeanSquare(),pipeline_.peakEnergy(),pipeline_.zeroCrossingRate(),pipeline_.spectralCentroid(),pipeline_.spectralCrest(),pipeline_.spectralFlatness(),pipeline_.spectralRolloff(),pipeline_.spectralKurtosis(),pipeline_.energyDifference(),pipeline_.spectralDifference(),pipeline_.spectralDifferenceHWR(),pipeline_.complexSpectralDifference(),pipeline_.highFrequencyContent(),pipeline_.pitch()};
        std::vector<Output> result;for(std::size_t i=0;i<std::size(features);++i)result.push_back(scalar(names[i],features[i]));
        result.push_back(indexed("magnitude",pipeline_.getMagnitudeSpectrum()));return result;
    }
    void reset_native() override {reject("Gist has no reset API; recreate the source lifetime");}
private:
    std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> factory_;g::Pipeline<T> pipeline_;
};
class Family final:public Factory {
public:
    explicit Family(std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> factory):factory_(std::move(factory)){if(!factory_)reject("Gist FFT provider required");}
    MethodDescription describe(std::string_view kind) const override {
        bool wide=is_double(kind);std::vector<PortDescription> outputs;
        for(auto name:names)outputs.push_back({name,wide?ValueType::Float64:ValueType::Float32});outputs.push_back({"magnitude",wide?ValueType::Float64Vector:ValueType::Float32Vector});
        return description(kind,"gist","Gist","d6a921b3cd3a642123767a7c27699ac160fe8fd1",{{"pcm",wide?ValueType::Float64Vector:ValueType::Float32Vector}},std::move(outputs),true);
    }
    std::unique_ptr<mir_native_runtime::Processor> create(std::string_view kind,const Settings& s) const override {
        if(is_double(kind))return std::make_unique<Processor<double>>(s,factory_);return std::make_unique<Processor<float>>(s,factory_);
    }
private:std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> factory_;
};
}
std::vector<mir_native_runtime::Registration> gist_registrations(std::shared_ptr<const mir_fourier::NativeFourierBackendFactory> fft){return detail::registrations(std::make_shared<Family>(std::move(fft)),kinds);}
}
