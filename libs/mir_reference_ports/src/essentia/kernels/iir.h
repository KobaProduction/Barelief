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
#include <dsp_kernels/recursive_filter.h>

namespace mir_essentia_native { namespace standard {


class IIR : public Algorithm {

 private:
  Input<std::vector<Real> > _x;
  Output<std::vector<Real> > _y;

  dsp_kernels::PreparedRecursiveFilter _filter;

 public:
  IIR() {
    declareInput(_x, "signal", "the input signal");
    declareOutput(_y, "signal", "the filtered signal");
  }

  void declareParameters() {
    std::vector<Real> defaultParam(1, 1.0);
    declareParameter("numerator", "the list of coefficients of the numerator. Often referred to as the B coefficient vector.", "", defaultParam);
    declareParameter("denominator", "the list of coefficients of the denominator. Often referred to as the A coefficient vector.", "", defaultParam);
  }


  void configure();
  void compute();

  void reset();

  static const char* name;
  static const char* category;
  static const char* description;

};


}}
