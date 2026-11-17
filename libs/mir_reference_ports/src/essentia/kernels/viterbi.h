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


class Viterbi : public Algorithm {

 protected:
  Input<std::vector<std::vector<Real> > > _observationProbabilities;
  Input<std::vector<Real> > _initialization;
  Input<std::vector<int> > _fromIndex;
  Input<std::vector<int> > _toIndex;
  Input<std::vector<Real> > _transitionProbabilities;
  Output<std::vector<int> > _path;

  std::vector<int> _tempPath; 

 public:
  Viterbi() {
    declareInput(_observationProbabilities, "observationProbabilities", "the observation probabilities");
    declareInput(_initialization, "initialization", "the initialization");
    declareInput(_fromIndex, "fromIndex", "the transition matrix from index");
    declareInput(_toIndex, "toIndex", "the transition matrix to index");
    declareInput(_transitionProbabilities, "transitionProbabilities", "the transition probabilities matrix");
    declareOutput(_path, "path", "the decoded path");
  }

  ~Viterbi() {
  }

  void declareParameters() {}

  void compute();

  static const char* name;
  static const char* category;
  static const char* description;

};


}}
