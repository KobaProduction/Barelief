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


class FrameBuffer : public Algorithm {

 private:
  Input<std::vector<Real> > _frame;
  Output<std::vector<Real> > _bufferedFrame;

  std::vector<Real> _buffer;
  int _bufferSize;
  bool _zeroPadding;
  void append(const std::vector<Real>& frame);
  int _bufferUndefined;  // Number of undefined values in the buffer (= buffer size for the empty buffer on reset).

 public:
  FrameBuffer() {
    declareInput(_frame, "frame", "the input audio frame");
    declareOutput(_bufferedFrame, "frame", "the buffered audio frame");
  }

  void declareParameters() {
    declareParameter("bufferSize", "the buffer size", "(0,inf)", 2048);
    declareParameter("zeroPadding", "initialize the buffer with zeros (output zero-padded buffer frames if `true`, otherwise output empty frames until a full buffer is accumulated)", "{true,false}", true);
  }
  void compute();
  void configure();
  void reset();

  static const char* name;
  static const char* category;
  static const char* description;

};


}}
