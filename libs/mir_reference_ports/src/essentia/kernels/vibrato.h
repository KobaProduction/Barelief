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
#include "spectral_peak_frontend.h"

namespace mir_essentia_native { namespace standard {


class Vibrato : public Algorithm {

 private:
  Input<std::vector<Real> > _pitch;
  Output<std::vector<Real> > _vibratoFrequency;
  Output<std::vector<Real> > _vibratoExtend;
    
  SpectralPeakFrontend _frontend;
  void processContour(const std::vector<Real>& pitch, Real start, Real end,
      std::vector<Real>& frequencies, std::vector<Real>& extents);

 public:
  Vibrato() {
    declareInput(_pitch, "pitch", "the pitch trajectory [Hz].");
    declareOutput(_vibratoFrequency, "vibratoFrequency", "estimated vibrato frequency (or speed) [Hz]; zero if no vibrato was detected.");
    declareOutput(_vibratoExtend, "vibratoExtend","estimated vibrato extent (or depth) [cents]; zero if no vibrato was detected.") ;
      
  }

  void declareParameters() {
    declareParameter("minFrequency", "minimum considered vibrato frequency [Hz]", "(0,inf)", 4.0);
    declareParameter("maxFrequency", "maximum considered vibrato frequency [Hz]", "(0,inf)", 8.0);
    declareParameter("minExtend", "minimum considered vibrato extent [cents]", "(0,inf)", 50.0);
    declareParameter("maxExtend", "maximum considered vibrato extent [cents]", "(0,inf)", 250.0);
    declareParameter("sampleRate", "sample rate of the input pitch contour", "(0,inf)", 44100.0/128.0);
  }

  void compute();
  void configure();
  void reset();

  static const char* name;
  static const char* category;
  static const char* description;

 protected:
  Real _maxFrequency;
  Real _minFrequency;
  Real _maxExtend;
  Real _minExtend;
  Real _sampleRate;
  
  
};


}}
