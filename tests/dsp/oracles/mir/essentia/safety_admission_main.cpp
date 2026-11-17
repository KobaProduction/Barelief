#include "mir_reference_ports/essentia/native_processor.h"
#include "types.h"
#include <iostream>
using namespace mir_reference_ports::essentia;
namespace {
bool rejected_compute(NativeProcessor& stage) {
    try { stage.compute(); } catch(const mir_essentia_native::EssentiaException&) {return true;}
    return false;
}
}
int main() {
    try {
        // Undefined source branch guarded in both interpolation modes.
        for(bool interpolation:{false,true}) {
            auto peaks=make_processor("PeakDetection",{{"range",1.f},{"minPosition",0.f},
                {"maxPosition",1.f},{"interpolate",interpolation}});
            peaks->set_input("array",RealVector{0.f,1.f});
            if(!rejected_compute(*peaks)) return 1;
            // The exact defined two-bin neighbour identified in review survives.
            auto safe=make_processor("PeakDetection",{{"range",1.f},{"minPosition",0.25f},
                {"maxPosition",1.f},{"interpolate",interpolation}});
            safe->set_input("array",RealVector{0.f,1.f});safe->compute();
            if(std::get<RealVector>(safe->output("positions"))!=RealVector{1.f} ||
               std::get<RealVector>(safe->output("amplitudes"))!=RealVector{1.f}) return 2;
        }
        auto nan_peaks=make_processor("PeakDetection");
        const auto nan=std::numeric_limits<float>::quiet_NaN();
        nan_peaks->set_input("array",RealVector{nan,1.f,0.f});
        if(!rejected_compute(*nan_peaks)) return 6;
        nan_peaks->set_input("array",RealVector{0.f,1.f,nan});
        nan_peaks->compute();  // Defined original terminal path must survive.
        if(!std::get<RealVector>(nan_peaks->output("positions")).empty()) return 7;
        auto salience=make_processor("PitchSalienceFunction",
            {{"harmonicWeight",0.f},{"numberHarmonics",std::int32_t(601)}});
        salience->set_input("frequencies",RealVector{});
        salience->set_input("magnitudes",RealVector{});salience->compute();
        if(std::get<RealVector>(salience->output("salienceFunction"))!=RealVector(600,0.f)) return 3;
        salience->set_input("frequencies",RealVector{55.f});
        salience->set_input("magnitudes",RealVector{1.f});salience->compute();
        auto expected=RealVector(600,0.f);expected[0]=1.f;
        if(std::get<RealVector>(salience->output("salienceFunction"))!=expected) return 4;
        salience->set_input("frequencies",RealVector{100000.f});
        if(!rejected_compute(*salience)) return 5;
        auto defined=make_processor("PitchSalienceFunction",
            {{"harmonicWeight",0.8f},{"numberHarmonics",std::int32_t(601)}});
        defined->set_input("frequencies",RealVector{100000.f});
        defined->set_input("magnitudes",RealVector{1.f});defined->compute();
        std::cout<<"PASS: exact unsafe accesses rejected; two-bin positive-start, empty/low-frequency PSF and nonzero-weight neighbour preserved\n";
        return 0;
    }catch(const std::exception& error){std::cerr<<error.what()<<'\n';return 10;}
}
