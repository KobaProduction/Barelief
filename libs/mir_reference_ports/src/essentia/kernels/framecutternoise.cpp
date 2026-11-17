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
#include "framecutternoise.h"
#include "essentiamath.h"
namespace mir_essentia_native::standard {
const char* FrameCutterNoise::name = "FrameCutter.native_noise";
FrameCutterNoise::FrameCutterNoise() : noise_(AlgorithmFactory::create("NoiseAdder")) {}
void FrameCutterNoise::configure() {
    FrameCutter::configure();
    noise_->configure("fixSeed", false, "level", -100);
}
void FrameCutterNoise::compute() {
    const auto sourceStart = _startIndex;
    FrameCutter::compute();
    auto& frame = _frame.get();
    if (frame.empty() || !isSilent(frame)) return;
    const auto start = static_cast<int>(sourceStart);
    const int left_pad = std::max(0, -start);
    const int available = int(_buffer.get().size()) - std::max(0, start);
    const int acquire_size = std::min(_frameSize - left_pad, available);
    std::vector<Real> input_frame(_frameSize, 0.0);
    // Preserve the source's copy from frame[0], including the already-padded
    // first frame. Shifting to frame[left_pad] would be an undeclared bug fix.
    fastcopy(input_frame.data() + left_pad, frame.data(), acquire_size);
    noise_->input("signal").set(input_frame);
    noise_->output("signal").set(frame);
    noise_->compute();
}
}
