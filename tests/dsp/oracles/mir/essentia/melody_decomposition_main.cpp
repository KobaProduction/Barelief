// Test-only lifecycle and bounds checks for the local melody methods.
#include "typed_capture_case.h"
#include <cmath>
#include <iostream>
#include <limits>
#include <numbers>
#include <stdexcept>
#include <string_view>

using namespace mir_reference_ports::essentia;
namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}

std::unique_ptr<NativeProcessor> create(const std::string& method, const Parameters& parameters = {}) {
    return make_processor(method, parameters, {mir_fourier::make_native_kiss_backend(1048576)});
}

void expectSourceError(NativeProcessor& processor, std::string_view message) {
    try { processor.compute(); }
    catch (const mir_essentia_native::EssentiaException& error) {
        check(std::string_view(error.what()).find(message) != std::string_view::npos, "Wrong rejection reason");
        return;
    }
    throw std::runtime_error("Expected native source rejection");
}

void setContours(NativeProcessor& processor, RealMatrix bins, RealMatrix saliences,
    RealVector starts, float duration) {
    processor.set_input("contoursBins", std::move(bins));
    processor.set_input("contoursSaliences", std::move(saliences));
    processor.set_input("contoursStartTimes", std::move(starts));
    processor.set_input("duration", duration);
}

bool emptyPitch(const Value& pitch) {
    if (const auto* values = std::get_if<RealVector>(&pitch)) return values->empty();
    return std::get<RealMatrix>(pitch).empty();
}

void invalidContourGeometry(const std::string& method) {
    auto source = create(method);
    setContours(*source, {{120}}, {}, {0}, .02f);
    expectSourceError(*source, "same number of rows");
    setContours(*source, {{120}}, {{1}}, {}, .02f);
    expectSourceError(*source, "same number of rows");
    setContours(*source, {{120, 120}}, {{1}}, {0}, .02f);
    expectSourceError(*source, "same non-zero row size");
    setContours(*source, {{120}}, {{1}}, {0}, std::numeric_limits<float>::infinity());
    expectSourceError(*source, "time must be finite");
    setContours(*source, {{120}}, {{1}}, {std::numeric_limits<float>::max()}, .02f);
    expectSourceError(*source, "frame index");
}

void validContourGeometry(const std::string& method) {
    auto source = create(method);
    setContours(*source, {}, {}, {}, 0);
    source->compute();
    check(emptyPitch(source->output("pitch")), "Zero-duration EOF did not clear pitch");
    setContours(*source, {{}}, {{}}, {0}, 0);
    if (method == "PitchContoursMelody") source->compute();
    else expectSourceError(*source, "mean of empty array");
    setContours(*source, {{120, 120}}, {{1, 1}}, {0}, .02f);
    source->compute();
    check(!emptyPitch(source->output("pitch")), "Valid contour was lost");
    setContours(*source, {{120}}, {{1}}, {1.f}, .02f);
    if (method == "PitchContoursMultiMelody") source->compute();
    else expectSourceError(*source, "outside the melody pitch mean");
}

void sourceHalfFrameRounding(const std::string& method) {
    auto source = create(method, {{"sampleRate", 8192.f}, {"hopSize", 1024}});
    const float justBeforeHalf = std::nextafter(.5f, 0.f);
    setContours(*source, {}, {}, {}, justBeforeHalf * .125f);
    source->compute();
    check(!emptyPitch(source->output("pitch")), "Source Float32 half-frame rounding changed");
}

void multiKeepsIeeeSalience() {
    auto source = create("PitchContoursMultiMelody");
    setContours(*source, {{120}}, {{std::numeric_limits<float>::quiet_NaN()}}, {0}, .02f);
    source->compute();
    const auto pitches = std::get<RealMatrix>(source->output("pitch"));
    check(!pitches.empty() && pitches.front().size() == 1 && pitches.front()[0] > 100.f,
          "Multi discarded a defined contour because its unused salience was NaN");
}

void setSegmentation(NativeProcessor& source, RealVector pitch, RealVector audio) {
    source.set_input("pitch", std::move(pitch));
    source.set_input("signal", std::move(audio));
}

void segmentationBounds() {
    auto source = create("PitchContourSegmentation");
    setSegmentation(*source, RealVector(160, 440), {});
    expectSourceError(*source, "RMS does not cover");
    setSegmentation(*source, RealVector(160, 440), RealVector(64, .25f));
    expectSourceError(*source, "RMS does not cover");
    setSegmentation(*source, {440}, {});
    source->compute();
    const auto oneFrame = std::get<RealVector>(source->output("MIDIpitch"));
    check(oneFrame.size() == 1 && std::isinf(oneFrame[0]) && oneFrame[0] < 0, "Single-frame MIDI changed");
    setSegmentation(*source, {}, {});
    source->compute();
    check(std::get<RealVector>(source->output("MIDIpitch")).empty(), "Empty pitch did not clear notes");
}

