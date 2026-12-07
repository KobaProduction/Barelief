#include <core_app/numeric_shared_rhythm_frontend.h>
#include "compact_spectrogram_frequency_profile.h"
#include <stdexcept>

namespace examples {domain::NumericArray compact_band_boundaries();}
namespace rhythm_frontend {
namespace {
using graph_core::preset_graph::literal;
using namespace domain;
using namespace graph_core::frames;
Port observer_amplitude(examples::Builder& b,const Ports& ports,bool billboard,NodeId id) {
    if(!billboard)return ports.useful_calibrated_amplitude;
    const auto& gains=spectrogram_profile::kBillboardGain36k;
    b.chain(id,"ArrayLength",ports.useful_calibrated_amplitude.node,{},ports.useful_calibrated_amplitude.port);
    b.chain(id+1,"ArrayFill",id,examples::transform({{"values",NumericArray{{gains.begin()+1,gains.end()}}},
        {"size",literal(std::uint64_t(gains.size()-1))}}));
    b.add(id+2,"ArrayMultiply",examples::transform({{"frame_input",literal(std::uint64_t{1})}}));
    b.connect(id+1,id+2);b.connect(ports.useful_calibrated_amplitude.node,id+2,ports.useful_calibrated_amplitude.port,1);b.derive(id+2);
    return {id+2,0};
}
void bands(examples::Builder& b,Port amplitude,const Ports& ports,const Profile& p,NodeId id) {
    b.chain(id+3,"BroadbandFeatures",amplitude.node,examples::transform({{"statistic",std::string{"maximum"}},
        {"boundaries_hz",examples::compact_band_boundaries()},{"first_bin",literal(std::uint64_t{1})},
        {"bin_hz",literal(double(p.sample_rate)/p.fft_size)}}),amplitude.port);
    b.connect(ports.bin_hz.node,id+3,ports.bin_hz.port,frequency_step_input);
    append_note_spectrum(b,ports,p,amplitude,id+4);
    b.add(id+5,"ArrayConcat");b.connect(id+3,id+5);b.connect(id+4,id+5,0,1);b.derive(id+5);
}
}
Port append_note_spectrum(examples::Builder& b,const Ports& ports,const Profile& p,Port amplitude,NodeId id) {
    b.chain(id,"NoteSpectrum",amplitude.node,examples::transform({{"first_midi",literal(std::uint64_t{48})},
        {"last_midi",literal(std::uint64_t{95})},{"first_bin",literal(std::uint64_t{1})},
        {"input_representation",std::string{"peak_amplitude"}},{"bin_hz",literal(double(p.sample_rate)/p.fft_size)}}),amplitude.port);
    b.connect(ports.bin_hz.node,id,ports.bin_hz.port,frequency_step_input);b.derive(id);
    return {id,0};
}
ObserverPorts append_compact_observer(examples::Builder& b,const Ports& ports,const Profile& p,bool billboard,NodeId id) {
    if(p.sample_rate!=36000 || p.fft_size!=4096 || !valid_profile(p))
        throw std::invalid_argument("Compact observer frequency layout requires 36000 Hz / 4096");
    if(id<0 || id>INT32_MAX-15)throw std::invalid_argument("Compact observer node ID range");
    for(const auto& node:b.graph.nodes)if(node.id>=id && node.id<=id+15)
        throw std::invalid_argument("Compact observer node IDs overlap existing graph");
    const auto amplitude=observer_amplitude(b,ports,billboard,id);bands(b,amplitude,ports,p,id);
    b.chain(id+6,"SpectralQuantize",id+5,examples::transform({{"bits",literal(std::uint64_t{8})},
        {"min_value",literal(0.)},{"max_value",literal(1.)}}));
    b.chain(id+7,"Spectrogram",id+6,HistoryProcessingParameters{512});
    return {amplitude,{id+6,0},{id+7,0}};
}
}
