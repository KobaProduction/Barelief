// SPDX-License-Identifier: AGPL-3.0-or-later
#include "full_comparison_catalog.h"
#include <stdexcept>

namespace full_comparison {
namespace {
rhythm_frontend::Port frame_port(const Composition& composition) {
    for(const auto& edge:composition.graph.graph.edges)
        if(edge.to==composition.frontend.unwindowed_pcm.node && edge.input_port==0)return {edge.from,edge.output_port};
    throw std::invalid_argument("FullComparison framed PCM publication missing");
}
void configure_limits(Composition& result) {
    result.graph.limits.max_nodes=512;result.graph.limits.max_edges=4096;
    result.graph.limits.frame.max_elements=4194304;result.graph.limits.frame.max_payload_bytes=16777216;
    result.graph.graph.graph_id="full-comparison-v1";
}
}
Composition make(const Config& config) {
    if(!rhythm_frontend::valid_profile(config.frontend))throw std::invalid_argument("FullComparison frontend profile");
    Composition result{rhythm_frontend::make(config.frontend,config.source_rate,config.packet_samples)};
    result.configuration=config;
    result.frontend=rhythm_frontend::endpoints();
    result.analysis_frame=frame_port(result);
    configure_limits(result);
    if(config.observer)result.observer=rhythm_frontend::append_compact_observer(result.graph,result.frontend,config.frontend,
        config.frontend.sample_rate==36000 && config.frontend.fft_size==4096);
    detail::append_librosa(result,config);detail::append_aubio_btrack(result,config);
    detail::reuse_identical_aubio(result);
    detail::append_madmom(result,config);detail::append_essentia(result,config);return result;
}
NumericExampleGraph finish_example(Composition&& result) {
    return {"full-comparison-v1","FullComparison: all classical methods",result.graph.finish()};
}
NumericExampleGraph example(const Config& config) {return finish_example(make(config));}
}
