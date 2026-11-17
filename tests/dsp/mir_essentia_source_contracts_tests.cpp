#include "mir_test_cases.h"
// Focused contract checks for the Essentia overlap with shared DSP.
#include "typed_capture_case.h"
#include "execution_context.h"
#include "spectral_peak_frontend.h"
#include <dsp_kernels/sparse_markov.h>
#include <rhythm_reference_ports/interpolated_peaks.h>
#include <array>
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string_view>

namespace {
using IntVector = std::vector<std::int32_t>;

void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

void rejected(NativeProcessor& processor, std::string_view reason) {
    try { processor.compute(); }
    catch (const mir_essentia_native::EssentiaException& error) {
        require(std::string_view(error.what()).find(reason) != std::string_view::npos, "Wrong source rejection");
        return;
    }
    throw std::runtime_error("Unsafe source input was accepted");
}

void peakDistanceProfiles() {
    const float distance = std::nextafter(2.f, std::numeric_limits<float>::infinity());
    const RealVector signal{0, 0, 3, 0, 2, 0, 0};
    auto essentia = make_processor("PeakDetection", {{"range", 6.f}, {"maxPosition", 6.f},
        {"minPeakDistance", distance}, {"interpolate", false}});
    essentia->set_input("array", signal);
    essentia->compute();
    require(std::get<RealVector>(essentia->output("positions")) == RealVector{2, 4}, "Essentia rounded strict bounds changed");

    rhythm_reference_ports::InterpolatedPeakConfig config;
    config.range = config.maximum = 6;
    config.minimum_distance = distance;
    config.interpolate = false;
    rhythm_reference_ports::PreparedInterpolatedPeaks rhythm;
    require(rhythm.prepare(signal.size(), config) && rhythm.process(signal), "Rhythm peak profile failed");
    require(rhythm.peaks().size() == 1 && rhythm.peaks().front().position == 2, "Rhythm difference-based distance changed");
}

void peakIeeeAndAdmission() {
    auto peak = make_processor("PeakDetection");
    const auto inf = std::numeric_limits<float>::infinity();
    const auto nan = std::numeric_limits<float>::quiet_NaN();
    peak->set_input("array", RealVector{0, 1, -inf, 0, 0});
    peak->compute();
    for (const auto* name : {"positions", "amplitudes"}) {
        const auto values = std::get<RealVector>(peak->output(name));
        require(values.size() == 1 && std::isnan(values[0]), "Defined source IEEE interpolation changed");
    }
    peak->set_input("array", RealVector{nan, 1, 0});
    rejected(*peak, "non-advancing");
    peak->set_input("array", RealVector{0, 1, nan});
    peak->compute();
    require(std::get<RealVector>(peak->output("positions")).empty(), "Defined NaN terminal branch changed");

    const auto tiny = std::numeric_limits<float>::denorm_min();
    auto underflow = make_processor("PeakDetection", {{"range", tiny}});
    underflow->set_input("array", RealVector{0, 1, 0});
    rejected(*underflow, "starting bin");
}

RealVector processSignal(NativeProcessor& processor, RealVector input) {
    processor.set_input("signal", std::move(input));
    processor.compute();
    return std::get<RealVector>(processor.output("signal"));
}

void filterState() {
    auto iir = make_processor("IIR", {{"numerator", RealVector{1, .5f}}, {"denominator", RealVector{1}}});
    const auto tiny = std::numeric_limits<float>::denorm_min() * 4;
    require(processSignal(*iir, {tiny, 0, 2}) == RealVector{tiny, 0, 2}, "Subnormal delay flush changed");
    require(processSignal(*iir, {0}) == RealVector{1}, "IIR did not retain its state");
    iir->reset();
    require(processSignal(*iir, {0}) == RealVector{0}, "IIR reset did not clear the delay");

    auto ieee = make_processor("IIR", {{"numerator", RealVector{1}},
        {"denominator", RealVector{std::numeric_limits<float>::quiet_NaN()}}});
    require(std::isnan(processSignal(*ieee, {1}).front()), "IIR IEEE coefficient profile changed");
    auto average = make_processor("MovingAverage", {{"size", std::int32_t(2)}});
    require(processSignal(*average, {2, 4}) == RealVector{1, 3}, "MovingAverage output changed");
    require(processSignal(*average, {0}) == RealVector{2}, "MovingAverage state changed");
}

void windowAndFrameClocks() {
    auto window = make_processor("Windowing", {{"type", std::string("square")}, {"normalized", false},
        {"zeroPhase", true}, {"splitPadding", true}, {"zeroPadding", std::int32_t(3)}});
    window->set_input("frame", RealVector{1, 2, 3, 4, 5});
    window->compute();
    require(std::get<RealVector>(window->output("frame")) == RealVector{2, 3, 4, 5, 0, 0, 0, 1},
        "Source combined zero phase and split padding changed");
    auto cutter = make_processor("FrameCutter", {{"frameSize", std::int32_t(5)}, {"hopSize", std::int32_t(3)}});
    cutter->set_input("signal", RealVector{1, 2, 3, 4});
    const std::array<RealVector, 4> frames{{{0, 0, 0, 1, 2}, {1, 2, 3, 4, 0}, {4, 0, 0, 0, 0}, {}}};
    for (const auto& expected : frames) {
        cutter->compute();
        require(std::get<RealVector>(cutter->output("frame")) == expected, "Odd frame centering or EOF changed");
    }
    cutter->reset();
    cutter->compute();
    require(std::get<RealVector>(cutter->output("frame")) == frames.front(), "FrameCutter reset changed the first frame");
}

RealVector klapuriTones() {
    RealVector signal(160);
    for (std::size_t i = 0; i < signal.size(); ++i)
        signal[i] = float(.25 * std::sin(2 * std::numbers::pi * (i < 80 ? 500 : 750) * i / 8000));
    return signal;
}

void checkKlapuriFrame(const mir_essentia_native::standard::SpectralPeakFrontend::Frame& spectra,
    const mir_essentia_native::standard::SaliencePeakStages::Frame& pitches) {
    require(spectra.pcm.size() == 64 && spectra.windowed.size() == 256 && spectra.spectrum.size() == 129,
        "Shared Klapuri FFT geometry changed");
    require(!spectra.frequencies.empty() && spectra.frequencies.size() == spectra.magnitudes.size(),
        "Shared Klapuri peak pairing changed");
    require(pitches.bins.size() == pitches.values.size(), "Shared Klapuri salience pairing changed");
}

void sharedKlapuriFrontend() {
    using namespace mir_essentia_native::standard;
    const NativeProviderScope provider(mir_fourier::make_native_kiss_backend(4096));
    SpectralPeakFrontend spectrum;
    SaliencePeakStages salience;
    spectrum.configureMelodic(8000, 64, 32);
    salience.configure({10, 55, 40, 1, 10, .8f, 80, 1760});
    const auto signal = klapuriTones();
    SpectralPeakFrontend::Frame spectra;
    SaliencePeakStages::Frame pitches;
    spectrum.bind(signal, spectra);
    salience.bind(spectra, pitches);
    std::size_t frames = 0;
    while (spectrum.next(spectra)) {
        salience.compute();
        ++frames;
        checkKlapuriFrame(spectra, pitches);
    }
    require(frames == 6, "Shared Klapuri source clock changed");
}

void viterbiTieAndAdmission() {
    auto method = make_processor("Viterbi");
    method->set_input("initialization", RealVector{1, 1});
    method->set_input("fromIndex", IntVector{1, 0, -1});
    method->set_input("toIndex", IntVector{0, 0, -1});
    method->set_input("transitionProbabilities", RealVector{1, 1});
    method->set_input("observationProbabilities", RealMatrix{{1, 1, 3}, {1, 1, 4}});
    method->compute();
    require(std::get<IntVector>(method->output("path")) == IntVector{1, 0},
        "Viterbi did not retain supplied tie order and unused suffixes");
    method->set_input("fromIndex", IntVector{1});
    rejected(*method, "insufficient edge");
    method->set_input("fromIndex", IntVector{1, -1});
    rejected(*method, "transition state");
    method->set_input("fromIndex", IntVector{1, 0});
    method->set_input("observationProbabilities", RealMatrix{{1, 0}, {1}});
    rejected(*method, "observation row");
    method->set_input("observationProbabilities", RealMatrix{{0, 0}});
    method->compute();
    require(std::get<IntVector>(method->output("path")) == IntVector{1}, "Viterbi zero-mass continuation changed");
}

void hmmAndSparseAdmission() {
    auto hmm = make_processor("PitchYinProbabilitiesHMM");
    hmm->set_input("pitchCandidates", RealMatrix{{69}, {69}});
    hmm->set_input("probabilities", RealMatrix{{1}});
    rejected(*hmm, "frame counts");
    hmm->set_input("probabilities", RealMatrix{{1}, {}});
    rejected(*hmm, "candidate frame");
    hmm->set_input("probabilities", RealMatrix{{1, 0}, {1}, {}});
    hmm->compute();
    require(std::get<RealVector>(hmm->output("pitch")) == RealVector{440, 440}, "HMM candidate projection changed");
    const std::array<std::size_t, 3> invalidOffsets{0, 4, 1};
    const std::array<std::uint32_t, 1> edges{0};
    const std::array<float, 1> values{0};
    const std::array<float, 2> row{0, 0};
    std::array<float, 2> result{42, 42};
    std::array<std::uint32_t, 2> path{7, 7};
    require(!dsp_kernels::sparse_viterbi_step({invalidOffsets, edges, values, values}, row, row, result, path),
        "Malformed sparse view was accepted");
    require(result == std::array<float, 2>{42, 42} && path == std::array<std::uint32_t, 2>{7, 7},
        "Sparse Viterbi changed outputs before admission");
    const std::array<std::size_t, 3> validOffsets{0, 0, 1};
    const std::array<std::uint32_t, 1> invalidPredecessor{2};
    require(!dsp_kernels::sparse_viterbi_step({validOffsets, invalidPredecessor, values, values}, row, row, result, path),
        "Out-of-range sparse predecessor was accepted");
    require(!dsp_kernels::sparse_forward_step({invalidOffsets, edges, values, values}, row, row, result),
        "Malformed sparse forward view was accepted");
    require(!dsp_kernels::sparse_forward_step({validOffsets, invalidPredecessor, values, values}, row, row, result),
        "Out-of-range sparse forward predecessor was accepted");
    require(result == std::array<float, 2>{42, 42} && path == std::array<std::uint32_t, 2>{7, 7},
        "Sparse step changed outputs before structural admission");
}

RealVector changingPitchPcm(std::size_t count) {
    constexpr float rate = 44100;
    RealVector samples(count);
    double phase = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const auto segment = i * 5 / count;
        phase += 2 * std::numbers::pi * (175 + 38 * segment) / rate;
        samples[i] = static_cast<float>(.25 * std::sin(phase));
    }
    return samples;
}

