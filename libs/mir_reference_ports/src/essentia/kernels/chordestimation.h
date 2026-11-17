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
namespace mir_essentia_native::standard {
// Shared source-identical Key stage; caller algorithms retain separate instances.
struct ChordEstimate {
  std::string key;
  std::string scale;
  Real strength;
  Real relativeStrength;
};
inline void estimateChord(Algorithm& algorithm, const std::vector<Real>& pcp, ChordEstimate& value) {
  algorithm.input("pcp").set(pcp);
  algorithm.output("key").set(value.key);
  algorithm.output("scale").set(value.scale);
  algorithm.output("strength").set(value.strength);
  algorithm.output("firstToSecondRelativeStrength").set(value.relativeStrength);
  algorithm.compute();
}
inline void appendChord(const ChordEstimate& value, std::vector<std::string>& chords, std::vector<Real>& strength) {
  if (value.scale == "minor") chords.push_back(value.key + 'm');
  else chords.push_back(value.key);
  strength.push_back(value.strength);
}
}
