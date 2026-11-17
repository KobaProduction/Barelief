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


class TuningFrequency : public Algorithm {

 private:
  Input<std::vector<Real> > _frequencies;
  Input<std::vector<Real> > _magnitudes;
  Output<Real> _tuningCents;
  Output<Real> _tuningFrequency;

 public:
  TuningFrequency() {
    declareInput(_frequencies, "frequencies", "the frequencies of the spectral peaks [Hz]");
    declareInput(_magnitudes, "magnitudes", "the magnitudes of the spectral peaks");
    declareOutput(_tuningFrequency, "tuningFrequency", "the tuning frequency [Hz]");
    std::ostringstream tuningCentsDescription;
    tuningCentsDescription << "the deviation from 440 Hz (between " << wrappingBoundary << " to " << (wrappingBoundary + 100) << " cents)";
    declareOutput(_tuningCents, "tuningCents", tuningCentsDescription.str());
  }

  void declareParameters() {
    declareParameter("resolution", "resolution in cents (logarithmic scale, 100 cents = 1 semitone) for tuning frequency determination", "(0,inf)", 1.0);
  }

  void compute();
  void configure();
  void reset();

  static const char* name;
  static const char* category;
  static const char* description;

  // -35: estimated by looking at the distribution histogram of the tuning
  // frequency values and got the lowest ones, ie: the less likely to have songs
  // which have both higher and lower TF than this one.
  // There is no silver bullet here, but this tries to minimize the error we
  // might make
  static const Real wrappingBoundary;

 protected:
  Real _resolution;
  std::vector<Real> _histogram;
  std::vector<Real> _globalHistogram;

  Real currentTuningCents() const;
  void accumulateHistogram(const std::vector<Real>& frequencies, const std::vector<Real>& magnitudes);
  Real tuningFrequencyFromCents(Real cents) const;
  void updateOutputs();
};


}}
