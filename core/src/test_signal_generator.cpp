#include <graph_core/test_signal_generator.h>
#include <dsp_kernels/oscillator_bank.h>
#include <array>
#include <cmath>
#include <numbers>

namespace graph_core {
namespace {
constexpr unsigned maximum_tones=10;

dsp_kernels::OscillatorParameters tone_parameters(const TestSignalSweep& sweep,unsigned tone,double time) noexcept {
    const auto carrier=sweep.minimum_hz*std::pow(sweep.maximum_hz/sweep.minimum_hz,double(tone)/(sweep.tones-1));
    const auto cycle=2*std::numbers::pi*(tone+1)/sweep.period_seconds;
    return {std::uint64_t(tone+1),true,carrier*(1+sweep.sweep_depth*std::sin(cycle*time)),
        sweep.amplitude/sweep.tones*(0.65+0.35*std::sin(cycle*time+tone)),0,0,0};
}
}
bool valid_test_signal_sweep(const TestSignalSweep& sweep) noexcept {
    return sweep.tones>=5 && sweep.tones<=maximum_tones && sweep.sample_rate>=8000 && sweep.sample_rate<=192000 &&
        sweep.minimum_hz>=10 && sweep.maximum_hz>sweep.minimum_hz &&
        sweep.amplitude>=0 && sweep.amplitude<=1 && sweep.period_seconds>=0.1 && sweep.period_seconds<=3600 &&
        sweep.sweep_depth>=0 && sweep.sweep_depth<=0.95 &&
        sweep.maximum_hz*(1+sweep.sweep_depth)<sweep.sample_rate/2.0;
}
struct TestSignalGenerator::State {
    dsp_kernels::OscillatorBank bank;
    std::uint64_t position=0;
    std::uint32_t sample_rate=0;

    bool tune(const TestSignalSweep& sweep) noexcept {
        std::array<dsp_kernels::OscillatorParameters,maximum_tones> tones{};
        const auto time=double(position)/sweep.sample_rate;
        for(unsigned tone=0;tone<sweep.tones;++tone)tones[tone]=tone_parameters(sweep,tone,time);
        const auto parameters=std::span(tones).first(sweep.tones);
        if(sample_rate)return bank.update(parameters);
        if(!bank.prepare(parameters,sweep.sample_rate,maximum_tones))return false;
        sample_rate=sweep.sample_rate;
        return true;
    }
};
TestSignalGenerator::TestSignalGenerator():state_(std::make_unique<State>()) {}
TestSignalGenerator::~TestSignalGenerator()=default;
frames::Status TestSignalGenerator::render(const TestSignalSweep& sweep,std::span<float> mono) noexcept {
    if(!valid_test_signal_sweep(sweep) || (state_->sample_rate && state_->sample_rate!=sweep.sample_rate))
        return frames::Status::invalid_argument;
    if(mono.size()>std::uint64_t(INT64_MAX)-state_->position)return frames::Status::overflow;
    if(!state_->tune(sweep))return frames::Status::invalid_argument;
    if(!state_->bank.render(mono))return frames::Status::overflow;
    state_->position+=mono.size();
    return frames::Status::ok;
}
}
