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

#include "highresolutionfeatures.h"
#include "essentiamath.h"
#include "peak.h"

using namespace std;
using namespace mir_essentia_native::util; // peak class

namespace mir_essentia_native {
namespace standard {

const char* HighResolutionFeatures::name = "HighResolutionFeatures";
const char* HighResolutionFeatures::category = "Tonal";
const char* HighResolutionFeatures::description = DOC("This algorithm computes high-resolution chroma features from an HPCP vector. The vector's size must be a multiple of 12 and it is recommended that it be larger than 120. In otherwords, the HPCP's resolution should be 10 Cents or more.\n"
"The high-resolution features being computed are:\n"
"\n"
"  - Equal-temperament deviation: a measure of the deviation of HPCP local maxima with respect to equal-tempered bins. This is done by:\n"
"    a) Computing local maxima of HPCP vector\n"
"    b) Computing the deviations from equal-tempered (abs) bins and their average\n"
"\n"
"  - Non-tempered energy ratio: the ratio betwen the energy on non-tempered bins and the total energy, computed from the HPCP average\n"
"\n"
"  - Non-tempered peak energy ratio: the ratio betwen the energy on non tempered peaks and the total energy, computed from the HPCP average\n"
"\n"
"HighFrequencyFeatures is intended to be used in conjunction with HPCP algorithm. Any input vector which size is not a positive multiple of 12, will raise an exception.\n"
"\n"
"References:\n"
"  [1] E. GГіmez and P. Herrera, \"Comparative Analysis of Music Recordings\n"
"  from Western and Non-Western traditions by Automatic Tonal Feature\n"
"  Extraction,\" Empirical Musicology Review, vol. 3, pp. 140вЂ“156, 2008.\n\n"
"  [2] https://en.wikipedia.org/wiki/Equal_temperament");


vector<Real> wrapHpcp(const vector<Real>& hpcp) {
  // wrap the hpcp around the first and last bin
  int size = int(hpcp.size());
  vector<Real> hpcpw(size + 2);
  hpcpw[0] = hpcp[size-1];
  for (int i=0; i<size; ++i) {
    hpcpw[i+1] = hpcp[i];
  }
  hpcpw[size+1] = hpcp[0];

  return hpcpw;
}

vector<Peak> detectPeaks(const vector<Real>& hpcp, int maxPeaks) {
  const auto wrapped = wrapHpcp(hpcp);
  vector<Peak> peaks;
  for (std::size_t i = 1; i <= hpcp.size(); ++i)
    if (wrapped[i - 1] <= wrapped[i] && wrapped[i] >= wrapped[i + 1])
      peaks.emplace_back(Real(i - 1), wrapped[i]);
  sort(peaks.begin(), peaks.end(), greater<Peak>());
  if (int(peaks.size()) > maxPeaks) peaks.resize(maxPeaks);
  return peaks;
}

void peakDeviations(vector<Peak>& peaks, int binsPerSemitone) {
  const int peaksSize = int(peaks.size());
  for (int i=0; i<peaksSize; ++i) {
    // this could be changed by:
    Real f = peaks[i].position/ binsPerSemitone;
    Real dev = f - int(f);
    if (dev > 0.5) dev -= 1.0;
    peaks[i].position = dev;
  }

}
Real weightedDeviation(const vector<Peak>& peaks) {
  const int peaksSize = int(peaks.size());
  Real eqTempDeviation = 0.0;
  Real totalWeights = 0.0;
  for (int i=0; i<peaksSize; ++i) {
    eqTempDeviation += abs(peaks[i].position * peaks[i].magnitude);
    totalWeights += peaks[i].magnitude;
  }

  if (totalWeights != 0.0) eqTempDeviation /= totalWeights;

  return eqTempDeviation;
}
Real nonTemperedEnergy(const vector<Real>& hpcp, int binsPerSemitone) {
  Real temperedEnergy = 0.0;
  Real totalEnergy = 0.0;
  for (int i=0; i<int(hpcp.size()); ++i) {
    totalEnergy += hpcp[i] * hpcp[i];
    if (i % binsPerSemitone == 0) {
      temperedEnergy += hpcp[i] * hpcp[i];
    }
  }

  if (totalEnergy > 0.0) {
    return 1.0 - temperedEnergy / totalEnergy;
  }
  else {
    return 0.0;
  }

}
Real nonTemperedPeakEnergy(const vector<Peak>& peaks) {
  const int peaksSize = int(peaks.size());
  Real temperedPeaksEnergy = 0.0;
  Real totalPeaksEnergy = 0.0;
  for (int i=0; i<peaksSize; ++i) {
    totalPeaksEnergy += peaks[i].magnitude * peaks[i].magnitude;
    if (peaks[i].position == 0.0) {
      temperedPeaksEnergy += peaks[i].magnitude * peaks[i].magnitude;
    }
  }

  if (totalPeaksEnergy > 0.0) {
    return 1.0 - temperedPeaksEnergy / totalPeaksEnergy;
  }
  else {
    return 0.0;
  }}
void HighResolutionFeatures::compute() {
  const vector<Real>& hpcp = _hpcp.get();
  if (hpcp.size() > std::size_t(std::numeric_limits<int>::max() - 2))
    throw EssentiaException("HighResolutionFeatures: HPCP index range exceeded");
  const int size = int(hpcp.size());
  const int binsPerSemitone = size / 12;
  if (size % 12 != 0 || size == 0)
    throw EssentiaException("HighResolutionFeatures: Cannot compute high-resolution features of an hpcp vector which size is not a non-zero multiple of 12");
  vector<Peak> peaks = detectPeaks(hpcp, parameter("maxPeaks").toInt());
  peakDeviations(peaks, binsPerSemitone);
  _equalTemperedDeviation.get() = weightedDeviation(peaks);
  _nt2tEnergyRatio.get() = nonTemperedEnergy(hpcp, binsPerSemitone);
  _nt2tPeaksEnergyRatio.get() = nonTemperedPeakEnergy(peaks);
}

} // namespace standard
} // namespace mir_essentia_native



#include "algorithmfactory.h"