ExecutionOptions sourceFourier() { return {mir_fourier::make_native_kiss_backend(32768)}; }

void safeKlapuri() {
    auto method = make_processor("MultiPitchKlapuri", {}, sourceFourier());
    method->set_input("signal", changingPitchPcm(6144));
    method->compute();
    const auto rows = std::get<RealMatrix>(method->output("pitch"));
    require(!rows.empty(), "Corrected Klapuri did not emit notes for the changing tones");
    for (const auto& row : rows)
        for (const auto value : row)
            require(std::isfinite(value) && value > 0, "Corrected Klapuri emitted an invalid frequency");
    method->compute();
    require(std::get<RealMatrix>(method->output("pitch")) == rows, "Klapuri EOF destroyed accumulated notes");
}

void safeProbabilityFrame() {
    auto stage = make_processor("PitchYinProbabilities", {}, sourceFourier());
    stage->set_input("signal", RealVector(2048, 0.f));
    stage->compute();
    require(std::get<float>(stage->output("RMS")) == 0, "pYIN zero frame RMS changed");
    require(std::get<RealVector>(stage->output("pitch")).empty() &&
            std::get<RealVector>(stage->output("probabilities")).empty(), "pYIN zero frame emitted candidates");
    stage->set_input("signal", RealVector(2049, 0.f));
    rejected(*stage, "even size");
}

