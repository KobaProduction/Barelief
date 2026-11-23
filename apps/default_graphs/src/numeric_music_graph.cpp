#include <core_app/numeric_default_graph.h>
#include <graph_core/preset_configuration.h>
#include "example_builder.h"
#include <utility>
namespace {
using graph_core::preset_graph::literal;
using namespace domain;

constexpr std::uint32_t music_sample_rate=32768;
constexpr std::uint64_t music_fft_size=4096;
double music_window_bandwidth(){
    const auto calibration=graph_core::preset_configuration::hann_calibration(music_fft_size);
    return double(music_sample_rate)*calibration.square_sum/(calibration.sum*calibration.sum);
}

void music_generator(examples::Builder& b) {
    b.add(1,"SignalGenerator");
    b.add(16,"SampleClock");
    b.node(1).clock_node=16;
    b.configuration(16,1);
    auto& tones=std::get<SignalGeneratorProcessingParameters>(b.node(1).parameters).oscillators;
    tones.clear();
    const double frequencies[]{130.81,164.81,196.,261.63,329.63,392.,523.25,783.99};
    for(unsigned i=0;i<8;++i)tones.push_back({i+1,true,frequencies[i],.055,double(i)*.27,0,0});
}
void music_sources(examples::Builder& b) {
    music_generator(b);
    b.add(13,"AudioSource",EndpointProcessingParameters{{{"source",literal(std::int64_t{0})}}});
    b.add(200,"InputSelector",examples::transform({{"selected_input",literal(std::uint64_t{0})},
        {"channels_per_stream",literal(std::uint64_t{2})}}));
    const auto pcm=b.output(1),rate=b.output(1,sample_rate_output);
    b.node(200).inputs.clear();
    b.node(200).outputs={{0,PortDirection::Output,pcm},{1,PortDirection::Output,rate}};
    b.connect(1,200);
    b.connect(1,200,sample_rate_output,1);
    b.connect(13,200,0,2);
    b.connect(13,200,sample_rate_output,3);
    b.derive(200);
}
void music_transform(examples::Builder& b) {
    b.chain(201,"PcmResampler",200,examples::transform({{"mode",std::string{"compact_fir"}},
        {"output_rate",literal(std::uint64_t{music_sample_rate})}}));
    b.connect(200,201,1,input_sample_rate_input);
    examples::add_window(b,201,2,3,1000,1001,music_fft_size);
    examples::add_frequency_step(b,201,1000,1003);
    b.chain(4,"RFFT",1001,examples::transform({{"fft_size",literal(music_fft_size)},
        {"sample_rate",literal(std::uint64_t{music_sample_rate})}}));
    b.connect(201,4,sample_rate_output,target_sample_rate_input);
    b.chain(5,"SpectrumProjection",4,examples::transform({{"representation",std::string{"power"}},
        {"fft_size",literal(music_fft_size)},{"sample_rate",literal(double(music_sample_rate))},
        {"window_function",std::string{"hann"}}}));
    b.chain(30,"SpectrumProjection",4,examples::transform({{"representation",std::string{"phase"}},
        {"fft_size",literal(music_fft_size)},{"sample_rate",literal(double(music_sample_rate))},
        {"window_function",std::string{"hann"}}}));
    b.chain(6,"FrequencyNormalizer",5,examples::transform({{"mode",std::string{"off"}},
        {"sample_rate",literal(std::uint64_t{music_sample_rate})},{"fft_size",literal(music_fft_size)},
        {"first_bin",literal(std::uint64_t{0})},{"window_function",std::string{"hann"}},
        {"resampler_mode",std::string{"compact_fir"}},{"frontend_declared",true}}));
}
void music_features(examples::Builder& b) {
    b.chain(31,"BroadbandFeatures",6,examples::transform({
        {"boundaries_hz",NumericArray{{0,60,120,200,300,450,650,900,1250,1750,2500,3500,5000,7000,9500,12500,16000}}},
        {"statistic",std::string{"rms"}},
        {"bin_hz",literal(double(music_sample_rate)/double(music_fft_size))}}));
    b.chain(32,"NoteSalience",6,examples::transform({{"first_midi",literal(std::int64_t{48})},
        {"notes",literal(std::int64_t{48})},{"a4_hz",literal(440.0)},
        {"input_representation",std::string{"power"}},{"first_bin",literal(std::uint64_t{0})},
        {"include_nyquist",true},{"bin_hz",literal(double(music_sample_rate)/double(music_fft_size))},
        {"coherent_gain",literal(graph_core::preset_configuration::hann_calibration(music_fft_size).sum)},
        {"power_bandwidth_hz",literal(music_window_bandwidth())}}));
    b.connect(1003,32,0,frequency_step_input);
    // One compact research history: 16 broadband + 48 note values per frame.
    // Keep Float32 branches for diagnostics; only the combined row is quantized.
    b.add(35,"ArrayConcat");
    b.connect(31,35);
    b.connect(32,35,0,1);
    b.derive(35);
    b.chain(33,"SpectralQuantize",35,examples::transform({{"bits",literal(std::int64_t{8})},
        {"min_value",literal(0.0)},{"max_value",literal(.5)}}));
    b.chain(7,"Spectrogram",33,HistoryProcessingParameters{512});
}
void music_views(examples::Builder& b) {
    b.chain(8,"AudioSurfaceView",7);
    b.chain(9,"AudioLineView",200);
    b.chain(10,"AudioLineView",5);
    b.chain(11,"AudioLineView",6);
    b.chain(12,"AudioLineView",30);
    b.chain(19,"AudioLineView",31);
    b.chain(20,"PianoView",32);
    b.chain(21,"ScalarMetricsView",7,{},1);
    for(const auto view:{10,11,12})b.connect(1003,view,0,frequency_step_input);
}
}
domain::NumericProcessingGraph numeric_music_graph() {
    examples::Builder builder;
    music_sources(builder);
    music_transform(builder);
    music_features(builder);
    music_views(builder);
    builder.graph.execution_interval={1,60};
    return builder.finish();
}
