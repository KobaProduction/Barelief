// Contract tests for an explicitly reviewed source-bounds/EOF correction.
// Do not run against the unchanged source until the original reachability
// canary and the correction delta are ready. No original-undefined goldens.
#include "mir_reference_ports/essentia/native_processor.h"
#include <cmath>
#include <iostream>
using namespace mir_reference_ports::essentia;
namespace {
struct Notes {RealVector onset,duration,midi;};
Notes analyze(const RealVector& pitches) {
    RealVector audio(pitches.size()*128);
    double phase=0;
    for(std::size_t i=0;i<audio.size();++i) {
        const auto frequency=pitches[i/128]>0 ? pitches[i/128] : 440.f;
        phase+=2*3.14159265358979323846*frequency/44100.;
        audio[i]=0.25f*static_cast<float>(std::sin(phase));
    }
    auto source=make_processor("PitchContourSegmentation");
    source->set_input("pitch",pitches);source->set_input("signal",audio);source->compute();
    return {std::get<RealVector>(source->output("onset")),
        std::get<RealVector>(source->output("duration")),
        std::get<RealVector>(source->output("MIDIpitch"))};
}
bool near(float value,float expected) {return std::abs(value-expected)<=2e-6f+1e-5f*std::abs(expected);}
}
int main() {
    try {
        const auto empty=analyze({});
        if(!empty.onset.empty() || !empty.duration.empty() || !empty.midi.empty()) return 1;
        // Native-defined neighbours keep their original endpoint convention.
        const auto single=analyze({440.f});
        // Preserve the pinned source's degenerate mean-range convention:
        // mean(pitch,0,-1) gives -0, and its MIDI formula yields -Inf.
        // Do not invent a finite one-frame note value in a bounds correction.
        if(single.onset!=RealVector{0.f} || single.duration!=RealVector{0.f} ||
            single.midi.size()!=1 || !std::isinf(single.midi[0]) || single.midi[0]>=0.f) return 2;
        const auto short_note=analyze(RealVector(60,440.f));
        if(short_note.midi!=RealVector{69.f} || short_note.onset!=RealVector{0.f} ||
            short_note.duration.size()!=1 || !near(short_note.duration[0],59.f*128.f/44100.f)) return 3;
        // The long-note source branch must retain its final voiced segment,
        // including the last valid pitch sample, without an invented EOF flush.
        const auto long_note=analyze(RealVector(160,440.f));
        if(long_note.midi!=RealVector{69.f} || long_note.onset!=RealVector{0.f} ||
            long_note.duration.size()!=1 || !near(long_note.duration[0],159.f*128.f/44100.f)) return 4;
        RealVector two(160,440.f);
        for(std::size_t i=80;i<two.size();++i) two[i]=493.883301f;
        const auto changed=analyze(two);
        if(changed.midi.size()!=2 || changed.midi[0]!=69.f || changed.midi[1]!=71.f ||
            changed.onset.size()!=2 || changed.duration.size()!=2 ||
            !near(changed.onset[1]+changed.duration[1],159.f*128.f/44100.f)) return 5;
        std::cout<<"PASS: empty/single/short source-neighbours and corrected long/final voiced segment contracts\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 10;}
}
