// SPDX-License-Identifier: AGPL-3.0-or-later
#include "essentia_schema.h"
#include <algorithm>
namespace mir_native_execution::essentia_detail {
namespace {
constexpr Method selected[] = {
    {"mir.essentia.audio2_midi", "Audio2Midi", rt::Mode::ContinuingStream, true},
    {"mir.essentia.audio2_pitch", "Audio2Pitch", rt::Mode::ContinuingStream, true},
    {"mir.essentia.cartesian_to_polar", "CartesianToPolar", rt::Mode::ContinuingStream, false},
    {"mir.essentia.chords_descriptors", "ChordsDescriptors", rt::Mode::IndependentBatch, true},
    {"mir.essentia.chords_detection", "ChordsDetection", rt::Mode::IndependentBatch, true},
    {"mir.essentia.chords_detection_beats", "ChordsDetectionBeats", rt::Mode::IndependentBatch, true},
    {"mir.essentia.dissonance", "Dissonance", rt::Mode::ContinuingStream, true},
    {"mir.essentia.frame_buffer", "FrameBuffer", rt::Mode::ContinuingStream, false},
    {"mir.essentia.frame_cutter", "FrameCutter", rt::Mode::ContinuingStream, false},
    {"mir.essentia.frame_cutter_native_noise", "FrameCutter.native_noise", rt::Mode::ContinuingStream, false},
    {"mir.essentia.harmonic_peaks", "HarmonicPeaks", rt::Mode::ContinuingStream, true},
    {"mir.essentia.high_resolution_features", "HighResolutionFeatures", rt::Mode::ContinuingStream, true},
    {"mir.essentia.hpcp", "HPCP", rt::Mode::ContinuingStream, true},
    {"mir.essentia.iir", "IIR", rt::Mode::ContinuingStream, false},
    {"mir.essentia.inharmonicity", "Inharmonicity", rt::Mode::ContinuingStream, true},
    {"mir.essentia.key", "Key", rt::Mode::ContinuingStream, true},
    {"mir.essentia.key_streaming", "Key.streaming", rt::Mode::IndependentBatch, true},
    {"mir.essentia.key_extractor", "KeyExtractor", rt::Mode::IndependentBatch, true},
    {"mir.essentia.log_spectrum", "LogSpectrum", rt::Mode::ContinuingStream, false},
    {"mir.essentia.low_pass", "LowPass", rt::Mode::ContinuingStream, false},
    {"mir.essentia.magnitude", "Magnitude", rt::Mode::ContinuingStream, false},
    {"mir.essentia.moving_average", "MovingAverage", rt::Mode::ContinuingStream, false},
    // The upstream DC path converts log2(0) to an integer before filtering.
    {"mir.essentia.multi_pitch_klapuri", "MultiPitchKlapuri", rt::Mode::IndependentBatch, true},
    {"mir.essentia.multi_pitch_melodia", "MultiPitchMelodia", rt::Mode::IndependentBatch, true},
    // Provisional source path can read a tuning vector before validating its length.
    {"mir.essentia.nnls_chroma", "NNLSChroma", rt::Mode::IndependentBatch, true},
    {"mir.essentia.noise_adder", "NoiseAdder", rt::Mode::ContinuingStream, false},
    {"mir.essentia.odd_to_even_harmonic_energy_ratio", "OddToEvenHarmonicEnergyRatio", rt::Mode::ContinuingStream, true},
    {"mir.essentia.peak_detection", "PeakDetection", rt::Mode::ContinuingStream, false},
    {"mir.essentia.pitch2_midi", "Pitch2Midi", rt::Mode::ContinuingStream, true},
    {"mir.essentia.pitch_contours", "PitchContours", rt::Mode::IndependentBatch, true},
    {"mir.essentia.pitch_contour_segmentation", "PitchContourSegmentation", rt::Mode::IndependentBatch, true},
    {"mir.essentia.pitch_contours_melody", "PitchContoursMelody", rt::Mode::IndependentBatch, true},
    {"mir.essentia.pitch_contours_mono_melody", "PitchContoursMonoMelody", rt::Mode::IndependentBatch, true},
    {"mir.essentia.pitch_contours_multi_melody", "PitchContoursMultiMelody", rt::Mode::IndependentBatch, true},
    {"mir.essentia.pitch_filter", "PitchFilter", rt::Mode::IndependentBatch, true},
    {"mir.essentia.pitch_melodia", "PitchMelodia", rt::Mode::IndependentBatch, true},
    {"mir.essentia.pitch_salience_function", "PitchSalienceFunction", rt::Mode::ContinuingStream, true},
    {"mir.essentia.pitch_salience_function_peaks", "PitchSalienceFunctionPeaks", rt::Mode::ContinuingStream, true},
    {"mir.essentia.pitch_yin", "PitchYin", rt::Mode::ContinuingStream, true},
    {"mir.essentia.pitch_yin_fft", "PitchYinFFT", rt::Mode::ContinuingStream, true},
    // These provisional source contracts are held pending defined-domain admission.
    {"mir.essentia.pitch_yin_probabilistic", "PitchYinProbabilistic", rt::Mode::IndependentBatch, true},
    {"mir.essentia.pitch_yin_probabilities", "PitchYinProbabilities", rt::Mode::ContinuingStream, false},
    {"mir.essentia.pitch_yin_probabilities_hmm", "PitchYinProbabilitiesHMM", rt::Mode::IndependentBatch, false},
    {"mir.essentia.predominant_pitch_melodia", "PredominantPitchMelodia", rt::Mode::IndependentBatch, true},
    {"mir.essentia.rms", "RMS", rt::Mode::ContinuingStream, false},
    {"mir.essentia.spectral_peaks", "SpectralPeaks", rt::Mode::ContinuingStream, true},
    {"mir.essentia.spectral_whitening", "SpectralWhitening", rt::Mode::ContinuingStream, false},
    {"mir.essentia.spectrum", "Spectrum", rt::Mode::ContinuingStream, false},
    {"mir.essentia.tristimulus", "Tristimulus", rt::Mode::ContinuingStream, true},
    {"mir.essentia.tuning_frequency", "TuningFrequency", rt::Mode::ContinuingStream, true},
    {"mir.essentia.vibrato", "Vibrato", rt::Mode::IndependentBatch, true},
    {"mir.essentia.viterbi", "Viterbi", rt::Mode::IndependentBatch, false},
    {"mir.essentia.windowing", "Windowing", rt::Mode::ContinuingStream, false},
    {"mir.essentia.fft", "FFT", rt::Mode::ContinuingStream, false},
    {"mir.essentia.fftc", "FFTC", rt::Mode::ContinuingStream, false},
};
}
std::span<const Method> methods() { return selected; }
const Method& method(std::string_view kind) {
    const auto found=std::find_if(std::begin(selected),std::end(selected),
        [&](const auto& entry){return kind==entry.kind;});
    if(found==std::end(selected))throw rt::SourceError("UnknownMethod","unregistered Essentia method");
    return *found;
}
}
