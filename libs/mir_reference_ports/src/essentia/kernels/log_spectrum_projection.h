// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "essentiamath.h"

namespace mir_essentia_native::standard {
namespace log_spectrum {
constexpr int oversampling = 80;

inline int noteCount(int binsPerSemitone, int octaves) {
  if (binsPerSemitone <= 0 || octaves < 0 || octaves >= 10)
    throw EssentiaException("LogSpectrum: invalid pitch grid");
  const auto count = 12LL * octaves * binsPerSemitone + 2LL * (binsPerSemitone / 2 + 1);
  return checkedIntIndex(double(count), "LogSpectrum: pitch grid is out of range");
}

inline std::size_t matrixSize(int frames, int notes) {
  if (frames < 2 || frames > std::numeric_limits<int>::max() / oversampling || notes <= 0 ||
      frames > std::numeric_limits<int>::max() / notes)
    throw EssentiaException("LogSpectrum: projection dimensions exceed source indexing");
  return std::size_t(frames) * notes;
}

inline Real cosinePulse(Real value, Real center, Real width) {
  const Real inverseWidth = 1.0 / width;
  if (std::abs(value - center) <= 0.5 * width)
    return std::cos((value - center) * 2 * M_PI * inverseWidth) * .5 + .5;
  return 0.f;
}

inline Real pitchPulse(Real value, Real center, int binsPerOctave) {
  const Real warped = -binsPerOctave * (log2(center) - log2(value));
  const Real pulse = cosinePulse(warped, 0.0, 2.0);
  const Real density = std::log(2.0) / binsPerOctave;
  return value > 0 ? pulse / (density * value) : 0.f;
}

inline std::vector<Real> linearFrequencies(Real rate, int frames, int factor) {
  std::vector<Real> values;
  const double step = rate * 1.0 / ((frames - 1.f) * 2.f) / factor;
  for (int i = 0; i < factor * frames; ++i) values.push_back(i * step);
  return values;
}

inline std::vector<Real> pitchFrequencies(int bins, int octaves) {
  const int maximumMidi = 21 + octaves * 12;
  std::vector<Real> pitched;
  const Real reciprocal = 1.0 / bins;
  for (int midi = 20; midi < maximumMidi; ++midi)
    for (int bin = 0; bin < bins; ++bin)
      pitched.push_back(440 * std::pow(2.0, 0.083333333333 * (midi + reciprocal * bin - 69)));
  pitched.push_back(440 * std::pow(2.0, 0.083333 * (maximumMidi - 69)));
  return pitched;
}

inline std::vector<Real> fftPulse(const std::vector<Real>& sampled, Real center, Real width) {
  std::vector<Real> window;
  for (int bin = 0; bin < 2 * oversampling; ++bin) window.push_back(cosinePulse(sampled[bin], center, width));
  return window;
}

inline void fillProjectionColumn(std::vector<Real>& out, const std::vector<Real>& samples,
    const std::vector<Real>& activation, const std::vector<Real>& notes, int frame,
    int frames, Real frequency, Real width, int binsPerOctave) {
  const int first = oversampling * (frame - 1);
  for (std::size_t note = 0; note < notes.size(); ++note) {
    const Real center = notes[note];
    if (!(center * std::pow(2.0, 0.084) + width > frequency &&
          center * std::pow(2.0, -0.084 * 2) - width < frequency)) continue;
    auto& bin = out[frame + frames * note];
    for (int tap = 0; tap < 2 * oversampling; ++tap)
      bin += pitchPulse(samples[first + tap], center, binsPerOctave) * activation[tap];
  }
}

inline void projectLogFrequencies(Real rate, int frames, int bins, int octaves, std::vector<Real>& out) {
  const auto required = matrixSize(frames, noteCount(bins, octaves));
  if (out.size() < required || bins > std::numeric_limits<int>::max() / 12)
    throw EssentiaException("LogSpectrum: projection storage is too short");
  const auto fft = linearFrequencies(rate, frames, 1);
  const auto sampled = linearFrequencies(rate, frames, oversampling);
  const Real width = rate / (frames - 1.f);
  const auto notes = pitchFrequencies(bins, octaves);
  const auto activation = fftPulse(sampled, fft[1], width);
  std::fill_n(out.begin(), std::size_t(frames) * notes.size(), Real(0));
  for (int frame = 1; frame < frames; ++frame)
    fillProjectionColumn(out, sampled, activation, notes, frame, frames, fft[frame], width, bins * 12);
}
}
}
