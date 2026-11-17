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

#include "multipitchmelodia.h"

using namespace std;

namespace mir_essentia_native {
namespace standard {


const char* MultiPitchMelodia::name = "MultiPitchMelodia";
const char* MultiPitchMelodia::category = "Pitch";
const char* MultiPitchMelodia::description = DOC("This algorithm estimates multiple fundamental frequency contours from an audio signal. It is a multi pitch version of the MELODIA algorithm described in [1]. While the algorithm is originally designed to extract melody in polyphonic music, this implementation is adapted for multiple sources. The approach is based on the creation and characterization of pitch contours, time continuous sequences of pitch candidates grouped using auditory streaming cues. To this end, PitchSalienceFunction, PitchSalienceFunctionPeaks, PitchContours, and PitchContoursMultiMelody algorithms are employed. It is strongly advised to use the default parameter values which are optimized according to [1] (where further details are provided) except for minFrequency, maxFrequency, and voicingTolerance, which will depend on your application.\n"
"\n"
"The output is a vector of vectors of estimated pitch values for each frame.\n"
"\n"
"References:\n"
"  [1] J. Salamon and E. GГіmez, \"Melody extraction from polyphonic music\n"
"  signals using pitch contour characteristics,\" IEEE Transactions on Audio,\n"
"  Speech, and Language Processing, vol. 20, no. 6, pp. 1759вЂ“1770, 2012.\n\n"
"  [2] http://mtg.upf.edu/technologies/melodia\n\n"
"  [3] http://www.justinsalamon.com/melody-extraction\n"
);

void MultiPitchMelodia::configure() {
  const auto settings = MelodiaFrontend::readSettings(*this);
  _frontend.configure(settings);
  // Melody detection
  _pitchContoursMelody->configure("referenceFrequency", settings.referenceFrequency,
                                          "binResolution", settings.binResolution,
                                          "sampleRate", settings.sampleRate,
                                          "hopSize", settings.hopSize,
                                          INHERIT("filterIterations"),
                                          INHERIT("guessUnvoiced"),
                                          INHERIT("minFrequency"),
                                          INHERIT("maxFrequency"));
}

void MultiPitchMelodia::compute() {
  const auto& signal = _signal.get();
  auto& pitch = _pitch.get();
  if (signal.empty()) {
    pitch.clear();
    return;
  }
  MelodiaFrontend::Contours contours;
  _frontend.compute(signal, contours);
  contours.bindTo(*_pitchContoursMelody);
  _pitchContoursMelody->output("pitch").set(pitch);
  _pitchContoursMelody->compute();
}

} // namespace standard
} // namespace mir_essentia_native
