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


class PitchFilter : public Algorithm {

 private:
  Input<std::vector<Real> > _pitchConfidence;
  Input<std::vector<Real> > _pitch;
  Output<std::vector<Real> > _pitchFiltered;

  bool _useAbsolutePitchConfidence;
  long long _minChunkSize;
  int _confidenceThreshold;

  bool areClose(Real num1, Real num2);
  void splitToChunks(const std::vector <Real>& pitch,
    std::vector <std::vector <Real> >& chunks,
    std::vector <long long>& chunksIndexes,
    std::vector <long long>& chunksSize);
  void joinChunks(const std::vector <std::vector <Real> >& chunks, std::vector <Real>& result);
  Real confidenceOfChunk(const std::vector <Real>& pitchConfidence, long long chunkIndex, long long chunkSize);
  void correctOctaveErrorsByChunks(std::vector <Real>& pitch);
  void removeExtremeValues(std::vector <Real>& pitch);
  void correctJumps(std::vector <Real>& pitch);
  void filterNoiseRegions(std::vector <Real>& pitch);
  void correctOctaveErrors(std::vector <Real>& pitch);
  void filterChunksByPitchConfidence(std::vector <Real>& pitch, const std::vector <Real>& pitchConfidence);

 public:
  PitchFilter() {
    declareInput(_pitch, "pitch", "vector of pitch values for the input frames [Hz]");
    declareInput(_pitchConfidence, "pitchConfidence", "vector of pitch confidence values for the input frames");
    declareOutput(_pitchFiltered, "pitchFiltered", "vector of corrected pitch values [Hz]");
  }

  ~PitchFilter() {
  };

  void declareParameters() {
    declareParameter("minChunkSize", "minumum number of frames in non-zero pitch chunks", "[0,inf)", 30);
    declareParameter("useAbsolutePitchConfidence", "treat negative pitch confidence values as positive (use with melodia guessUnvoiced=True)", "{true,false}", false);
    declareParameter("confidenceThreshold", "ratio between the average confidence of the most confident chunk and the minimum allowed average confidence of a chunk", "[0,inf)", 36);
  }

  void configure();
  void compute();

 private:
  std::vector<Real> validatedConfidence(const std::vector<Real>& pitch, const std::vector<Real>& confidence);
  using PitchCorrection = void (PitchFilter::*)(std::vector<Real>&);
  void applyBothDirections(std::vector<Real>& pitch, PitchCorrection correction);
  Real chunkCorrection(const std::vector<Real>& left, const std::vector<Real>& center, const std::vector<Real>& right);
  void correctJump(std::vector<Real>& pitch, std::size_t index, std::size_t after);
  void filterNoiseRound(std::vector<Real>& pitch);
  void filterVariableNoise(std::vector<Real>& pitch);
  Real correctOctave(Real pitch, Real previous, Real center);

 public:

  static const char* name;
  static const char* category;
  static const char* description;

}; // class PitchFilter


}}
