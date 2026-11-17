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

#include "harmonicpeaks.h"
#include "essentiamath.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* HarmonicPeaks::name = "HarmonicPeaks";
const char* HarmonicPeaks::category = "Tonal";
const char* HarmonicPeaks::description = DOC("This algorithm finds the harmonic peaks of a signal given its spectral peaks and its fundamental frequency.\n"
"Note:\n"
"  - \"tolerance\" parameter defines the allowed fixed deviation from ideal harmonics, being a percentage over the F0. For example: if the F0 is 100Hz you may decide to allow a deviation of 20%, that is a fixed deviation of 20Hz; for the harmonic series it is: [180-220], [280-320], [380-420], etc.\n" 
"  - If \"pitch\" is zero, it means its value is unknown, or the sound is unpitched, and in that case the HarmonicPeaks algorithm returns an empty vector.\n"
"  - The output frequency and magnitude vectors are of size \"maxHarmonics\". If a particular harmonic was not found among spectral peaks, its ideal frequency value is output together with 0 magnitude.\n"
"This algorithm is intended to receive its \"frequencies\" and \"magnitudes\" inputs from the SpectralPeaks algorithm.\n"
"  - When input vectors differ in size or are empty, an exception is thrown. Input vectors must be ordered by ascending frequency excluding DC components and not contain duplicates, otherwise an exception is thrown.\n"
"\n"
"References:\n"
"  [1] Harmonic Spectrum - Wikipedia, the free encyclopedia,\n"
"  http://en.wikipedia.org/wiki/Harmonic_spectrum");

bool sortCandidates(const std::pair<Real, std::pair<int, int> >& x, const std::pair<Real, std::pair<int, int> >& y) {
  return x.first < y.first;
}


void HarmonicPeaks::configure() {
  _maxHarmonics = parameter("maxHarmonics").toInt();
  _ratioTolerance = parameter("tolerance").toReal();
  _ratioMax = (Real) _maxHarmonics + _ratioTolerance;
}

namespace {
void validateHarmonicFrequencies(const vector<Real>& frequencies) {
  if (frequencies.size() > std::size_t(std::numeric_limits<int>::max()) || frequencies.front() <= 0)
    throw EssentiaException("HarmonicPeaks: spectral peak frequencies must be greater than 0Hz and within the index range");
  for (std::size_t i = 1; i < frequencies.size(); ++i) {
    if (frequencies[i] < frequencies[i - 1])
      throw EssentiaException("HarmonicPeaks: spectral peaks input must be ordered by frequency");
    if (frequencies[i] == frequencies[i - 1])
      throw EssentiaException("HarmonicPeaks: duplicate spectral peak found, peaks cannot be duplicated");
    if (frequencies[i] <= 0)
      throw EssentiaException("HarmonicPeaks: spectral peak frequencies must be greater than 0Hz");
  }
}

bool preferHarmonic(const std::pair<int,Real>& current, Real distance, Real magnitude,
                    const vector<Real>& magnitudes) {
  if (current.first == -1 || distance < current.second) return true;
  return distance == current.second && magnitude > magnitudes[current.first];
}
}

vector<std::pair<int,Real>> HarmonicPeaks::selectPeaks(const vector<Real>& frequencies,
    const vector<Real>& magnitudes, Real fundamental) const {
  vector<std::pair<int,Real>> candidates(_maxHarmonics, {-1, 0});
  for (int i = 0; i < int(frequencies.size()); ++i) {
    const Real ratio = frequencies[i] / fundamental;
    const int harmonic = checkedIntIndex(round(ratio), "HarmonicPeaks: unrepresentable harmonic index");
    const Real distance = abs(ratio - harmonic);
    if (!(distance <= _ratioTolerance && ratio <= _ratioMax && harmonic > 0)) continue;
    if (harmonic > _maxHarmonics) throw EssentiaException("HarmonicPeaks: harmonic index exceeds the configured range");
    auto& candidate = candidates[harmonic - 1];
    if (preferHarmonic(candidate, distance, magnitudes[i], magnitudes)) candidate = {i, distance};
  }
  return candidates;
}

void HarmonicPeaks::writePeaks(const vector<std::pair<int,Real>>& selected, const vector<Real>& frequencies,
    const vector<Real>& magnitudes, Real fundamental) {
  auto& outFrequency = _harmonicFrequencies.get();
  auto& outMagnitude = _harmonicMagnitudes.get();
  outFrequency.resize(selected.size());
  outMagnitude.resize(selected.size());
  for (int i = 0; i < int(selected.size()); ++i) {
    const int peak = selected[i].first;
    outFrequency[i] = peak < 0 ? (i + 1) * fundamental : frequencies[peak];
    outMagnitude[i] = peak < 0 ? 0.f : magnitudes[peak];
  }
}

void HarmonicPeaks::compute() {
  const auto& frequencies = _frequencies.get();
  const auto& magnitudes = _magnitudes.get();
  const Real fundamental = _pitch.get();
  if (magnitudes.size() != frequencies.size())
    throw EssentiaException("HarmonicPeaks: frequency and magnitude input vectors must have the same size");
  if (fundamental < 0) throw EssentiaException("HarmonicPeaks: input pitch must be greater than zero");
  if (frequencies.empty() || fundamental == 0) {
    _harmonicFrequencies.get().clear();
    _harmonicMagnitudes.get().clear();
    return;
  }
  validateHarmonicFrequencies(frequencies);
  writePeaks(selectPeaks(frequencies, magnitudes, fundamental), frequencies, magnitudes, fundamental);
}
