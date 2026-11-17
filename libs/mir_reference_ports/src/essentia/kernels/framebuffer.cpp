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

#include "framebuffer.h"
//#include <cmath>
#include <algorithm>

using namespace std;
using namespace mir_essentia_native;
using namespace standard;


const char* FrameBuffer::name = "FrameBuffer";
const char* FrameBuffer::category = "Standard";
const char* FrameBuffer::description = DOC(
"This algorithm buffers input non-overlapping audio frames into longer overlapping frames with a hop sizes equal to input frame size.\n\n"
"In standard mode, each compute() call updates and outputs the gathered buffer.\n\n"
"Input frames can be of variate length. Input frames longer than the buffer size will be cropped. Empty input frames will raise an exception."
);


void FrameBuffer::configure() {
  _bufferSize = parameter("bufferSize").toInt();
  _zeroPadding = parameter("zeroPadding").toBool();
  _buffer.resize(_bufferSize);
  reset();
}

void FrameBuffer::reset() {
  if (_zeroPadding) {
    std::fill(_buffer.begin(), _buffer.end(), (Real) 0.);
    _bufferUndefined = 0;
  }
  else {
    _bufferUndefined = _bufferSize;
  }
}

void FrameBuffer::append(const vector<Real>& frame) {
  if (frame.size() >= std::size_t(_bufferSize)) {
    std::copy(frame.end() - _bufferSize, frame.end(), _buffer.begin());
    _bufferUndefined = 0;
    return;
  }
  const int shift = static_cast<int>(frame.size());
  std::copy(_buffer.begin() + shift, _buffer.end(), _buffer.begin());
  std::copy(frame.begin(), frame.end(), _buffer.end() - shift);
  _bufferUndefined = std::max(0, _bufferUndefined - shift);
}

void FrameBuffer::compute() {
  const auto& frame = _frame.get();
  if (frame.empty()) throw EssentiaException("FrameBuffer: the input frame is empty");
  append(frame);
  auto& output = _bufferedFrame.get();
  if (_bufferUndefined) output.clear();
  else output = _buffer;
}
