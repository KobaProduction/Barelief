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
// AGPL-3.0-or-later; source-derived from MTG/essentia@23ae7bad,
// src/algorithms/tonal/pitchyinprobabilistic.cpp. The local recipe replaces
// only streaming plumbing; PitchYinProbabilities/HMM mathematics is local.
#include "pitchyinprobabilistic.h"
#include "essentiamath.h"

namespace mir_essentia_native::standard {
const char* PitchYinProbabilistic::name = "PitchYinProbabilistic";
const char* PitchYinProbabilistic::category = "Pitch";
const char* PitchYinProbabilistic::description = "Native probabilistic YIN batch recipe";

PitchYinProbabilistic::PitchYinProbabilistic()
    : _frameCutter(AlgorithmFactory::create("FrameCutter")),
      _yinProbabilities(AlgorithmFactory::create("PitchYinProbabilities")),
      _yinProbabilitiesHMM(AlgorithmFactory::create("PitchYinProbabilitiesHMM")) {
    declareInput(_signal, "signal", "mono audio");
    declareOutput(_pitch, "pitch", "native pitch track");
    declareOutput(_voicedProbabilities, "voicedProbabilities", "voiced probabilities");
}

void PitchYinProbabilistic::configure() {
    _outputUnvoiced = parameter("outputUnvoiced").toString();
    _frameCutter->configure(INHERIT("frameSize"), INHERIT("hopSize"), "startFromZero", true);
    _yinProbabilities->configure(INHERIT("frameSize"), INHERIT("sampleRate"),
        "lowAmp", parameter("lowRMSThreshold"), INHERIT("preciseTime"));
    // Upstream does not forward these settings to its HMM. Preserve that fact.
}

void PitchYinProbabilistic::extract(const std::vector<Real>& signal,
    std::vector<std::vector<Real>>& candidates,
    std::vector<std::vector<Real>>& probabilities) {
    std::vector<Real> frame, pitch, probability;
    Real rms = 0;
    _frameCutter->input("signal").set(signal);
    _frameCutter->output("frame").set(frame);
    _yinProbabilities->input("signal").set(frame);
    _yinProbabilities->output("pitch").set(pitch);
    _yinProbabilities->output("probabilities").set(probability);
    _yinProbabilities->output("RMS").set(rms);
    for (;;) {
        _frameCutter->compute();
        if (frame.empty()) break;
        _yinProbabilities->compute();
        candidates.push_back(pitch);
        probabilities.push_back(probability);
    }
}

std::vector<Real>& PitchYinProbabilistic::decodeCandidates(
    const std::vector<std::vector<Real>>& candidates, const std::vector<std::vector<Real>>& probabilities) {
    _yinProbabilitiesHMM->input("pitchCandidates").set(candidates);
    _yinProbabilitiesHMM->input("probabilities").set(probabilities);
    auto& pitch = _pitch.get();
    _yinProbabilitiesHMM->output("pitch").set(pitch);
    _yinProbabilitiesHMM->compute();
    return pitch;
}
void PitchYinProbabilistic::storeVoiced(const std::vector<std::vector<Real>>& probabilities) {
    auto& voiced = _voicedProbabilities.get();
    voiced.assign(probabilities.size(), 0.0f);
    for (std::size_t frame=0; frame<probabilities.size(); ++frame)
        for (Real value : probabilities[frame]) voiced[frame] += value;
}
void PitchYinProbabilistic::formatUnvoiced(std::vector<Real>& pitch) {
    for (auto& value : pitch) {
        if (value < 0 && _outputUnvoiced == "zero") value = 0;
        else if (_outputUnvoiced == "abs") value = std::fabs(value);
    }
}
void PitchYinProbabilistic::compute() {
    const auto& signal = _signal.get();
    if (signal.empty()) throw EssentiaException("PitchYinProbabilistic: empty input signal");
    std::vector<std::vector<Real>> candidates, probabilities;
    extract(signal, candidates, probabilities);
    auto& pitch = decodeCandidates(candidates, probabilities);
    storeVoiced(probabilities);
    formatUnvoiced(pitch);
    reset();
}

void PitchYinProbabilistic::reset() {
    _frameCutter->reset();
    _yinProbabilities->reset();
    _yinProbabilitiesHMM->reset();
}
}
