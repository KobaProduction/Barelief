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

#include "hpcp.h"
#include "essentiamath.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* HPCP::name = "HPCP";
const char* HPCP::category = "Tonal";
const char* HPCP::description = DOC("Computes a Harmonic Pitch Class Profile (HPCP) from the spectral peaks of a signal. HPCP is a k*12 dimensional vector which represents the intensities of the twelve (k==1) semitone pitch classes (corresponsing to notes from A to G#), or subdivisions of these (k>1).\n"
"\n"
"Exceptions are thrown if \"minFrequency\", \"bandSplitFrequency\" and \"maxFrequency\" are not separated by at least 200Hz from each other, requiring that \"maxFrequency\" be greater than \"bandSplitFrequency\" and \"bandSplitFrequency\" be greater than \"minFrequency\". Other exceptions are thrown if input vectors have different size, if parameter \"size\" is not a positive non-zero multiple of 12 or if \"windowSize\" is less than one hpcp bin (12/size).\n"
"\n"
"References:\n"
"  [1] T. Fujishima, \"Realtime Chord Recognition of Musical Sound: A System\n"
"  Using Common Lisp Music,\" in International Computer Music Conference\n"
"  (ICMC'99), pp. 464-467, 1999.\n\n"
"  [2] E. Gómez, \"Tonal Description of Polyphonic Audio for Music Content\n"
"  Processing,\" INFORMS Journal on Computing, vol. 18, no. 3, pp. 294–304,\n"
"  2006.\n\n"
"  [3] Harmonic pitch class profiles - Wikipedia, the free encyclopedia,\n"
"  https://en.wikipedia.org/wiki/Harmonic_pitch_class_profiles");


const Real HPCP::precision = 0.00001;

void HPCP::configure() {
  _size = parameter("size").toInt();
  if (_size % 12 != 0)
    throw EssentiaException("HPCP: The size parameter is not a multiple of 12.");
  _windowSize = parameter("windowSize").toReal();
  if (_windowSize * _size / 12 < 1.0)
    throw EssentiaException("HPCP: Your windowSize needs to span at least one hpcp bin (windowSize >= 12/size)");
  _referenceFrequency = parameter("referenceFrequency").toReal();
  _nHarmonics = parameter("harmonics").toInt();
  configureFrequencyRange();
  configureWeighting();
  initHarmonicContributionTable();
}

void HPCP::configureFrequencyRange() {
  _minFrequency = parameter("minFrequency").toReal();
  _maxFrequency = parameter("maxFrequency").toReal();
  _splitFrequency = parameter("bandSplitFrequency").toReal();
  _bandPreset = parameter("bandPreset").toBool();
  if (_maxFrequency - _minFrequency < 200.0)
    throw EssentiaException("HPCP: Minimum and maximum frequencies are too close");
  if (!_bandPreset) return;
  if (_splitFrequency - _minFrequency < 200.0)
    throw EssentiaException("HPCP: Low band frequency range too small");
  if (_maxFrequency - _splitFrequency < 200.0)
    throw EssentiaException("HPCP: High band frequency range too small");
}

void HPCP::configureWeighting() {
  const auto weight = toLower(parameter("weightType").toString());
  if (weight == "none") _weightType = NONE;
  else if (weight == "cosine") _weightType = COSINE;
  else if (weight == "squaredcosine") _weightType = SQUARED_COSINE;
  else throw EssentiaException("Invalid weight type for HPCP: ", weight);
  _nonLinear = parameter("nonLinear").toBool();
  _maxShifted = parameter("maxShifted").toBool();
  const auto normalized = toLower(parameter("normalized").toString());
  _normalized = normalized == "unitmax" ? N_UNIT_MAX : normalized == "unitsum" ? N_UNIT_SUM : N_NONE;
  if (_nonLinear && _normalized != N_UNIT_MAX)
    throw EssentiaException("HPCP: Cannot apply non-linear filter when HPCP vector is not normalized to unit max.");
}

void HPCP::initHarmonicContributionTable() {
  _harmonicPeaks.clear();
  for (long long i = 0; i <= _nHarmonics; ++i) {
    Real semitone = 12.0 * log2(i + 1.0);
    const Real octaveWeight = max(1.0, (semitone / 12.0) * .5);
    while (semitone >= 12.0 - precision) semitone -= 12.0;
    const auto same = [semitone](const HarmonicPeak& peak) {
      return peak.semitone > semitone - precision && peak.semitone < semitone + precision;
    };
    const auto entry = std::find_if(_harmonicPeaks.begin(), _harmonicPeaks.end(), same);
    if (entry == _harmonicPeaks.end()) _harmonicPeaks.emplace_back(semitone, 1.0 / octaveWeight);
    else entry->harmonicStrength += 1.0 / octaveWeight;
  }
}

namespace {
int wrapProfileIndex(long long index, int size) {
  const auto wrapped = index % size;
  return static_cast<int>(wrapped < 0 ? wrapped + size : wrapped);
}
}

