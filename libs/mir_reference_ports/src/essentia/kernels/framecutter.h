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
#include <cstdint>

namespace mir_essentia_native { namespace standard {


class FrameCutter : public Algorithm {

 protected:
  Input<std::vector<Real> > _buffer;
  Output<std::vector<Real> > _frame;

  bool _startFromZero;
  bool _lastFrameToEndOfFile;
  std::int64_t _startIndex;
  int _frameSize;
  int _hopSize;
  bool _lastFrame;
  int _validFrameThreshold;


 public:
   FrameCutter() : _startIndex(0) {
    declareInput(_buffer, "signal", "the buffer from which to read data");
    declareOutput(_frame, "frame", "the frame to write to");
  }

  void declareParameters() {
    declareParameter("frameSize", "the output frame size", "[1,inf)", 1024);
    declareParameter("hopSize", "the hop size between frames", "[1,inf)", 512);
    declareParameter("validFrameThresholdRatio", "frames smaller than this ratio will be discarded, those larger will be zero-padded to a full frame "
                                                 "(i.e. a value of 0 will never discard frames and a value of 1 will only keep frames that are of length 'frameSize')",
                     "[0,1]", 0.);
    declareParameter("startFromZero", "whether to start the first frame at time 0 (centered at frameSize/2) if true, or -frameSize/2 otherwise (zero-centered)",
                     "{true,false}", false);
    declareParameter("lastFrameToEndOfFile", "whether the beginning of the last frame should reach the end of file. Only applicable if startFromZero is true",
                     "{true,false}", false);
  }

  void configure();
  void reset();

  void compute();

  static const char* name;
  static const char* category;
  static const char* description;


};


}}
