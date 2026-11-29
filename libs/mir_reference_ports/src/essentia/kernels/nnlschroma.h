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
#include "nnls.h"

namespace mir_essentia_native { namespace standard {


class NNLSChroma : public Algorithm {
 public:

 protected:
  Input<std::vector<std::vector<Real> > > _logSpectrum;
  Input<std::vector<Real> > _meanTuning;
  Input<std::vector<Real> > _localTuning;
  Output<std::vector<std::vector<Real> > > _tunedLogfreqSpectrum;
  Output<std::vector<std::vector<Real> > > _semitoneSpectrum;
  Output<std::vector<std::vector<Real> > > _bassChromagram;
  Output<std::vector<std::vector<Real> > > _chromagram;

 public:
  NNLSChroma() {
    declareInput(_logSpectrum, "logSpectrogram", "log spectrum frames");
    declareInput(_meanTuning, "meanTuning", "mean tuning frames");
    declareInput(_localTuning, "localTuning", "local tuning frames");
    declareOutput(_tunedLogfreqSpectrum, "tunedLogfreqSpectrum", "Log frequency spectrum after tuning");
    declareOutput(_semitoneSpectrum, "semitoneSpectrum", "a spectral representation with one bin per semitone");
    declareOutput(_bassChromagram, "bassChromagram", " a 12-dimensional chromagram, restricted to the bass range");
    declareOutput(_chromagram, "chromagram", "a 12-dimensional chromagram, restricted with mid-range emphasis");
  }

  void declareParameters() {
    declareParameter("frameSize", "the input frame size of the spectrum vector", "(1,inf)", 1025);
    declareParameter("sampleRate", "the input sample rate", "(0,inf)", 44100.);
    declareParameter("useNNLS", "toggle between NNLS approximate transcription and linear spectral mapping", "{true,false}", true);
    declareParameter("tuningMode", "local uses a local average for tuning, global uses all audio frames. Local tuning is only advisable when the tuning is likely to change over the audio", "{global,local}", "global");
    declareParameter("spectralWhitening", "determines how much the log-frequency spectrum is whitened", "[0,1.0]", 1.0);
    declareParameter("spectralShape", " the shape of the notes in the NNLS dictionary", "(0.5,0.9)", 0.7);
    declareParameter("chromaNormalization", "determines whether or how the chromagrams are normalised", "{none,maximum,L1,L2}", "none");
  }

  void configure();
  void compute();
  void reset();

  static const char* name;
  static const char* category;
  static const char* description;
  static const Real precision;

 protected:
  bool _useNNLS;
  bool _tuningMode;
  int _doNormalizeChroma;
  size_t _frameSize;
  Real _sampleRate;
  Real _whitening;
  Real _spectralShape;
  std::vector<int> _kernelFftIndex;
  std::vector<int> _kernelNoteIndex;
  std::vector<Real> _kernelValue;
  std::vector<Real> _hw;
  std::vector<Real> _sinvalues;
  std::vector<Real> _cosvalues;
  std::vector<Real> _dict;

  bool logFreqMatrix(Real fs, int frameSize, std::vector<Real> outmatrix);
  Real cospuls(Real x, Real centre, Real width);
  Real pitchCospuls(Real x, Real centre, int binsperoctave);
  std::vector<Real> SpecialConvolution(std::vector<Real> convolvee, std::vector<Real> kernel);
  void dictionaryMatrix(std::vector<Real> dm, Real s_param);

 private:
  struct TuningShift { int whole; Real fraction; };
  struct ChromaFrame {
    std::vector<Real> semitones;
    std::vector<Real> treble = std::vector<Real>(12, 0);
    std::vector<Real> bass = std::vector<Real>(12, 0);
    void addNote(int note, Real value);
  };
  void prepareTuning();
  void prepareWhiteningWindow();
  Real meanTuningOffset(const std::vector<Real>& mean) const;
  std::vector<TuningShift> tuningShifts(const std::vector<Real>& mean, const std::vector<Real>& local,
                                      std::size_t frames) const;
  static TuningShift tuningShift(Real bins);
  static std::vector<Real> tuneFrame(const std::vector<Real>& frame, TuningShift shift);
  std::vector<Real> whitenFrame(std::vector<Real> tuned);
  ChromaFrame chromaFrame(const std::vector<Real>& tuned) const;
  void solveNotes(const std::vector<Real>& tuned, ChromaFrame& result) const;
  static void mapNotes(const std::vector<Real>& tuned, ChromaFrame& result);

};


}}