void checkedProbabilityMidiDomain() {
    using mir_essentia_native::Real;
    constexpr Real rate = 128 * std::numeric_limits<Real>::denorm_min();
    auto stage = make_processor("PitchYinProbabilities", {{"sampleRate", rate}, {"preciseTime", true}}, sourceFourier());
    constexpr std::array<Real,8> period{0.f, 1.f, .3f, -.75f, -1.f, -.25f, .5f, -.2f};
    RealVector frame(128);
    for (std::size_t i = 0; i < frame.size(); ++i) frame[i] = period[i % period.size()];
    stage->set_input("signal", frame);
    rejected(*stage, "candidate frequency outside the native MIDI domain");
}

void safeProbabilisticPitch() {
    auto method = make_processor("PitchYinProbabilistic", {}, sourceFourier());
    method->set_input("signal", changingPitchPcm(3000));
    method->compute();
    const auto pitch = std::get<RealVector>(method->output("pitch"));
    const auto probability = std::get<RealVector>(method->output("voicedProbabilities"));
    require(pitch.size() == 5 && probability.size() == pitch.size(), "pYIN default source clock or port pairing changed");
    method->compute();
    require(std::get<RealVector>(method->output("pitch")) == pitch &&
            std::get<RealVector>(method->output("voicedProbabilities")) == probability,
            "pYIN automatic reset did not restore the same signal result");
}