Real HPCP::binWeight(Real normalizedDistance) const {
  Real weight = _weightType == NONE ? 0.f : cos(M_PI * normalizedDistance);
  if (_weightType == SQUARED_COSINE) weight *= weight;
  return weight;
}

void HPCP::addContributionWithWeight(Real freq, Real mag_lin, vector<Real>& hpcp, Real harmonicWeight) const {
  const int count = hpcp.size();
  const Real resolution = count / 12;
  const Real center = log2(freq / _referenceFrequency) * Real(count);
  const double halfWidth = resolution * _windowSize / 2.0;
  const char* diagnostic = "HPCP: unrepresentable weighted pitch bin";
  const int first = checkedIntIndex(ceil(center - halfWidth), diagnostic);
  const int last = checkedIntIndex(floor(center + halfWidth), diagnostic);
  for (long long i = first; i <= last; ++i) {
    const Real distance = abs(center - Real(i)) / resolution;
    const Real weight = binWeight(distance / _windowSize);
    hpcp[wrapProfileIndex(i, count)] += weight * (mag_lin * mag_lin) * harmonicWeight * harmonicWeight;
  }
}

void HPCP::addContributionWithoutWeight(Real freq, Real mag_lin, vector<Real>& hpcp, Real harmonicWeight) const {
  if (freq <= 0)
    return;

  // Original Fujishima algorithm, basically places the contribution in the
  // bin nearest to the given frequency
  int pcpsize = hpcp.size();

  Real octave = log2(freq/_referenceFrequency);
  int pcpbin = checkedIntIndex(round(pcpsize * octave), "HPCP: unrepresentable pitch bin");

  pcpbin %= pcpsize;
  if (pcpbin < 0)
    pcpbin += pcpsize;

  hpcp[pcpbin] += mag_lin * mag_lin * harmonicWeight * harmonicWeight;
}


// Adds the magnitude contribution of the given frequency as the tonic
// semitone, as well as its possible contribution as a harmonic of another
// pitch.
void HPCP::addContribution(Real freq, Real mag_lin, vector<Real>& hpcp) const {
  vector<HarmonicPeak>::const_iterator it;

  for (it=_harmonicPeaks.begin(); it!= _harmonicPeaks.end(); it++) {
    // Calculate the frequency of the hypothesized fundmental frequency. The
    // _harmonicPeaks data structure always includes at least one element,
    // whose semitone value is 0, thus making this first iteration be freq == f
    Real f = freq * pow(2., -(*it).semitone / 12.0);
    Real harmonicWeight = (*it).harmonicStrength;

    if (_weightType != NONE) {
      addContributionWithWeight(f, mag_lin, hpcp, harmonicWeight);
    }
    else {
      addContributionWithoutWeight(f, mag_lin, hpcp, harmonicWeight);
    }
  }
}


void HPCP::normalizeProfile(vector<Real>& profile) const {
  if (_normalized == N_UNIT_MAX) normalize(profile);
  else if (_normalized == N_UNIT_SUM) normalizeSum(profile);
}

void HPCP::finishProfile(vector<Real>& profile) const {
  normalizeProfile(profile);
  if (_nonLinear) {
    for (auto& value : profile) {
      value = sin(value * M_PI * .5);
      value *= value;
      if (value < .6) value *= value / .6 * value / .6;
    }
  }
  if (_maxShifted) std::rotate(profile.begin(), profile.begin() + argmax(profile), profile.end());
}

namespace {
void sumBands(const vector<Real>& low, const vector<Real>& high, vector<Real>& result) {
  for (std::size_t i = 0; i < result.size(); ++i) result[i] = low[i] + high[i];
}
}

vector<Real> HPCP::contributions(const vector<Real>& frequencies, const vector<Real>& magnitudes) const {
  vector<Real> result(_size, 0.f);
  vector<Real> low(_bandPreset ? _size : 0, 0.f), high(low.size(), 0.f);
  for (std::size_t i = 0; i < frequencies.size(); ++i) {
    const Real frequency = frequencies[i];
    if (!(frequency >= _minFrequency && frequency <= _maxFrequency)) continue;
    auto& destination = !_bandPreset ? result : frequency < _splitFrequency ? low : high;
    addContribution(frequency, magnitudes[i], destination);
  }
  if (_bandPreset) {
    normalizeProfile(low);
    normalizeProfile(high);
    sumBands(low, high, result);
  }
  return result;
}

void HPCP::compute() {
  const auto& frequencies = _frequencies.get();
  const auto& magnitudes = _magnitudes.get();
  if (magnitudes.size() != frequencies.size())
    throw EssentiaException("HPCP: Frequency and magnitude input vectors are not of equal size");
  auto profile = contributions(frequencies, magnitudes);
  finishProfile(profile);
  _hpcp.get() = std::move(profile);
}
