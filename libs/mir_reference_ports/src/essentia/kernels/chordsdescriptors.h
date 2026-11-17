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

#pragma once
#include "algorithmfactory.h"

namespace mir_essentia_native { namespace standard {


class ChordsDescriptors : public Algorithm {

 protected:
  Input<std::vector<std::string> > _chords;
  Input<std::string> _key;
  Input<std::string> _scale;

  Output<std::vector<Real> > _chordsHistogram;
  Output<Real> _chordsNumberRate;
  Output<Real> _chordsChangesRate;
  Output<std::string> _chordsKey;
  Output<std::string> _chordsScale;

  static const char* circleOfFifth[];
  static const char* circleOfFifthAlternativeNames[];
  int chordIndex(const std::string& chord);
  std::map<int, Real> chordsHistogram(const std::vector<std::string>& chords);
  std::map<int, Real> chordsHistogramNorm(std::map<int, Real>& histogram,
                                                  const std::string& key);

  std::string inputKey();
  void storeHistogram(std::map<int, Real>& histogram);
  void storeNumberRate(const std::vector<Real>& histogram, size_t count);
  void storeChangesRate(const std::vector<std::string>& chords);
  void nameScale(std::string& key, std::string& scale);
  void storeFrequentChord(std::map<int, Real>& histogram);
 public:

  ChordsDescriptors() {
    declareInput(_chords, "chords", "the chord progression");
    declareInput(_key, "key", "the key of the whole song, from A to G");
    declareInput(_scale, "scale", "the scale of the whole song (major or minor)");

    declareOutput(_chordsHistogram, "chordsHistogram", "the normalized histogram of chords");
    declareOutput(_chordsNumberRate, "chordsNumberRate", "the ratio of different chords from the total number of chords in the progression");
    declareOutput(_chordsChangesRate, "chordsChangesRate", "the rate at which chords change in the progression");
    declareOutput(_chordsKey, "chordsKey", "the most frequent chord of the progression");
    declareOutput(_chordsScale, "chordsScale", "the scale of the most frequent chord of the progression (either 'major' or 'minor')");
  }

  void declareParameters() {}
  void configure() {}

  void compute();

  static const char* name;
  static const char* category;
  static const char* description;

};


}}
