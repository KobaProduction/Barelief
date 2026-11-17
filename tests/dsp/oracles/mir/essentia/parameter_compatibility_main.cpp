#include "mir_reference_ports/essentia/native_processor.h"
#include "types.h"
#include <iostream>
using namespace mir_reference_ports::essentia;
int main() {
    try {
        // Native Configurable truncates REAL settings when the declaration is INT.
        make_processor("Pitch2Midi",{{"tuningFrequency",440.9}});
        make_processor("PitchYin",{{"frameSize",1024.9},{"sampleRate",std::int32_t(44100)}});
        bool rejected=false;
        try { make_processor("PitchYin",{{"frameSize",true}}); }
        catch(const mir_essentia_native::EssentiaException&){rejected=true;}
        if(!rejected) return 1;
        rejected=false;
        try {make_processor("NNLSChroma",{{"spectralShape",0.9}});}
        catch(const mir_essentia_native::EssentiaException&){rejected=true;}
        if(!rejected) return 2;
        auto peaks=make_processor("PeakDetection",{{"threshold",std::numeric_limits<float>::quiet_NaN()}});
        peaks->set_input("array",RealVector{0.f,1.f,0.f});peaks->compute();
        if(!std::get<RealVector>(peaks->output("positions")).empty()) return 3;
        std::cout<<"PASS: declared INT/REAL coercion, type rejection, Float32 exclusive bound, native unbounded NaN threshold\n";
        return 0;
    } catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 10;}
}
