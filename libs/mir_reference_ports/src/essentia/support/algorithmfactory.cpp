#include "algorithmfactory.h"
#include "audio2midi.h"
#include "audio2pitch.h"
#include "cartesiantopolar.h"
#include "chordsdescriptors.h"
#include "chordsdetection.h"
#include "chordsdetectionbeats.h"
#include "dissonance.h"
#include "framebuffer.h"
#include "framecutter.h"
#include "framecutternoise.h"
#include "harmonicpeaks.h"
#include "highresolutionfeatures.h"
#include "hpcp.h"
#include "iir.h"
#include "inharmonicity.h"
#include "key.h"
#include "keyextractor.h"
#include "keyextractor.h"
#include "logspectrum.h"
#include "lowpass.h"
#include "magnitude.h"
#include "movingaverage.h"
#include "multipitchklapuri.h"
#include "multipitchmelodia.h"
#include "nnlschroma.h"
#include "noiseadder.h"
#include "oddtoevenharmonicenergyratio.h"
#include "peakdetection.h"
#include "pitch2midi.h"
#include "pitchcontours.h"
#include "pitchcontoursegmentation.h"
#include "pitchcontoursmelody.h"
#include "pitchcontoursmonomelody.h"
#include "pitchcontoursmultimelody.h"
#include "pitchfilter.h"
#include "pitchmelodia.h"
#include "pitchsaliencefunction.h"
#include "pitchsaliencefunctionpeaks.h"
#include "pitchyin.h"
#include "pitchyinfft.h"
#include "pitchyinprobabilistic.h"
#include "pitchyinprobabilities.h"
#include "pitchyinprobabilitieshmm.h"
#include "predominantpitchmelodia.h"
#include "rms.h"
#include "spectralpeaks.h"
#include "spectralwhitening.h"
#include "spectrum.h"
#include "tristimulus.h"
#include "tuningfrequency.h"
#include "vibrato.h"
#include "viterbi.h"
#include "windowing.h"
#include "native_fft.h"
namespace mir_essentia_native::standard {
namespace {
struct Registration {
 const char* name;
 Algorithm* (*create)();
};
template<class T> Registration registration() {
 return {T::name, []() -> Algorithm* { return new T; }};
}
const Registration selected_stages[] = {
 registration<Audio2Midi>(),
 registration<Audio2Pitch>(),
 registration<CartesianToPolar>(),
 registration<ChordsDescriptors>(),
 registration<ChordsDetection>(),
 registration<ChordsDetectionBeats>(),
 registration<Dissonance>(),
 registration<FrameBuffer>(),
 registration<FrameCutter>(),
 registration<FrameCutterNoise>(),
 registration<HarmonicPeaks>(),
 registration<HighResolutionFeatures>(),
 registration<HPCP>(),
 registration<IIR>(),
 registration<Inharmonicity>(),
 registration<Key>(),
 registration<StreamingKeyNative>(),
 registration<KeyExtractor>(),
 registration<LogSpectrum>(),
 registration<LowPass>(),
 registration<Magnitude>(),
 registration<MovingAverage>(),
 registration<MultiPitchKlapuri>(),
 registration<MultiPitchMelodia>(),
 registration<NNLSChroma>(),
 registration<NoiseAdder>(),
 registration<OddToEvenHarmonicEnergyRatio>(),
 registration<PeakDetection>(),
 registration<Pitch2Midi>(),
 registration<PitchContours>(),
 registration<PitchContourSegmentation>(),
 registration<PitchContoursMelody>(),
 registration<PitchContoursMonoMelody>(),
 registration<PitchContoursMultiMelody>(),
 registration<PitchFilter>(),
 registration<PitchMelodia>(),
 registration<PitchSalienceFunction>(),
 registration<PitchSalienceFunctionPeaks>(),
 registration<PitchYin>(),
 registration<PitchYinFFT>(),
 registration<PitchYinProbabilistic>(),
 registration<PitchYinProbabilities>(),
 registration<PitchYinProbabilitiesHMM>(),
 registration<PredominantPitchMelodia>(),
 registration<RMS>(),
 registration<SpectralPeaks>(),
 registration<SpectralWhitening>(),
 registration<Spectrum>(),
 registration<Tristimulus>(),
 registration<TuningFrequency>(),
 registration<Vibrato>(),
 registration<Viterbi>(),
 registration<Windowing>(),
 registration<FFTK>(),
 registration<FFTKComplex>(),
 };
}
std::vector<std::string> AlgorithmFactory::names() {
    std::vector<std::string> result;
    result.reserve(std::size(selected_stages));
    for (const auto& stage : selected_stages) result.emplace_back(stage.name);
    return result;
}
Algorithm* AlgorithmFactory::create_unconfigured(const std::string& name) {
    for (const auto& entry : selected_stages) {
        if (name == entry.name) return entry.create();
    }
    throw EssentiaException("Unavailable selected native algorithm: ", name);
}
}
