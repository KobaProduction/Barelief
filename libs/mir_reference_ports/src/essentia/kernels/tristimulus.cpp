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

#include "tristimulus.h"
#include "essentiamath.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* Tristimulus::name = "Tristimulus";
const char* Tristimulus::category = "Tonal";
const char* Tristimulus::description = DOC("This algorithm calculates the tristimulus of a signal given its harmonic peaks. The tristimulus has been introduced as a timbre equivalent to the color attributes in the vision. Tristimulus measures the mixture of harmonics in a given sound, grouped into three sections. The first tristimulus measures the relative weight of the first harmonic; the second tristimulus measures the relative weight of the second, third, and fourth harmonics taken together; and the third tristimulus measures the relative weight of all the remaining harmonics.\n\n"

"Tristimulus is intended to be fed by the output of the HarmonicPeaks algorithm. The algorithm throws an exception when the input frequencies are not in ascending order and/or if the input vectors are of different sizes.\n\n"

"References:\n"
"  [1] Tristimulus (audio) - Wikipedia, the free encyclopedia\n"
"  http://en.wikipedia.org/wiki/Tristimulus_%28audio%29\n\n"
"  [2] G. Peeters, \"A large set of audio features for sound description\n" 
"  (similarity and classification) in the CUIDADO project,\" CUIDADO I.S.T.\n" 
"  Project Report, 2004");

namespace {
Real higherHarmonicSum(const vector<Real>& magnitudes) {
  Real tail = 0;
  for (std::size_t i = 4; i < magnitudes.size(); ++i) tail += magnitudes[i];
  return tail;
}

vector<Real> tristimulusValues(const vector<Real>& magnitudes) {
  Real sum = 0;
  for (const auto value : magnitudes) sum += value;
  vector<Real> result(3, 0.f);
  if (sum == 0) return result;
  result[0] = magnitudes[0] / sum;
  if (magnitudes.size() < 4) return result;
  result[1] = (magnitudes[1] + magnitudes[2] + magnitudes[3]) / sum;
  if (magnitudes.size() < 5) return result;
  result[2] = higherHarmonicSum(magnitudes) / sum;
  return result;
}
}

void Tristimulus::compute() {
  const auto& frequencies = _frequencies.get();
  const auto& magnitudes = _magnitudes.get();
  if (magnitudes.size() != frequencies.size())
    throw EssentiaException("Tristimulus: frequency and magnitude vectors are of different size");
  for (std::size_t i = 1; i < frequencies.size(); ++i)
    if (frequencies[i] <= frequencies[i - 1])
      throw EssentiaException("Tristimulus: harmonic peaks are not ordered by frequency");
  _tristimulus.get() = tristimulusValues(magnitudes);
}
