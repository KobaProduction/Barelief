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



#include "framecutter.h"
#include "essentiamath.h"
#include <dsp_kernels/temporal_window.h> // for isSilent

using namespace std;

namespace mir_essentia_native {
namespace standard {

const char* FrameCutter::name = "FrameCutter";
const char* FrameCutter::category = "Standard";
const char* FrameCutter::description = DOC("This algorithm slices the input buffer into frames. It returns a frame of a constant size and jumps a constant amount of samples forward in the buffer on every compute() call until no more frames can be extracted; empty frame vectors are returned afterwards. Incomplete frames (frames starting before the beginning of the input buffer or going past its end) are zero-padded or dropped according to the \"validFrameThresholdRatio\" parameter.\n"
"\n"
"The algorithm outputs as many frames as needed to consume all the information contained in the input buffer. Depending on the \"startFromZero\" parameter:\n"
"  - startFromZero = true: a frame is the last one if its end position is at or beyond the end of the stream. The last frame will be zero-padded if its size is less than \"frameSize\"\n"
"  - startFromZero = false: a frame is the last one if its center position is at or beyond the end of the stream\n"
"In both cases the start time of the last frame is never beyond the end of the stream.\n");


void FrameCutter::configure() {
  _frameSize = parameter("frameSize").toInt();
  _hopSize = parameter("hopSize").toInt();
  _startFromZero = parameter("startFromZero").toBool();
  _lastFrameToEndOfFile = parameter("lastFrameToEndOfFile").toBool();

  Real ratio = parameter("validFrameThresholdRatio").toReal();
  if (ratio > 0.5 && !_startFromZero) {
    throw EssentiaException("FrameCutter: validFrameThresholdRatio cannot be "
                            "larger than 0.5 if startFromZero is false (this "
                            "is to prevent loss of the first frame which would "
                            "be only half a valid frame since the first frame "
                            "is centered on the beginning of the audio)");
  }
  const double threshold = round(ratio * _frameSize);
  if (threshold > std::numeric_limits<int>::max())
    throw EssentiaException("FrameCutter: valid frame threshold exceeds the source index range");
  _validFrameThreshold = static_cast<int>(threshold);

  reset();
}

void FrameCutter::reset() {
  _lastFrame = false;

  if (_startFromZero) {
    _startIndex = 0;
  }
  else {
    _startIndex = -(std::int64_t(_frameSize)+1)/2; // +1 so that odd frameSize start before
  }
}


namespace {
bool isLastSourceFrame(bool fromZero, bool reachEof, std::int64_t start, std::int64_t samples,
                       std::int64_t filled, int length) {
  if (fromZero) return !reachEof && start + filled >= samples;
  return filled < length && start + length / 2 >= samples;
}

void writeSourceFrame(const vector<Real>& buffer, vector<Real>& frame, int length, std::int64_t start) {
  frame.resize(length);
  if (!dsp_kernels::copy_zero_padded_frame<Real>(buffer, std::ptrdiff_t(start), frame))
    throw EssentiaException("FrameCutter: frame exceeds the supported coordinate range");
}
}

void FrameCutter::compute() {
  const auto& buffer = _buffer.get();
  auto& frame = _frame.get();
  if (buffer.size() > std::size_t(std::numeric_limits<int>::max()))
    throw EssentiaException("FrameCutter: signal exceeds the source index range");
  const auto samples = static_cast<std::int64_t>(buffer.size());
  if (_lastFrame || buffer.empty() || _startIndex >= samples) {
    frame.clear();
    return;
  }
  // Source threshold counts the leading pad, but excludes the missing tail.
  const auto filled = std::min<std::int64_t>(_frameSize, samples - _startIndex);
  if (filled < _validFrameThreshold) {
    frame.clear();
    _lastFrame = true;
    return;
  }
  writeSourceFrame(buffer, frame, _frameSize, _startIndex);
  _lastFrame = isLastSourceFrame(_startFromZero, _lastFrameToEndOfFile, _startIndex, samples, filled, _frameSize);
  _startIndex += _hopSize;
}

} // namespace standard
} // namespace mir_essentia_native


