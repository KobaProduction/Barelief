#pragma once
#include <rhythm_replay/replay.h>
#include <dataflow_runtime/runtime.h>

namespace rhythm_replay {
struct SpectrumBeatReplay {
    domain::NumericProcessingGraph graph;
    dataflow_runtime::NumericRuntimeProfile (*attach_operations)(dataflow_runtime::NumericRuntimeProfile);
    domain::NodeId onset,history,stride,beats,tempo;
    domain::PortId beats_port;
    std::size_t block_frames,spectral_history_bytes;
};
// Drives an optional research graph with the same compact STFT ingress and CSV recorder.
Result run_spectrum_beat(const Options&,const SpectrumBeatReplay&);
}
