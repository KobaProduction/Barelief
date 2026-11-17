// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "algorithmfactory.h"
#include <cmath>
#include <limits>

namespace mir_essentia_native::standard {

// Each analyzer owns the stages and its own clock and reset policy.
class SpectralPeakFrontend {
public:
  struct Settings {
    Real sampleRate;
    int frameSize, hopSize;
    std::string windowType;
    int fftSize; // Zero leaves Spectrum's source default size in effect.
    Real minFrequency, maxFrequency, threshold;
    int maxPeaks;
    bool startFromZero = false;
    bool keepDefaultWindowSize = false;
  };
  struct Frame {
    std::vector<Real> pcm, windowed, spectrum, frequencies, magnitudes;
  };

  explicit SpectralPeakFrontend(const char* cutter = "FrameCutter")
      : cutter_(AlgorithmFactory::create(cutter)) {}

  void configureMelodic(Real sampleRate, int frameSize, int hopSize) {
    constexpr int factor = 4;
    if (frameSize > std::numeric_limits<int>::max() / factor)
      throw EssentiaException("Spectral peak frontend: frameSize exceeds the supported spectrum geometry");
    configure({sampleRate, frameSize, hopSize, "hann", frameSize * factor, 1, 20000, 0, 100});
  }

  void configureVibrato(Real sampleRate, int frameSize, int fftSize) {
    configure({sampleRate, frameSize, 1, "hann", fftSize, 0, 5000, 0, 3, true, true});
  }

  void configure(const Settings& s) {
    cutter_->configure("frameSize", s.frameSize, "hopSize", s.hopSize, "startFromZero", s.startFromZero);
    const auto padding = s.fftSize ? s.fftSize - s.frameSize : 0;
    if (s.keepDefaultWindowSize) window_->configure("zeroPadding", padding, "type", s.windowType);
    else window_->configure("size", s.frameSize, "zeroPadding", padding, "type", s.windowType);
    if (s.fftSize) spectrum_->configure("size", s.fftSize);
    peaks_->configure("minFrequency", s.minFrequency, "maxFrequency", s.maxFrequency,
        "maxPeaks", s.maxPeaks, "sampleRate", s.sampleRate, "magnitudeThreshold", s.threshold, "orderBy", "magnitude");
  }

  void bind(const std::vector<Real>& signal, Frame& f) {
    cutter_->input("signal").set(signal);
    cutter_->output("frame").set(f.pcm);
    window_->input("frame").set(f.pcm);
    window_->output("frame").set(f.windowed);
    spectrum_->input("frame").set(f.windowed);
    spectrum_->output("spectrum").set(f.spectrum);
    peaks_->input("spectrum").set(f.spectrum);
    peaks_->output("frequencies").set(f.frequencies);
    peaks_->output("magnitudes").set(f.magnitudes);
  }

  bool cut(const Frame& f) {
    cutter_->compute();
    return !f.pcm.empty();
  }

  void analyze() {
    window_->compute();
    spectrum_->compute();
    peaks_->compute();
  }

  bool next(const Frame& f) {
    if (!cut(f)) return false;
    analyze();
    return true;
  }

  static void bindWhitening(Algorithm& whitening, const Frame& f, std::vector<Real>& white) {
    whitening.input("spectrum").set(f.spectrum);
    whitening.input("frequencies").set(f.frequencies);
    whitening.input("magnitudes").set(f.magnitudes);
    whitening.output("magnitudes").set(white);
  }

  void resetCutter() { cutter_->reset(); }
  void resetAll() {
    resetCutter();
    window_->reset();
    spectrum_->reset();
    peaks_->reset();
  }

private:
  std::unique_ptr<Algorithm> cutter_;
  std::unique_ptr<Algorithm> window_{AlgorithmFactory::create("Windowing")};
  std::unique_ptr<Algorithm> spectrum_{AlgorithmFactory::create("Spectrum")};
  std::unique_ptr<Algorithm> peaks_{AlgorithmFactory::create("SpectralPeaks")};
};

inline bool hasProminentVibrato(const SpectralPeakFrontend::Frame& frame, Real minimum, Real maximum) {
  using std::log10;
  const auto& frequency = frame.frequencies;
  const auto& magnitude = frame.magnitudes;
  if (frequency.empty() || frequency[0] < minimum || frequency[0] > maximum) return false;
  if (frequency.size() > 1 && (frequency[1] <= maximum || 20 * log10(magnitude[0] / magnitude[1]) < 15))
    return false;
  if (frequency.size() > 2 && (frequency[2] <= maximum || 20 * log10(magnitude[0] / magnitude[2]) < 20))
    return false;
  return true;
}

class SaliencePeakStages {
public:
  struct Settings {
    Real binResolution, referenceFrequency, threshold, compression;
    int harmonics;
    Real harmonicWeight, minFrequency, maxFrequency;
  };
  struct Frame {
    std::vector<Real> salience, bins, values;
  };

  void configure(const Settings& s) {
    salience_->configure("binResolution", s.binResolution, "referenceFrequency", s.referenceFrequency,
        "magnitudeThreshold", s.threshold, "magnitudeCompression", s.compression,
        "numberHarmonics", s.harmonics, "harmonicWeight", s.harmonicWeight);
    peaks_->configure("binResolution", s.binResolution, "referenceFrequency", s.referenceFrequency,
        "minFrequency", s.minFrequency, "maxFrequency", s.maxFrequency);
  }

  void bind(const SpectralPeakFrontend::Frame& spectrum, Frame& f) {
    salience_->input("frequencies").set(spectrum.frequencies);
    salience_->input("magnitudes").set(spectrum.magnitudes);
    salience_->output("salienceFunction").set(f.salience);
    peaks_->input("salienceFunction").set(f.salience);
    peaks_->output("salienceBins").set(f.bins);
    peaks_->output("salienceValues").set(f.values);
  }

  void compute() {
    salience_->compute();
    peaks_->compute();
  }

private:
  std::unique_ptr<Algorithm> salience_{AlgorithmFactory::create("PitchSalienceFunction")};
  std::unique_ptr<Algorithm> peaks_{AlgorithmFactory::create("PitchSalienceFunctionPeaks")};
};
}
