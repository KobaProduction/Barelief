// Test-only C1 source-closure selection. The production stage registry is
// generated from the complete closed Essentia manifest in support/.
#include "algorithmfactory.h"
#include "spectralpeaks.h"
#include "peakdetection.h"
#include "harmonicpeaks.h"
#include "tuningfrequency.h"
#include "pitchsaliencefunction.h"
#include "pitchsaliencefunctionpeaks.h"
#include "inharmonicity.h"
#include "oddtoevenharmonicenergyratio.h"
#include "tristimulus.h"
#include "dissonance.h"

namespace mir_essentia_native::standard {
Algorithm* AlgorithmFactory::create_unconfigured(const std::string& name) {
    if (name == "PeakDetection") return new PeakDetection;
    if (name == "SpectralPeaks") return new SpectralPeaks;
    if (name == "HarmonicPeaks") return new HarmonicPeaks;
    if (name == "TuningFrequency") return new TuningFrequency;
    if (name == "PitchSalienceFunction") return new PitchSalienceFunction;
    if (name == "PitchSalienceFunctionPeaks") return new PitchSalienceFunctionPeaks;
    if (name == "Inharmonicity") return new Inharmonicity;
    if (name == "OddToEvenHarmonicEnergyRatio") return new OddToEvenHarmonicEnergyRatio;
    if (name == "Tristimulus") return new Tristimulus;
    if (name == "Dissonance") return new Dissonance;
    throw EssentiaException("Method outside C1 test closure: ", name);
}
} // namespace mir_essentia_native::standard
