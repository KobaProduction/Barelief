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

#include "oddtoevenharmonicenergyratio.h"
#include <limits>

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* OddToEvenHarmonicEnergyRatio::name = "OddToEvenHarmonicEnergyRatio";
const char* OddToEvenHarmonicEnergyRatio::category = "Tonal";
const char* OddToEvenHarmonicEnergyRatio::description = DOC("This algorithm computes the ratio between a signal's odd and even harmonic energy given the signal's harmonic peaks. The odd to even harmonic energy ratio is a measure allowing to distinguish odd-harmonic-energy predominant sounds (such as from a clarinet) from equally important even-harmonic-energy sounds (such as from a trumpet). The required harmonic frequencies and magnitudes can be computed by the HarmonicPeaks algorithm.\n"
"In the case when the even energy is zero, which may happen when only even harmonics where found or when only one peak was found, the algorithm outputs the maximum real number possible. Therefore, this algorithm should be used in conjunction with the harmonic peaks algorithm.\n"
"If no peaks are supplied, the algorithm outputs a value of one, assuming either the spectrum was flat or it was silent.\n"
"\n"
"An exception is thrown if the input frequency and magnitude vectors have different size. Finally, an exception is thrown if the frequency and magnitude vectors are not ordered by ascending frequency.\n"
"\n"
"References:\n"
"  [1] K. D. Martin and Y. E. Kim, \"Musical instrument identification:\n"
"  A pattern-recognition approach,\" The Journal of the Acoustical Society of\n"
"  America, vol. 104, no. 3, pp. 1768–1768, 1998.\n\n"
"  [2] K. Ringgenberg et al., \"Musical Instrument Recognition,\"\n"
"  http://cnx.org/content/col10313/1.3/pdf");

namespace {
Real boundedEnergyRatio(Real odd, Real even) {
  constexpr Real maximum = 1000;
  if (even == 0 && odd > 0.01) return maximum;
  if (even == 0 && odd < 0.01) return 1;
  const Real ratio = odd / even;
  return ratio >= maximum ? maximum : ratio;
}

Real ratioFromPeaks(const vector<Real>& frequencies, const vector<Real>& magnitudes) {
  Real even = 0, odd = 0;
  Real previous = frequencies.front();
  for (std::size_t i = 0; i < frequencies.size(); ++i) {
    if (frequencies[i] < previous)
      throw EssentiaException("OddToEvenHarmonicEnergyRatio: harmonic peaks are not ordered by ascending frequency");
    previous = frequencies[i];
    auto& total = i % 2 == 0 ? even : odd;
    total += magnitudes[i] * magnitudes[i];
  }
  return boundedEnergyRatio(odd, even);
}
}

void OddToEvenHarmonicEnergyRatio::compute() {
  const auto& frequencies = _frequencies.get();
  const auto& magnitudes = _magnitudes.get();
  if (magnitudes.size() != frequencies.size())
    throw EssentiaException("OddToEvenHarmonicEnergyRatio: frequency and magnitude vectors have different size");
  _oddtoevenharmonicenergyratio.get() = frequencies.empty() ? 1.f : ratioFromPeaks(frequencies, magnitudes);
}
