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
#include "native_fft.h"

namespace mir_essentia_native { namespace standard {


class PitchYinProbabilities : public Algorithm {

 private:
  Input<std::vector<Real> > _signal;
  Output<std::vector<Real> > _pitch;
  Output<std::vector<Real> > _probabilities;
  Output<Real> _RMS;

  std::unique_ptr<Algorithm> _FFT;
  NativeFFTPlan _inverse{dsp_kernels::FourierBackendTransform::ComplexInverse};
  std::unique_ptr<Algorithm> _RMSALGO;
  void normalizeDifferences();
  void calculatePeakProbabilities();
  Real measureRms(const std::vector<Real>& signal);
  void collectCandidates(Real rms);
  void attenuateQuietCandidates(Real rms);

  std::vector<Real> _yin;
  std::vector<Real> _peakProb;
  std::vector<Real> _freq;
  std::vector<Real> _peakProb_freq;

  int _frameSize;
  Real _sampleRate;
  Real _lowAmp;
  bool _preciseTime;

 public:
  PitchYinProbabilities() {
    declareInput(_signal, "signal", "the input signal frame");
    declareOutput(_pitch, "pitch", "the output pitch candidate frequencies in cents");
    declareOutput(_probabilities, "probabilities", "the output pitch candidate probabilities");
    declareOutput(_RMS, "RMS", "the output RMS value");

    _FFT.reset(AlgorithmFactory::create("FFTC"));
    _RMSALGO.reset(AlgorithmFactory::create("RMS"));
  }


  void declareParameters() {
    declareParameter("frameSize", "number of samples in the input frame", "[2,inf)", 2048);
    declareParameter("sampleRate", "sampling rate of the input audio [Hz]", "(0,inf)", 44100.);
    declareParameter("lowAmp", "the low RMS amplitude threshold", "(0,1]", 0.1);  
    declareParameter("preciseTime", "use non-standard precise YIN timing (slow).", "{true,false}", false);
  }

  void configure();
  void compute();

  static const char* name;
  static const char* category;
  static const char* description;

 protected:
  Real parabolicInterpolation(const std::vector<Real> yinBuffer, const size_t tau, const size_t yinBufferSize);
  void slowDifference(const std::vector<Real> sig, std::vector<Real> &yinBuffer);
  void fastDifference(const std::vector<Real> in, std::vector<Real> &yinBuffer, const size_t yinBufferSize);
};


}}
