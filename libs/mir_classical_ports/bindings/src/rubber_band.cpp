// SPDX-License-Identifier: AGPL-3.0-or-later
#include <mir_classical_bindings/factories.h>
#include <mir_classical_ports/rubber_band/analysis.h>
#include "parameters.h"
namespace mir_classical_bindings {
namespace {
using namespace detail;namespace r=mir_classical_ports::rubber_band;
constexpr std::string_view kinds[]={"mir.rubber_band.PercussiveAudioCurve.float32","mir.rubber_band.PercussiveAudioCurve.float64","mir.rubber_band.BinClassifier.float32","mir.rubber_band.BinClassifier.float64"};
std::size_t method(std::string_view kind){for(std::size_t i=0;i<std::size(kinds);++i)if(kind==kinds[i])return i;reject("unknown Rubber Band method");}
template<class T> class Curve final:public FrameProcessorWithoutFlush {
public:
    explicit Curve(const Settings& s):curve_({required_setting<std::int32_t>(s,"sample_rate"),required_setting<std::int32_t>(s,"fft_size")}),increment_(setting<std::int32_t>(s,"increment",0)){}
    std::vector<Output> advance(std::span<const NamedValue> values,Event) override {
        const auto& magnitude=input<std::vector<T>>(values,"magnitude");size_is(magnitude.size(),std::size_t(curve_.getFftSize()/2+1));T out;
        if constexpr(std::is_same_v<T,float>)out=curve_.processFloat(magnitude.data(),increment_);else out=curve_.processDouble(magnitude.data(),increment_);
        return {scalar("curve",out)};
    }
    void reset_native() override {curve_.reset();}
private:r::PercussiveAudioCurve curve_;int increment_;
};
template<class T> class Classifier final:public FrameProcessorWithoutFlush {
public:
    explicit Classifier(const Settings& s):classifier_(parameters(s)){}
    std::vector<Output> advance(std::span<const NamedValue> values,Event) override {
        const auto& magnitude=input<std::vector<T>>(values,"magnitude");size_is(magnitude.size(),std::size_t(classifier_.parameters().binCount));
        std::vector<typename r::BasicBinClassifier<T>::Classification> classes(magnitude.size());classifier_.classify(magnitude.data(),classes.data());
        Int32Vector result;result.reserve(classes.size());for(auto value:classes)result.push_back(std::int32_t(value));return {indexed("classification",std::move(result))};
    }
    void reset_native() override {classifier_.reset();}
private:
    static typename r::BasicBinClassifier<T>::Parameters parameters(const Settings& s){return {
        required_setting<std::int32_t>(s,"bin_count"),required_setting<std::int32_t>(s,"horizontal_filter_length"),required_setting<std::int32_t>(s,"horizontal_filter_lag"),required_setting<std::int32_t>(s,"vertical_filter_length"),required_setting<double>(s,"harmonic_threshold"),required_setting<double>(s,"percussive_threshold")};}
    r::BasicBinClassifier<T> classifier_;
};
class Family final:public Factory {
public:
    MethodDescription describe(std::string_view kind) const override {
        auto index=method(kind);bool wide=index%2;bool classifier=index>=2;
        return description(kind,"rubber_band",classifier?"BinClassifier":"PercussiveAudioCurve","e4296ac80b1170018a110bc326fd0d45a0eb27d6",
            {{"magnitude",wide?ValueType::Float64Vector:ValueType::Float32Vector}},{{classifier?"classification":"curve",classifier?ValueType::Int32Vector:(wide?ValueType::Float64:ValueType::Float32)}},true,true);
    }
    std::unique_ptr<mir_native_runtime::Processor> create(std::string_view kind,const Settings& s) const override {
        switch(method(kind)){case 0:return std::make_unique<Curve<float>>(s);case 1:return std::make_unique<Curve<double>>(s);case 2:return std::make_unique<Classifier<float>>(s);default:return std::make_unique<Classifier<double>>(s);}
    }
};
}
std::vector<mir_native_runtime::Registration> rubber_band_registrations(){return detail::registrations(std::make_shared<Family>(),kinds);}
}
