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

#include "chordsdetectionbeats.h"
#include "chordestimation.h"
#include "essentiamath.h"
#include <cstdint>

using namespace std;

namespace mir_essentia_native {
namespace standard {

const char* ChordsDetectionBeats::name = "ChordsDetectionBeats";
const char* ChordsDetectionBeats::category = "Tonal";
const char* ChordsDetectionBeats::description = DOC(
"This algorithm estimates chords using pitch profile classes on segments between beats. "
"It is similar to ChordsDetection algorithm, but the chords are estimated on audio segments between each pair "
"of consecutive beats. For each segment the estimation is done based on a chroma (HPCP) vector characterizing it, which can be computed by two methods:\n"
"  - 'interbeat_median', each resulting chroma vector component is a median of all the component values in the segment\n"
"  - 'starting_beat', chroma vector is sampled from the start of the segment (that is, its starting beat position) using its first frame. It makes sense if chroma is preliminary smoothed.\n"
"\n"
"Quality: experimental (algorithm needs evaluation)\n"
"\n"
"References:\n"
"  [1] E. GГіmez, \"Tonal Description of Polyphonic Audio for Music Content\n"
"  Processing,\" INFORMS Journal on Computing, vol. 18, no. 3, pp. 294вЂ“304,\n"
"  2006.\n\n"
"  [2] D. Temperley, \"What's key for key? The Krumhansl-Schmuckler\n"
"  key-finding algorithm reconsidered\", Music Perception vol. 17, no. 1,\n"
"  pp. 65-100, 1999.");

void ChordsDetectionBeats::configure() {
  _sampleRate = parameter("sampleRate").toReal();
  _hopSize = parameter("hopSize").toInt();
  if (_hopSize <= 0 || !std::isfinite(_sampleRate))
    throw EssentiaException("ChordsDetectionBeats: invalid beat clock");
  _chromaPick = parameter("chromaPick").toLower();
  if (!(_chromaPick == "interbeat_median" || _chromaPick == "starting_beat"))
    throw EssentiaException("Bad chromaPick type.");
}

namespace {
int checkedBeatIndex(Real scaled) {
  return checkedIntIndex(scaled, "ChordsDetectionBeats: beat is outside the frame-index range");
}

std::int64_t beatFrameEnd(int start, int length) {
  return std::int64_t(start) + std::max<std::int64_t>(1, std::int64_t(length) - 1);
}

vector<Real> medianBeatChroma(const vector<vector<Real>>& hpcp, int begin, int end) {
  const auto width = hpcp.front().size();
  for (int i = begin; i < end; ++i)
    if (hpcp[i].size() < width) throw EssentiaException("ChordsDetectionBeats: short interbeat PCP row");
  auto chroma = medianFrames(hpcp, begin, end);
  normalize(chroma);
  return chroma;
}
}

bool ChordsDetectionBeats::estimateBeat(const vector<vector<Real>>& hpcp,
                                        const vector<Real>& ticks, int i, ChordEstimate& value) {
  const Real diffTicks = ticks[i+1] - ticks[i];
  const int length = checkedBeatIndex((diffTicks * _sampleRate) / _hopSize);
  const int start = checkedBeatIndex((ticks[i] * _sampleRate) / _hopSize);
  const auto end = beatFrameEnd(start, length);
  if (end >= static_cast<std::int64_t>(hpcp.size())) return false;
  if (start < 0) throw EssentiaException("ChordsDetectionBeats: negative beat frame");
  auto chroma = _chromaPick == "interbeat_median" ? medianBeatChroma(hpcp, start, static_cast<int>(end))
                                                  : hpcp[start];
  estimateChord(*_chordsAlgo, chroma, value);
  return true;
}

namespace {
void validateBeatDimensions(std::size_t tickCount, std::size_t frameCount) {
  if (tickCount < 2) throw EssentiaException("Ticks vector should contain at least 2 elements.");
  if (tickCount > std::size_t(std::numeric_limits<int>::max()) ||
      frameCount > std::size_t(std::numeric_limits<int>::max()))
    throw EssentiaException("ChordsDetectionBeats: too many ticks or PCP frames");
}
}

void ChordsDetectionBeats::compute() {
  const auto& hpcp = _pcp.get();
  const auto& ticks = _ticks.get();
  validateBeatDimensions(ticks.size(), hpcp.size());
  vector<string> chords;
  vector<Real> strength;
  ChordEstimate value;
  for (int i = 0; i < int(ticks.size()) - 1; ++i) {
    if (!estimateBeat(hpcp, ticks, i, value)) break;
    appendChord(value, chords, strength);
  }
  _chords.get().insert(_chords.get().end(), chords.begin(), chords.end());
  _strength.get().insert(_strength.get().end(), strength.begin(), strength.end());
}

} // namespace standard
} // namespace mir_essentia_native
