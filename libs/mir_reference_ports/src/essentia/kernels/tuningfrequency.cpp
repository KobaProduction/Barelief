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

#include "tuningfrequency.h"
#include "essentiamath.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* TuningFrequency::name = "TuningFrequency";
const char* TuningFrequency::category = "Tonal";
const char* TuningFrequency::description = DOC("This algorithm estimates the tuning frequency give a sequence/set of spectral peaks. The result is the tuning frequency in Hz, and its distance from 440Hz in cents. This version is slightly adapted from the original algorithm [1], but gives the same results.\n"
"\n"
"Input vectors should have the same size, otherwise an exception is thrown. This algorithm should be given the outputs of the spectral peaks algorithm.\n"
"\n"
"Application: Western vs non-western music classification, key estimation, HPCP computation, tonal similarity."
"\n"
"References:\n"
"  [1] E. Gómez, \"Key estimation from polyphonic audio,\" in Music Information\n"
"  Retrieval Evaluation Exchange (MIREX’05), 2005.");

const Real TuningFrequency::wrappingBoundary = -35;

void TuningFrequency::configure() {
  _resolution = parameter("resolution").toReal();
  reset();
}

void TuningFrequency::reset() {
  const int size = checkedIntIndex(100.0 / _resolution, "TuningFrequency: invalid histogram geometry");
  _histogram = vector<Real>(size, 0.0);
  _globalHistogram = vector<Real>(size, 0.0);
}

Real TuningFrequency::currentTuningCents() const {
  int globalIndex = argmax(_globalHistogram);

  // if we have an empty histogram (ie: no estimates atm), start with a default
  // value of everything is tuned correctly
  if (_globalHistogram[globalIndex] == (Real)0.0) {
    return 0.0;
  }

  Real tuningCents = _resolution*globalIndex - 50.0;

  // post-processing to avoid getting confused between tc=-50 and tc=50
  // (which are fundamentally the same) by resetting the origin for the ref frequency.
  if (tuningCents < wrappingBoundary) {
    tuningCents += 100;
  }

  return tuningCents;
}

void TuningFrequency::updateOutputs() {
  Real& tuningCents = _tuningCents.get();
  Real& tuningFrequency = _tuningFrequency.get();

  tuningCents = currentTuningCents();
  tuningFrequency = tuningFrequencyFromCents(tuningCents);
}


Real TuningFrequency::tuningFrequencyFromCents(Real cents) const {
  return 440.0*pow((Real)2.0, (Real)(cents/1200.0));
}


namespace {
int histogramIndex(double position, int bins) {
  int index = checkedIntIndex(position, "TuningFrequency: unrepresentable histogram index");
  if (index == bins) index = 0;
  if (index < 0 || index >= bins) throw EssentiaException("TuningFrequency: index exceeds the histogram");
  return index;
}

Real tuningDeviation(Real frequency) {
  const Real octave = log2(frequency / 440.0);
  const Real note = octave * 12.f;
  return 100.0 * (note - floor(note + 0.5));
}
}

void TuningFrequency::accumulateHistogram(const vector<Real>& frequencies, const vector<Real>& magnitudes) {
  const int bins = static_cast<int>(_histogram.size());
  vector<Real> frame(bins, 0.f);
  for (std::size_t i = 0; i < magnitudes.size(); ++i) {
    if (frequencies[i] <= 0) continue;
    const Real deviation = tuningDeviation(frequencies[i]);
    const int index = histogramIndex((50. + deviation) / _resolution + 0.5, bins);
    frame[index] += magnitudes[i];
  }
  const int maximum = argmax(frame);
  const Real tuning = _resolution * maximum - 50.0;
  const int index = histogramIndex((50.0 + tuning) / _resolution + 0.5, bins);
  const Real frameEnergy = energy(magnitudes);
  _histogram = std::move(frame);
  _globalHistogram[index] += frameEnergy;
}

void TuningFrequency::compute() {
  const auto& frequencies = _frequencies.get();
  const auto& magnitudes = _magnitudes.get();
  if (magnitudes.size() != frequencies.size())
    throw EssentiaException("TuningFrequency: Frequency and magnitude vector have different size");
  if (!magnitudes.empty()) accumulateHistogram(frequencies, magnitudes);
  updateOutputs();
}
