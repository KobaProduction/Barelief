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

namespace mir_essentia_native::standard {
class PitchYinProbabilistic : public Algorithm {
    Input<std::vector<Real>> _signal;
    Output<std::vector<Real>> _pitch, _voicedProbabilities;
    std::unique_ptr<Algorithm> _frameCutter, _yinProbabilities, _yinProbabilitiesHMM;
    std::string _outputUnvoiced;
    void extract(const std::vector<Real>& signal,
        std::vector<std::vector<Real>>& candidates,
        std::vector<std::vector<Real>>& probabilities);
    std::vector<Real>& decodeCandidates(const std::vector<std::vector<Real>>& candidates,
        const std::vector<std::vector<Real>>& probabilities);
    void storeVoiced(const std::vector<std::vector<Real>>& probabilities);
    void formatUnvoiced(std::vector<Real>& pitch);
public:
    PitchYinProbabilistic();
    void declareParameters() {
    declareParameter("sampleRate", "the sampling rate of the audio signal [Hz]", "(0,inf)", 44100.);
    declareParameter("frameSize", "the frame size of FFT", "(0,inf)", 2048);
    declareParameter("hopSize", "the hop size with which the pitch is computed", "[1,inf)", 256); 
    declareParameter("lowRMSThreshold", "the low RMS amplitude threshold", "(0,1]", 0.1);  
    declareParameter("outputUnvoiced", "whether output unvoiced frame. zero: output non-voiced pitch as 0.; abs: output non-voiced pitch as absolute values; negative: output non-voiced pitch as negative values", "{zero,abs,negative}", "negative");
    declareParameter("preciseTime", "use non-standard precise YIN timing (slow).", "{true,false}", false);
  }
    void configure() override;
    void compute() override;
    void reset() override;
    static const char* name;
    static const char* category;
    static const char* description;
};
}
