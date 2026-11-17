/*
 * Copyright (C) 2006-2021  Music Technology Group - Universitat Pompeu Fabra
 *
 * This file is part of Essentia
 *
 * Essentia is free software: you can redistribute it and/or modify it under
 * the terms of the GNU Affero General Public License as published by the Free
 * Software Foundation (FSF), either version 3 of the License, or (at your
 * option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or FITNESS
 * FOR A PARTICULAR PURPOSE.  See the GNU General Public License for more
 * details.
 *
 * You should have received a copy of the Affero GNU General Public License
 * version 3 along with this program.  If not, see http://www.gnu.org/licenses/
 */

#include "spectralwhitening.h"
#include "essentiamath.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* SpectralWhitening::name = "SpectralWhitening";
const char* SpectralWhitening::category = "Spectral";
const char* SpectralWhitening::description = DOC("Performs spectral whitening of spectral peaks of a spectrum. The algorithm works in dB scale, but the conversion is done by the algorithm so input should be in linear scale. The concept of 'whitening' refers to 'white noise' or a non-zero flat spectrum. It first computes a spectral envelope similar to the 'true envelope' in [1], and then modifies the amplitude of each peak relative to the envelope. For example, the predominant peaks will have a value close to 0dB because they are very close to the envelope. On the other hand, minor peaks between significant peaks will have lower amplitudes such as -30dB.\n"
"\n"
"The input \"frequencies\" and \"magnitudes\" can be computed using the SpectralPeaks algorithm.\n"
"\n"
"An exception is thrown if the input frequency and magnitude input vectors are of different size.\n"
"\n"
"References:\n"
"  [1] A. Röbel and X. Rodet, \"Efficient spectral envelope estimation and its\n"
"  application to pitch shifting and envelope preservation,\" in International\n"
"  Conference on Digital Audio Effects (DAFx’05), 2005.");

const Real SpectralWhitening::bpfResolution = 100.0;

void SpectralWhitening::configure() {
  _maxFreq = parameter("maxFrequency").toReal()*1.2;//1.2 magic number?
  _spectralRange = parameter("sampleRate").toReal() / 2.0;
}

namespace {
std::pair<int,int> envelopeWindow(Real frequency, Real range, int size) {
  const Real lower = frequency - max(50.0, frequency * 0.34);
  const Real upper = frequency + max(50.0, frequency * 0.58);
  const char* diagnostic = "SpectralWhitening: unrepresentable envelope bin";
  const int first = checkedIntIndex(lower / range * (size - 1.0) + 0.5, diagnostic);
  const int end = checkedIntIndex(upper / range * (size - 1.0) + 0.5, diagnostic);
  const auto begin = std::clamp(first, 0, size - 1);
  return {begin, std::clamp(end, begin + 1, size)};
}

Real envelopeEnergy(const vector<Real>& spectrum, Real frequency, Real range) {
  const auto [first, end] = envelopeWindow(frequency, range, static_cast<int>(spectrum.size()));
  const Real center = first / 2.0 + end / 2.0;
  const Real halfWindow = end - center;
  Real total = 0, average = 0;
  for (int i = first; i < end; ++i) {
    Real weight = 1.0 - abs(Real(i) - center) / halfWindow;
    weight *= weight;
    weight *= weight;
    const Real energyValue = spectrum[i] * spectrum[i];
    weight *= energyValue;
    average += energyValue * weight;
    total += weight;
  }
  if (total != 0) average /= total;
  return average;
}

void validateEnvelopeGeometry(const vector<Real>& spectrum, Real limit, Real spacing) {
  if (spectrum.empty() || spectrum.size() > std::size_t(std::numeric_limits<int>::max()) ||
      !(limit >= spacing))
    throw EssentiaException("SpectralWhitening: spectrum or envelope has insufficient bins");
}
}

void SpectralWhitening::prepareEnvelope(const vector<Real>& spectrum) {
  const Real limit = std::min(_maxFreq, _spectralRange);
  validateEnvelopeGeometry(spectrum, limit, bpfResolution);
  vector<Real> frequencies, energy;
  frequencies.reserve(spectrum.size());
  energy.reserve(spectrum.size());
  for (Real frequency = 0; frequency <= limit; frequency += bpfResolution) {
    if (!(frequency + bpfResolution > frequency))
      throw EssentiaException("SpectralWhitening: envelope frequency cannot advance");
    frequencies.push_back(frequency);
    energy.push_back(envelopeEnergy(spectrum, frequency, _spectralRange));
  }
  energy.back() = energy[energy.size() - 2];
  for (auto& value : energy) value = Real(2.0) * lin2db(sqrt(value));
  _noiseBPF.init(std::move(frequencies), std::move(energy));
}

Real SpectralWhitening::whitenPeak(Real frequency, Real amplitude) {
  if (frequency > _maxFreq - bpfResolution) return db2lin(amplitude / 2.0);
  const Real envelope = _noiseBPF(frequency);
  Real whitened = amplitude > envelope ? 0.f : amplitude > envelope - 30.0 ? amplitude - envelope : -200.f;
  whitened -= 20.0 * frequency / 4000.0;
  return db2lin(whitened / 2.0);
}

void SpectralWhitening::compute() {
  const auto& spectrum = _spectrum.get();
  const auto& frequencies = _frequencies.get();
  const auto& magnitudes = _magnitudes.get();
  if (magnitudes.size() != frequencies.size())
    throw EssentiaException("SpectralWhitening: frequency and magnitude input vectors have different size");
  vector<Real> result(magnitudes.size());
  if (!magnitudes.empty()) {
    prepareEnvelope(spectrum);
    for (std::size_t i = 0; i < magnitudes.size(); ++i)
      result[i] = whitenPeak(frequencies[i], Real(2.0) * lin2db(magnitudes[i]));
  }
  _magnitudesWhite.get() = std::move(result);
}
