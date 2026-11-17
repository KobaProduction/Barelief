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
// Selected native streaming FrameCutter noise policy expressed as a reusable
// cold stage. Standard FrameCutter supplies the shared slicing implementation;
// the source noise branch retains its original left-padding copy and PRNG.
// This stage is not an implementation of the upstream streaming scheduler.
#pragma once
#include "framecutter.h"
namespace mir_essentia_native::standard {
class FrameCutterNoise final : public FrameCutter {
    std::unique_ptr<Algorithm> noise_;
public:
    FrameCutterNoise();
    void configure() override;
    void compute() override;
    static const char* name;
};
}
