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

#include "pitchcontoursmultimelody.h"
#include "essentiamath.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* PitchContoursMultiMelody::name = "PitchContoursMultiMelody";
const char* PitchContoursMultiMelody::category = "Pitch";
const char* PitchContoursMultiMelody::description = DOC("This algorithm post-processes a set of pitch contours into a sequence of mutliple f0 values in Hz.\n"
"This algorithm is intended to receive its \"contoursBins\", \"contoursSaliences\", and \"contoursStartTimes\" inputs from the PitchContours algorithm. The \"duration\" input corresponds to the time duration of the input signal. The output is a vector of vectors of estimated pitch values for each frame.\n"
"\n"
"When input vectors differ in size, or \"numberFrames\" is negative, an exception is thrown. Input vectors must not contain negative start indices nor negative bin and salience values otherwise an exception is thrown.\n"
"\n"
"References:\n"
"  [1] J. Salamon and E. GР вЂњРЎвЂ“mez, \"Melody extraction from polyphonic music\n"
"  signals using pitch contour characteristics,\" IEEE Transactions on Audio,\n"
"  Speech, and Language Processing, vol. 20, no. 6, pp. 1759Р Р†Р вЂљРІР‚Сљ1770, 2012.\n");

void PitchContoursMultiMelody::configure() {
  // configurable parameters
  _sampleRate = parameter("sampleRate").toReal();
  _hopSize = parameter("hopSize").toInt();
  _referenceFrequency = parameter("referenceFrequency").toReal();
  _binResolution = parameter("binResolution").toReal();

  const auto range = contourBinRange(parameter("minFrequency").toReal(), parameter("maxFrequency").toReal(),
      _referenceFrequency, _binResolution);
  _minBin = range.minimum;
  _maxBin = range.maximum;
  _frameDuration = _hopSize / _sampleRate;
  _duplicateMaxDistance = (1200.0+50)/_binResolution;
  _duplicateMinDistance = (1200.0-50)/_binResolution;

  // conversion to hertz
  _centToHertzBase = pow(2, _binResolution / 1200.0);
}


std::size_t PitchContoursMultiMelody::duplicateToRemove(std::span<const MelodyContour> tracks,
    std::size_t first, std::size_t second) const {
  if (tracks[first].binMean < _minBin) return first;
  if (tracks[second].binMean < _minBin) return second;
  if (tracks[first].binMean > _maxBin) return first;
  if (tracks[second].binMean > _maxBin) return second;
  return tracks[first].salienceMean >= tracks[second].salienceMean ? second : first;
}

ContourIndices PitchContoursMultiMelody::selectContours(const ContourRows& bins, std::span<const MelodyContour> tracks) const {
  auto selected = allContourIndices(tracks.size());
  for (int pass = 0; pass < 2; ++pass) {
    const auto duplicates = contourDuplicates(bins, tracks, selected, _duplicateMinDistance, _duplicateMaxDistance);
    for (const auto& [first, second] : duplicates)
      std::erase(selected, duplicateToRemove(tracks, first, second));
  }
  return selected;
}

vector<Real> PitchContoursMultiMelody::pitchesAt(const ContourRows& bins, std::span<const MelodyContour> tracks,
    const ContourIndices& selected, size_t frame) const {
  vector<Real> pitches;
  for (auto index : selected) {
    const auto& track = tracks[index];
    if (!track.contains(frame)) continue;
    const Real bin = bins[index][frame - track.start];
    const Real hertz = _referenceFrequency * pow(_centToHertzBase, bin);
    if (bin > _minBin && bin < _maxBin) pitches.push_back(hertz);
  }
  if (pitches.empty()) pitches.push_back(0);
  return pitches;
}

namespace {
void writeUnvoicedPitches(ContourRows& pitch, std::size_t frames) {
  pitch.resize(frames);
  for (auto& row : pitch) row.push_back(0.0);
}
}

void PitchContoursMultiMelody::compute() {
  const ContourInput input{_contoursBins.get(), _contoursSaliences.get(), _contoursStartTimes.get(), _duration.get()};
  auto& pitch = _pitch.get();
  const auto frames = validateContourInput(input, _frameDuration, pitch.max_size());
  if (frames == 0) requireNonEmptyMeanRows(input);
  if (frames == 0 || input.bins.empty()) {
    writeUnvoicedPitches(pitch, frames);
    return;
  }
  const auto tracks = describeContours(input, _frameDuration);
  const auto selected = selectContours(input.bins, tracks);
  pitch.resize(frames);
  for (size_t frame = 0; frame < frames; ++frame) pitch[frame] = pitchesAt(input.bins, tracks, selected, frame);
}
