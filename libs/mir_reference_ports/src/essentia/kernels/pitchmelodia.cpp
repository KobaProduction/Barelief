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

#include "pitchmelodia.h"

using namespace std;

namespace mir_essentia_native {
namespace standard {


const char* PitchMelodia::name = "PitchMelodia";
const char* PitchMelodia::category = "Pitch";
const char* PitchMelodia::description = DOC("This algorithm estimates the fundamental frequency corresponding to the melody of a monophonic music signal based on the MELODIA algorithm. While the algorithm is originally designed to extract the predominant melody from polyphonic music [1], this implementation is adapted for monophonic signals. The approach is based on the creation and characterization of pitch contours, time continuous sequences of pitch candidates grouped using auditory streaming cues. To this end, PitchSalienceFunction, PitchSalienceFunctionPeaks, PitchContours, and PitchContoursMonoMelody algorithms are employed. It is strongly advised to use the default parameter values which are optimized according to [1] (where further details are provided) except for minFrequency and maxFrequency, which will depend on your application.\n"
"\n"
"The output is a vector of estimated melody pitch values and a vector of confidence values.\n"
"\n"
"It is recommended to apply EqualLoudness on the input signal (see [1]) as a pre-processing stage before running this algorithm.\n"
"\n"
"References:\n"
"  [1] J. Salamon and E. GГіmez, \"Melody extraction from polyphonic music\n"
"  signals using pitch contour characteristics,\" IEEE Transactions on Audio,\n"
"  Speech, and Language Processing, vol. 20, no. 6, pp. 1759вЂ“1770, 2012.\n\n"
"  [2] http://mtg.upf.edu/technologies/melodia\n\n"
"  [3] http://www.justinsalamon.com/melody-extraction\n"
);

void PitchMelodia::configure() {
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

void PitchMelodia::compute() {
  const auto& signal = _signal.get();
  auto& pitch = _pitch.get();
  auto& confidence = _pitchConfidence.get();
  if (signal.empty()) {
    pitch.clear();
    confidence.clear();
    return;
  }
  MelodiaFrontend::Contours contours;
  _frontend.compute(signal, contours);
  contours.bindTo(*_pitchContoursMelody);
  _pitchContoursMelody->output("pitch").set(pitch);
  _pitchContoursMelody->output("pitchConfidence").set(confidence);
  _pitchContoursMelody->compute();
}

} // namespace standard
} // namespace mir_essentia_native
