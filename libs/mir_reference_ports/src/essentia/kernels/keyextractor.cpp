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
// tonal/key.cpp (streaming Key) and extractor/keyextractor.cpp.
// Native EOF aggregation is explicit; no upstream scheduler is linked.
#include "keyextractor.h"
#include "essentiamath.h"

namespace mir_essentia_native::standard {
const char* StreamingKeyNative::name = "Key.streaming";
const char* StreamingKeyNative::category = "Tonal";
const char* StreamingKeyNative::description = "Native streaming Key at EOF";
const char* KeyExtractor::name = "KeyExtractor";
const char* KeyExtractor::category = "Tonal";
const char* KeyExtractor::description = "Native key extraction batch recipe";

StreamingKeyNative::StreamingKeyNative() : _keyAlgo(AlgorithmFactory::create("Key")) {
    declareInput(_pcp, "pcp", "whole sequence of original PCP tokens");
    declareOutput(_key, "key", "key label");
    declareOutput(_scale, "scale", "scale label");
    declareOutput(_strength, "strength", "native key strength");
}
void StreamingKeyNative::configure() {
    _keyAlgo->configure(INHERIT("usePolyphony"), INHERIT("useThreeChords"),
        INHERIT("numHarmonics"), INHERIT("slope"), INHERIT("profileType"),
        INHERIT("pcpSize"), INHERIT("useMajMin"));
    _averageDetuningCorrection = parameter("averageDetuningCorrection").toBool();
    _pcpThreshold = parameter("pcpThreshold").toReal();
}
void StreamingKeyNative::normalizePcpPeak(std::vector<Real>& pcp) { normalize(pcp); }
void StreamingKeyNative::pcpGate(std::vector<Real>& pcp, Real threshold) {
    for (auto& value : pcp) if (value < threshold) value = 0.f;
}
void StreamingKeyNative::shiftPcp(std::vector<Real>& pcp) {
    const int resolution = int(pcp.size()) / 12;
    normalize(pcp);
    int index = argmax(pcp);
    index %= resolution;
    const auto begin = index > resolution / 2 ? pcp.end() + index - resolution : pcp.begin() + index;
    std::rotate(pcp.begin(), begin, pcp.end());
}
void StreamingKeyNative::compute() {
    auto average = meanFrames(_pcp.get());
    if (_pcpThreshold > 0.f) { normalizePcpPeak(average); pcpGate(average, _pcpThreshold); }
    if (_averageDetuningCorrection) shiftPcp(average);
    Real relative = 0;
    _keyAlgo->input("pcp").set(average);
    _keyAlgo->output("key").set(_key.get());
    _keyAlgo->output("scale").set(_scale.get());
    _keyAlgo->output("strength").set(_strength.get());
    _keyAlgo->output("firstToSecondRelativeStrength").set(relative);
    _keyAlgo->compute();
}
void StreamingKeyNative::reset() { _keyAlgo->reset(); }

KeyExtractor::KeyExtractor()
    : _spectralWhitening(AlgorithmFactory::create("SpectralWhitening")),
      _hpcpKey(AlgorithmFactory::create("HPCP")),
      _keyAlgo(AlgorithmFactory::create("Key.streaming")) {
    declareInput(_audio, "audio", "mono audio");
    declareOutput(_key, "key", "key label");
    declareOutput(_scale, "scale", "scale label");
    declareOutput(_strength, "strength", "native key strength");
}
void KeyExtractor::configure_frontend() {
    _spectralFrontend.configure({parameter("sampleRate").toReal(),
        parameter("frameSize").toInt(), parameter("hopSize").toInt(), parameter("windowType").toLower(), 0,
        parameter("minFrequency").toReal(), parameter("maxFrequency").toReal(),
        parameter("spectralPeaksThreshold").toReal(), parameter("maximumSpectralPeaks").toInt()});
    _spectralWhitening->configure(INHERIT("maxFrequency"), INHERIT("sampleRate"));
}
void KeyExtractor::configure_tonal() {
    _hpcpKey->configure("bandPreset", false, "harmonics", 4,
        INHERIT("maxFrequency"), INHERIT("minFrequency"), "nonLinear", false,
        "normalized", "none", "referenceFrequency", parameter("tuningFrequency"),
        INHERIT("sampleRate"), "size", parameter("hpcpSize"), INHERIT("weightType"),
        "windowSize", 1.0, "maxShifted", false);
    _keyAlgo->configure("usePolyphony", false, "useThreeChords", false,
        "numHarmonics", 4, "slope", 0.6, INHERIT("profileType"),
        "pcpSize", parameter("hpcpSize"), INHERIT("pcpThreshold"),
        INHERIT("averageDetuningCorrection"));
}
void KeyExtractor::configure() { configure_frontend(); configure_tonal(); }

void KeyExtractor::bind_frontend(const std::vector<Real>& audio, FrameBuffers& b) {
    _spectralFrontend.bind(audio, b.spectral);
    SpectralPeakFrontend::bindWhitening(*_spectralWhitening, b.spectral, b.white);
    _hpcpKey->input("frequencies").set(b.spectral.frequencies);
    _hpcpKey->input("magnitudes").set(b.white);
    _hpcpKey->output("hpcp").set(b.pcp);
}
void KeyExtractor::compute_pcp() {
    _spectralWhitening->compute();
    _hpcpKey->compute();
}
std::vector<std::vector<Real>> KeyExtractor::extract_pcp(const std::vector<Real>& audio) {
    FrameBuffers buffers;
    bind_frontend(audio, buffers);
    std::vector<std::vector<Real>> frames;
    while (_spectralFrontend.next(buffers.spectral)) {
        compute_pcp();
        frames.push_back(buffers.pcp);
    }
    return frames;
}
void KeyExtractor::compute() {
    const auto& audio = _audio.get();
    if (audio.empty()) throw EssentiaException("KeyExtractor: empty input signal");
    auto frames = extract_pcp(audio);
    _keyAlgo->input("pcp").set(frames);
    _keyAlgo->output("key").set(_key.get()); _keyAlgo->output("scale").set(_scale.get());
    _keyAlgo->output("strength").set(_strength.get()); _keyAlgo->compute();
    reset();
}
void KeyExtractor::reset() {
    _spectralFrontend.resetAll();
    _spectralWhitening->reset(); _hpcpKey->reset(); _keyAlgo->reset();
}
}
