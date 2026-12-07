#pragma once
#include <graph_core/preset_graph.h>
#include <optional>
#include <initializer_list>
#include <vector>

struct NumericExampleGraph;

namespace examples {
using domain::NodeId;
using domain::PortId;
class Builder {
public:
    explicit Builder(domain::NodeFactorySettings settings={},
        std::optional<domain::ProcessingAdmissionLimits> resources={});
    domain::ConfiguredProcessingNode& node(NodeId);
    const domain::OwnedProcessingContract& output(NodeId,PortId=0);
    void add(NodeId,std::string_view,std::optional<domain::ProcessingParameters> = {});
    void chain(NodeId,std::string_view,NodeId,std::optional<domain::ProcessingParameters> = {},PortId=0);
    void connect(NodeId,NodeId,PortId=0,PortId=0);
    void derive(NodeId);
    void number(NodeId,double,graph_core::frames::NumericUnit=graph_core::frames::NumericUnit::Values);
    void configuration(NodeId,NodeId);
    domain::NumericProcessingGraph finish();
    domain::NumericProcessingGraph graph;
    domain::ProcessingAdmissionLimits limits;
private:
    domain::NodeFactorySettings settings_;
};
domain::TransformProcessingParameters transform(std::initializer_list<domain::ProcessingParameter>);
void add_window(Builder&,NodeId source,NodeId buffer,NodeId coefficients,NodeId length,NodeId product,std::uint64_t size,PortId source_port=0);
void add_frequency_step(Builder&,NodeId source,NodeId length,NodeId step);
struct PowerMelStages {
    NodeId fft=24,length=21,coefficients=22,rate_source=80,mel_rate_source=81;
    PortId rate_port=0;
    std::uint64_t rate=48000,fft_size=2048;
};
void add_power_mel(Builder&,const PowerMelStages&);
struct BeatStages {
    NodeId features=26,rate_source=82,hop_source=84;
    PortId rate_port=0;
    std::uint64_t rate=48000,fft_size=2048,hop_samples=512,frames=751,stride_frames=20;
    std::string_view input_representation="power";
    NodeId db=29,onset=30,aggregate=3,history=27,stride=31,length=38,acf=34,tempo=35,beats=4;
};
void add_beat_stages(Builder&,const BeatStages&);
Builder make_compact_spectral_frontend(bool include_compact_features);
Builder make_rhythm_magnitude_frontend(bool broadband_only);
domain::NumericArray compact_band_boundaries();
void describe_compact_spectrogram(NumericExampleGraph&);
void add_startup_input(Builder&);
void add_calibrated_features(Builder&);
void add_rhythm_output_views(Builder&,NodeId analyzer,NodeId metrics,NodeId tempo_history,NodeId tempo_view);
void describe_rhythm_metrics(NumericExampleGraph&,NodeId metrics);
void describe_rhythm_example(NumericExampleGraph&);
std::vector<NumericExampleGraph> rhythm_examples();
}