void checkedNnlsTuning() {
    auto method = make_processor("NNLSChroma", {{"tuningMode", std::string("local")}});
    const RealVector frame(256, 0.f);
    method->set_input("meanTuning", RealVector{1, 0, 0});
    method->set_input("localTuning", RealVector{.999f, 0});
    method->set_input("logSpectrogram", RealMatrix{frame, {0}});
    rejected(*method, "size should be 256");
    method->set_input("logSpectrogram", RealMatrix{frame, frame});
    method->set_input("meanTuning", RealVector{1, 0});
    rejected(*method, "mean tuning");
    method->set_input("meanTuning", RealVector{1, 0, 0});
    method->set_input("localTuning", RealVector{0});
    rejected(*method, "local tuning");
    method->set_input("localTuning", RealVector{1, 0});
    rejected(*method, "tuning shift");
    method->set_input("localTuning", RealVector{.999f, 0});
    method->compute();
    require(std::get<RealMatrix>(method->output("semitoneSpectrum")) == RealMatrix(2, RealVector(84, 0.f)),
        "Defined shift-2 zero NNLS frame changed");
}

void checkedBeatClock() {
    auto method = make_processor("ChordsDetectionBeats", {{"sampleRate", 1.f}, {"hopSize", std::int32_t(1)}});
    RealVector chroma{1,0,0,0,1,0,0,1,0,0,0,0};
    method->set_input("pcp", RealMatrix(3, chroma));
    method->set_input("ticks", RealVector{-1, 0});
    rejected(*method, "negative beat frame");
    method->set_input("ticks", RealVector{0, std::numeric_limits<float>::infinity()});
    rejected(*method, "frame-index range");
    method->set_input("ticks", RealVector{-.25f, 0});
    method->compute();
    require(std::get<std::vector<std::string>>(method->output("chords")).size() == 1,
            "Defined negative fractional tick no longer truncates to frame zero");
}

}

int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--peaks-and-windowing", [] { peakDistanceProfiles(); peakIeeeAndAdmission(); filterState(); windowAndFrameClocks(); }},
        {"--klapuri-laid-out-inputs", [] { sharedKlapuriFrontend(); safeKlapuri(); }},
        {"--decoder-state-and-probability", [] { viterbiTieAndAdmission(); hmmAndSparseAdmission(); safeProbabilityFrame(); checkedProbabilityMidiDomain(); safeProbabilisticPitch(); }},
        {"--tuning-and-beat-clock", [] { checkedNnlsTuning(); checkedBeatClock(); }}
    });
}
