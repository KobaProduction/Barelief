#include "mir_reference_ports/essentia/native_processor.h"
#include "algorithmfactory.h"
namespace mir_reference_ports::essentia {
std::vector<std::string> available_stages() {
    return mir_essentia_native::standard::AlgorithmFactory::names();
}
std::vector<std::string> available_methods() { return {
    "Audio2Midi",
    "Audio2Pitch",
    "ChordsDescriptors",
    "ChordsDetection",
    "ChordsDetectionBeats",
    "Dissonance",
    "HarmonicPeaks",
    "HighResolutionFeatures",
    "HPCP",
    "Inharmonicity",
    "Key",
    "KeyExtractor",
    "MultiPitchKlapuri",
    "MultiPitchMelodia",
    "NNLSChroma",
    "OddToEvenHarmonicEnergyRatio",
    "Pitch2Midi",
    "PitchContours",
    "PitchContourSegmentation",
    "PitchContoursMelody",
    "PitchContoursMonoMelody",
    "PitchContoursMultiMelody",
    "PitchFilter",
    "PitchMelodia",
    "PitchSalienceFunction",
    "PitchSalienceFunctionPeaks",
    "PitchYin",
    "PitchYinFFT",
    "PitchYinProbabilistic",
    "PredominantPitchMelodia",
    "SpectralPeaks",
    "Tristimulus",
    "TuningFrequency",
    "Vibrato",
    "Key.streaming"
}; }
}
