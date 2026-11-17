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

#include "pitchcontoursmonomelody.h"
#include "essentiamath.h"

using namespace std;
using namespace mir_essentia_native;
using namespace standard;

const char* PitchContoursMonoMelody::name = "PitchContoursMonoMelody";
const char* PitchContoursMonoMelody::category = "Pitch";
const char* PitchContoursMonoMelody::description = DOC("This algorithm converts a set of pitch contours into a sequence of f0 values in Hz by taking the value of the most salient contour in each frame.\n"
"In contrast to pitchContoursMelody, it assumes a single source. \n"
"This algorithm is intended to receive its \"contoursBins\", \"contoursSaliences\", and \"contoursStartTimes\" inputs from the PitchContours algorithm. The \"duration\" input corresponds to the time duration of the input signal. The output is a vector of estimated pitch values and a vector of confidence values.\n"
"\n"
"Note that \"pitchConfidence\" can be negative in the case of \"guessUnvoiced\"=True: the absolute values represent the confidence, negative values correspond to segments for which non-salient contours where selected, zero values correspond to non-voiced segments.\n"
"\n"
"When input vectors differ in size, or \"numberFrames\" is negative, an exception is thrown. Input vectors must not contain negative start indices nor negative bin and salience values otherwise an exception is thrown.\n"
"\n"
"Recommended processing chain: (see [1]): EqualLoudness -> frame slicing with sample rate = 44100, frame size = 2048, hop size = 128 -> Windowing with Hann, x4 zero padding -> Spectrum -> SpectralPeaks -> PitchSalienceFunction -> PitchSalienceFunctionPeaks -> PitchContours.\n"
"\n"
"References:\n"
"  [1] J. Salamon and E. GР“С–mez, \"Melody extraction from polyphonic music\n"
"  signals using pitch contour characteristics,\" IEEE Transactions on Audio,\n"
"  Speech, and Language Processing, vol. 20, no. 6, pp. 1759РІР‚вЂњ1770, 2012.\n");

void PitchContoursMonoMelody::configure() {
  // configurable parameters
  _sampleRate = parameter("sampleRate").toReal();
  _hopSize = parameter("hopSize").toInt();
  _referenceFrequency = parameter("referenceFrequency").toReal();
  _binResolution = parameter("binResolution").toReal();
  _filterIterations = parameter("filterIterations").toInt();
  _guessUnvoiced = parameter("guessUnvoiced").toBool();

  const auto range = contourBinRange(parameter("minFrequency").toReal(), parameter("maxFrequency").toReal(),
      _referenceFrequency, _binResolution);
  _minBin = range.minimum;
  _maxBin = range.maximum;
  _frameDuration = _hopSize / _sampleRate;
  _outlierMaxDistance = (1200.0+50)/_binResolution; // a bit more than 1 octave
  _duplicateMaxDistance = _outlierMaxDistance;
  _duplicateMinDistance = (1200.0-50)/_binResolution;

  const int averagerSize = melodyAveragerSize(_frameDuration);
  _averagerShift = averagerSize / 2;
  // Mono uses the default MovingAverage size, independently of its edge padding.
  configureMelodyAverage(_movingAverage, 6);
  // conversion to hertz
  _centToHertzBase = pow(2, _binResolution / 1200.0);
}


void PitchContoursMonoMelody::compute() {
  const ContourInput input{_contoursBins.get(), _contoursSaliences.get(), _contoursStartTimes.get(), _duration.get()};
  auto& pitch = _pitch.get();
  const auto frames = validateContourInput(input, _frameDuration, pitch.max_size());
  auto& confidence = _pitchConfidence.get();
  if (frames == 0) requireNonEmptyMeanRows(input);
  if (frames == 0 || input.bins.empty()) {
    pitch.assign(frames, 0);
    confidence.assign(frames, 0);
    return;
  }
  const auto tracks = describeContours(input, _frameDuration);
  const auto initial = ContourSelection{allContourIndices(tracks.size()), {}};
  const MonoMelodySettings settings{_filterIterations, _averagerShift, _duplicateMinDistance,
      _duplicateMaxDistance, _outlierMaxDistance, _guessUnvoiced};
  const auto selected = filterMonoMelody(input.bins, tracks, initial, _movingAverage, frames, settings);
  pitch.resize(frames);
  confidence.resize(frames);
  storeMonoMelody(input.bins, tracks, selected, _referenceFrequency, _centToHertzBase, _guessUnvoiced, pitch, confidence);
}
