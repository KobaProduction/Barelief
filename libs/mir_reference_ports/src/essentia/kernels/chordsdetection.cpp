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

#include "chordsdetection.h"
#include "chordestimation.h"
#include "essentiamath.h"
#include <cstdint>

using namespace std;

namespace mir_essentia_native {
namespace standard {

const char* ChordsDetection::name = "ChordsDetection";
const char* ChordsDetection::category = "Tonal";
const char* ChordsDetection::description = DOC("This algorithm estimates chords given an input sequence of harmonic pitch class profiles (HPCPs). It finds the best matching major or minor triad and outputs the result as a string (e.g. A#, Bm, G#m, C). The following note names are used in the output:\n"
"\"A\", \"Bb\", \"B\", \"C\", \"C#\", \"D\", \"Eb\", \"E\", \"F\", \"F#\", \"G\", \"Ab\"."
"\n"
"Note:\n"
"  - The algorithm assumes that the sequence of the input HPCP frames has been computed with framesize = 2*hopsize\n"
"  - The algorithm estimates a sequence of chord values corresponding to the input HPCP frames (one chord value for each frame, estimated using a temporal window of HPCPs centered at that frame).\n"
"\n"
"Quality: experimental (prone to errors, algorithm needs improvement)\n"
"\n"
"References:\n"
"  [1] E. GГіmez, \"Tonal Description of Polyphonic Audio for Music Content\n"
"  Processing,\" INFORMS Journal on Computing, vol. 18, no. 3, pp. 294вЂ“304,\n"
"  2006.\n\n"
"  [2] D. Temperley, \"What's key for key? The Krumhansl-Schmuckler\n"
"  key-finding algorithm reconsidered\", Music Perception vol. 17, no. 1,\n"
"  pp. 65-100, 1999.");

void ChordsDetection::configure() {
  const Real window = parameter("windowSize").toReal();
  const Real rate = parameter("sampleRate").toReal();
  const int hop = parameter("hopSize").toInt();
  if (hop <= 0) throw EssentiaException("ChordsDetection: invalid chord clock");
  const double frames = std::trunc(double((window * rate) / hop));
  if (!std::isfinite(frames) || frames > std::numeric_limits<int>::max() || frames == 1)
    throw EssentiaException("ChordsDetection: window cannot represent the source chord frame count");
  // Source assumes that frameSize is twice the hop size.
  _numFramesWindow = static_cast<int>(frames) - 1;
}

namespace {
void validateChordRows(const vector<vector<Real>>& hpcp, int halfWindow) {
  if (hpcp.empty() || halfWindow <= 0) return;
  const auto width = hpcp.front().size();
  for (const auto& row : hpcp)
    if (row.size() > width) throw EssentiaException("ChordsDetection: PCP row exceeds the first frame width");
}

vector<Real> averageChordFrame(const vector<vector<Real>>& hpcp, int index, int halfWindow) {
  const int first = std::max(0, index - halfWindow);
  const int end = static_cast<int>(std::min<std::int64_t>(std::int64_t(index) + halfWindow, hpcp.size()));
  auto average = meanFrames(hpcp, first, end);
  normalize(average);
  return average;
}
}

void ChordsDetection::compute() {
  const auto& hpcp = _pcp.get();
  if (hpcp.size() > std::size_t(std::numeric_limits<int>::max()))
    throw EssentiaException("ChordsDetection: too many PCP frames");
  const int halfWindow = _numFramesWindow / 2;
  validateChordRows(hpcp, halfWindow);
  auto& chords = _chords.get();
  auto& strength = _strength.get();
  ChordEstimate value;
  for (int i = 0; i < int(hpcp.size()); ++i) {
    estimateChord(*_chordsAlgo, averageChordFrame(hpcp, i, halfWindow), value);
    appendChord(value, chords, strength);
  }
}

} // namespace standard
} // namespace mir_essentia_native


