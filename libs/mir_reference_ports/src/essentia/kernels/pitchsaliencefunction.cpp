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

#include "pitchsaliencefunction.h"
#include "cent_bins.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* PitchSalienceFunction::name = "PitchSalienceFunction";
const char* PitchSalienceFunction::category = "Pitch";
const char* PitchSalienceFunction::description = DOC("This algorithm computes the pitch salience function of a signal frame given its spectral peaks. The salience function covers a pitch range of nearly five octaves (i.e., 6000 cents), starting from the \"referenceFrequency\", and is quantized into cent bins according to the specified \"binResolution\". The salience of a given frequency is computed as the sum of the weighted energies found at integer multiples (harmonics) of that frequency. \n"
"\n"
"This algorithm is intended to receive its \"frequencies\" and \"magnitudes\" inputs from the SpectralPeaks algorithm. The output is a vector of salience values computed for the cent bins. The 0th bin corresponds to the specified \"referenceFrequency\".\n"
"\n"
"If both input vectors are empty (i.e., no spectral peaks are provided), a zero salience function is returned. Input vectors must contain positive frequencies, must not contain negative magnitudes and these input vectors must be of the same size, otherwise an exception is thrown. It is highly recommended to avoid erroneous peak duplicates (peaks of the same frequency occurring more than once), but it is up to the user's own control and no exception will be thrown.\n"
"\n"
"References:\n"
"  [1] J. Salamon and E. Gómez, \"Melody extraction from polyphonic music\n"
"  signals using pitch contour characteristics,\" IEEE Transactions on Audio,\n"
"  Speech, and Language Processing, vol. 20, no. 6, pp. 1759–1770, 2012.\n");

void PitchSalienceFunction::configure() {
  _referenceFrequency = parameter("referenceFrequency").toReal();
  _binResolution = parameter("binResolution").toReal();
  _magnitudeThreshold = parameter("magnitudeThreshold").toReal();
  _magnitudeCompression = parameter("magnitudeCompression").toReal();
  _numberHarmonics = parameter("numberHarmonics").toInt();
  _harmonicWeight = parameter("harmonicWeight").toReal();

  const char* geometry = "PitchSalienceFunction: unrepresentable cent geometry";
  _numberBins = checkedIntIndex(floor(6000.0 / _binResolution), geometry);
  _binsInSemitone = checkedIntIndex(floor(100.0 / _binResolution), geometry);
  _binsInOctave = 1200.0 / _binResolution;
  _referenceTerm = 0.5 - _binsInOctave * log2(_referenceFrequency);
  _magnitudeThresholdLinear = 1.0 / pow(10.0, _magnitudeThreshold / 20.0);
  configureWeights();
}

void PitchSalienceFunction::configureWeights() {
  _nearestBinsWeights.assign(std::size_t(_binsInSemitone) + 1, 0.f);
  if (_harmonicWeight == 0) {
    _harmonicWeights.assign(600, 0.f);
    _harmonicWeights.front() = 1;
    _nearestBinsWeights.front() = 1;
    return;
  }
  _harmonicWeights.resize(_numberHarmonics);
  for (int h = 0; h < _numberHarmonics; ++h) _harmonicWeights[h] = pow(_harmonicWeight, h);
  for (std::size_t b = 0; b < _nearestBinsWeights.size(); ++b)
    _nearestBinsWeights[b] = centBinWeight(b, _binsInSemitone);
}

namespace {
void validateSaliencePeaks(const vector<Real>& frequencies, const vector<Real>& magnitudes) {
  if (frequencies.size() != magnitudes.size() || frequencies.size() > std::size_t(std::numeric_limits<int>::max()))
    throw EssentiaException("PitchSalienceFunction: frequency and magnitude input vectors must have the same size");
  for (std::size_t i = 0; i < frequencies.size(); ++i) {
    if (frequencies[i] <= 0)
      throw EssentiaException("PitchSalienceFunction: spectral peak frequencies must be positive");
    if (magnitudes[i] <= 0)
      throw EssentiaException("PitchSalienceFunction: spectral peak magnitudes must be positive");
  }
}
}

void PitchSalienceFunction::accumulatePeak(Real frequency, Real magnitude, vector<Real>& output) {
  const Real factor = pow(magnitude, _magnitudeCompression);
  for (int harmonic = 0; harmonic < _numberHarmonics; ++harmonic) {
    const Real subharmonic = frequency / (harmonic + 1);
    if (subharmonic == 0) break;
    const int center = frequencyToCentBin(subharmonic);
    if (center < 0) break;
    accumulateHarmonic(center, harmonic, factor, output);
  }
}

void PitchSalienceFunction::accumulateHarmonic(int center, int harmonic, Real factor,
                                               vector<Real>& output) const {
  const auto [first, last] = centBinInterval(center, _binsInSemitone, _numberBins);
  if (first <= last && std::size_t(harmonic) >= _harmonicWeights.size())
    throw EssentiaException("PitchSalienceFunction: unsupported out-of-table source contribution");
  for (int bin = first; bin <= last; ++bin)
    output[bin] += factor * _nearestBinsWeights[abs(bin - center)] * _harmonicWeights[harmonic];
}

void PitchSalienceFunction::compute() {
  const auto& frequencies = _frequencies.get();
  const auto& magnitudes = _magnitudes.get();
  validateSaliencePeaks(frequencies, magnitudes);
  vector<Real> result(_numberBins, 0.f);
  if (!frequencies.empty()) {
    const Real minimum = magnitudes[argmax(magnitudes)] * _magnitudeThresholdLinear;
    for (std::size_t i = 0; i < frequencies.size(); ++i)
      if (!(magnitudes[i] <= minimum)) accumulatePeak(frequencies[i], magnitudes[i], result);
  }
  _salienceFunction.get() = std::move(result);
}

int PitchSalienceFunction::frequencyToCentBin(Real frequency) {
  // +0.5 term is used instead of +1 (as in [1]) to center 0th bin to 55Hz
  // formula: floor(1200 * log2(frequency / _referenceFrequency) / _binResolution + 0.5)
  //    --> 1200 * (log2(frequency) - log2(_referenceFrequency)) / _binResolution + 0.5
  //    --> 1200 * log2(frequency) / _binResolution + (0.5 - 1200 * log2(_referenceFrequency) / _binResolution)
  return frequencyCentBin(frequency, _binsInOctave, _referenceTerm,
                        "PitchSalienceFunction: unrepresentable cent index");
}