void segmentationFinalIsland() {
    auto source = create("PitchContourSegmentation");
    RealVector pitch(160, 440);
    std::fill(pitch.begin() + 80, pitch.end(), 493.883301f);
    setSegmentation(*source, pitch, RealVector(pitch.size() * 128, .25f));
    source->compute();
    check(std::get<RealVector>(source->output("MIDIpitch")) == RealVector{69, 71}, "Incorrect final voiced island");
    const auto onset = std::get<RealVector>(source->output("onset"));
    const auto duration = std::get<RealVector>(source->output("duration"));
    check(onset.size() == 2 && duration.size() == 2, "Incorrect island count");
    check(std::abs(onset.back() + duration.back() - (159.f * 128 / 44100)) < 2e-6f, "Wrong final endpoint");
}

void segmentationNonprogress() {
    auto source = create("PitchContourSegmentation", {{"minDuration", 1e-6f}});
    setSegmentation(*source, {440, 440}, RealVector(2048, .25f));
    expectSourceError(*source, "pitch split cannot advance");
    setSegmentation(*source, {440}, {});
    source->compute();
    check(std::get<RealVector>(source->output("onset")) == RealVector{0}, "Safe zero-minimum input was rejected");
}

void segmentationSentinels() {
    auto source = create("PitchContourSegmentation");
    setSegmentation(*source, {-440, 440, 0}, {});
    source->compute();
    for (const auto* output : {"onset", "duration", "MIDIpitch"})
        check(std::get<RealVector>(source->output(output)).empty(), "Surplus end produced a note");
    setSegmentation(*source, {-440, 440, 0, 440}, {});
    source->compute();
    check(std::get<RealVector>(source->output("onset")) == RealVector{3.f * 128 / 44100},
          "Reversed source island onset changed");
    check(std::get<RealVector>(source->output("duration")) == RealVector{-2.f * 128 / 44100},
          "Reversed source island duration changed");
    check(std::get<RealVector>(source->output("MIDIpitch")) == RealVector{-std::numeric_limits<float>::infinity()},
          "Reversed source island MIDI changed");
    setSegmentation(*source, {0, 440, -440, 0, 440, -440}, {});
    expectSourceError(*source, "unmatched voiced island boundaries");
}

void runSegmentationRegressions() {
    segmentationBounds();
    segmentationFinalIsland();
    segmentationNonprogress();
    segmentationSentinels();
}

RealVector changingTones() {
    constexpr int samplesPerTone = 4400;
    constexpr int sampleRate = 44100;
    RealVector signal(5 * samplesPerTone);
    double phase = 0;
    for (std::size_t i = 0; i < signal.size(); ++i) {
        const double frequency = 220.0 + 40.0 * (i / samplesPerTone);
        phase += 2 * std::numbers::pi * frequency / sampleRate;
        signal[i] = .25f * std::sin(phase);
    }
    return signal;
}

void melodyLifecycle(const std::string& method) {
    auto source = create(method);
    source->set_input("signal", changingTones());
    source->compute();
    const auto first = source->output("pitch");
    check(!emptyPitch(first), "Missing PCM melody");
    source->compute();
    const auto second = source->output("pitch");
    if (method == "PredominantPitchMelodia") check(second == first, "Predominant automatic reset changed");
    else check(emptyPitch(second), "Expected existing exhausted frame schedule");
    source->reset();
    source->compute();
    check(source->output("pitch") == first, "External reset did not restore the melody result");
}
void runMelodyRegressions() {
    for (const auto* method : {"PitchContoursMelody", "PitchContoursMonoMelody", "PitchContoursMultiMelody"}) {
        invalidContourGeometry(method);
        validContourGeometry(method);
        sourceHalfFrameRounding(method);
    }
    multiKeepsIeeeSalience();
    for (const auto* method : {"PitchMelodia", "PredominantPitchMelodia", "MultiPitchMelodia"})
        melodyLifecycle(method);
}
}

int main(int argc, char** argv) {
    try {
        if (argc == 1) runMelodyRegressions();
        else check(argc == 2 && std::string_view(argv[1]) == "--segmentation", "Unsupported test argument");
        runSegmentationRegressions();
        std::cout << (argc == 1
            ? "PASS contour bounds, RMS rejection, note islands and melody lifecycle\n"
            : "PASS segmentation RMS, nonprogress, final island and pitch sentinels\n");
        return 0;
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
