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


class PitchContourSegmentation : public Algorithm {

 private:
  Input<std::vector<Real> > _pitch;
  Input<std::vector<Real> > _signal;
  Output<std::vector<Real> > _onset;
  Output<std::vector<Real> > _duration;
  Output<std::vector<Real> > _MIDIpitch;
    


 public:
  PitchContourSegmentation() {
    declareInput(_pitch, "pitch", "estimated pitch contour [Hz]");
    declareInput(_signal, "signal", "input audio signal");
    declareOutput(_onset, "onset", "note onset times [s]");
    declareOutput(_duration, "duration", "note durations [s]");
    declareOutput(_MIDIpitch, "MIDIpitch", "quantized MIDI pitch value");
  }

  void declareParameters() {
    declareParameter("minDuration", "minimum note duration [s]", "(0,inf)", 0.1);
    declareParameter("tuningFrequency", "tuning reference frequency  [Hz]", "(0,22000)", 440);
    declareParameter("sampleRate", "sample rate of the audio signal", "(0,inf)", 44100);
    declareParameter("hopSize", "hop size of the extracted pitch", "(0,inf)", 128);
    declareParameter("rmsThreshold", "zscore threshold for note segmentation", "(-inf,0)", -2);
    declareParameter("pitchDistanceThreshold", "pitch threshold for note segmentation [cents]", "(0,inf)", 60);
  }

  void compute();
  void configure();

  static const char* name;
  static const char* category;
  static const char* description;

 private:
  struct Settings {
    int minimumFrames;
    Real pitchThreshold, rmsThreshold, resampleFactor;
  };
  struct Island { int first, last; };

  Settings validateInputs(const std::vector<Real>& pitch, const std::vector<Real>& signal) const;
  static std::vector<Island> voicedIslands(const std::vector<Real>& pitch);
  std::vector<Real> prepareRms(const std::vector<Real>& signal) const;
  std::vector<Real> centsInIsland(const std::vector<Real>& pitch, Island island) const;
  void splitPitchIsland(std::vector<Real>& pitch, Island island, Settings settings) const;
  static std::vector<std::size_t> rmsIndices(Island island, Real resampleFactor, std::size_t size);
  static std::vector<Real> rmsInIsland(Island island, const std::vector<Real>& rms, Real ratio);
  static void splitRmsIsland(std::vector<Real>& pitch, Island island,
      const std::vector<Real>& rms, Settings settings);
  void clearNotes();
  void emitNotes(const std::vector<Real>& pitch, const std::vector<Island>& islands);
  static bool longIsland(Island island, int minimumFrames);

  Real _minDur;
  Real _tuningFreq;
  Real _hopSize;
  Real _sampleRate;
  Real _pitchDistanceThreshold;
  Real _rmsThreshold;
  static constexpr int _hopSizeFeat = 1024;
  static constexpr int _frameSizeFeat = 2048;

};


}}
