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
#include "spectral_peak_frontend.h"

namespace mir_essentia_native::standard {
// A whole-series native EOF recipe for upstream streaming::Key. Its input is
// the explicitly accumulated sequence of original PCP tokens, not live labels.
class StreamingKeyNative : public Algorithm {
    Input<std::vector<std::vector<Real>>> _pcp;
    Output<std::string> _key, _scale;
    Output<Real> _strength;
    std::unique_ptr<Algorithm> _keyAlgo;
    bool _averageDetuningCorrection = true;
    Real _pcpThreshold = 0.2f;
    void normalizePcpPeak(std::vector<Real>& pcp);
    void pcpGate(std::vector<Real>& pcp, Real threshold);
    void shiftPcp(std::vector<Real>& pcp);
public:
    StreamingKeyNative();
    void declareParameters() {
    declareParameter("usePolyphony", "enables the use of polyphonic profiles to define key profiles (this includes the contributions from triads as well as pitch harmonics)", "{true,false}", true);
    declareParameter("useThreeChords", "consider only the 3 main triad chords of the key (T, D, SD) to build the polyphonic profiles", "{true,false}", true);
    declareParameter("numHarmonics", "number of harmonics that should contribute to the polyphonic profile (1 only considers the fundamental harmonic)", "[1,inf)", 4);
    declareParameter("slope", "value of the slope of the exponential harmonic contribution to the polyphonic profile", "[0,inf)", 0.6);
    declareParameter("profileType", "the type of polyphic profile to use for correlation calculation", "{diatonic,krumhansl,temperley,weichai,tonictriad,temperley2005,thpcp,shaath,gomez,noland,edmm,edma,bgate,braw}", "bgate");
    declareParameter("pcpSize", "number of array elements used to represent a semitone times 12 (this parameter is only a hint, during computation, the size of the input PCP is used instead)", "[12,inf)", 36);
    declareParameter("pcpThreshold", "pcp bins below this value are set to 0", "[0,1]", 0.2);
    declareParameter("averageDetuningCorrection", "shifts a pcp to the nearest tempered bin", "{true,false}", true);
    declareParameter("useMajMin", "songs can also be clasified as MajMin [4]. Only avalable for the edma, bgate and braw profiles", "{true,false}", false);
  }
    void configure() override;
    void compute() override;
    void reset() override;
    static const char* name;
    static const char* category;
    static const char* description;
};

class KeyExtractor : public Algorithm {
    Input<std::vector<Real>> _audio;
    Output<std::string> _key, _scale;
    Output<Real> _strength;
    SpectralPeakFrontend _spectralFrontend{"FrameCutter.native_noise"};
    std::unique_ptr<Algorithm> _spectralWhitening, _hpcpKey, _keyAlgo;
    void configure_frontend();
    void configure_tonal();
    struct FrameBuffers {
        SpectralPeakFrontend::Frame spectral;
        std::vector<Real> white, pcp;
    };
    void bind_frontend(const std::vector<Real>& audio, FrameBuffers& buffers);
    void compute_pcp();
    std::vector<std::vector<Real>> extract_pcp(const std::vector<Real>& audio);
public:
    KeyExtractor();
    void declareParameters() {
    declareParameter("sampleRate", "the sampling rate of the audio signal [Hz]", "(0,inf)", 44100.);
    declareParameter("frameSize", "the framesize for computing tonal features", "(0,inf)", 4096);
    declareParameter("hopSize", "the hopsize for computing tonal features", "(0,inf)", 4096);
    declareParameter("windowType", "the window type", "{hamming,hann,hannnsgcq,triangular,square,blackmanharris62,blackmanharris70,blackmanharris74,blackmanharris92}", "hann");
    declareParameter("minFrequency", "min frequency to apply whitening to [Hz]", "(0,inf)", 25.0);
    declareParameter("maxFrequency", "max frequency to apply whitening to [Hz]", "(0,inf)", 3500.0);
    declareParameter("spectralPeaksThreshold", "the threshold for the spectral peaks", "(0,inf)", 0.0001);
    declareParameter("maximumSpectralPeaks", "the maximum number of spectral peaks", "(0,inf)", 60);
    declareParameter("hpcpSize", "the size of the output HPCP (must be a positive nonzero multiple of 12)", "[12,inf)", 12);
    declareParameter("weightType", "type of weighting function for determining frequency contribution", "{none,cosine,squaredCosine}", "cosine");
    declareParameter("tuningFrequency", "the tuning frequency of the input signal", "(0,inf)", 440.0);
    declareParameter("pcpThreshold", "pcp bins below this value are set to 0", "[0,1]", 0.2);
    declareParameter("averageDetuningCorrection", "shifts a pcp to the nearest tempered bin", "{true,false}", true);
    declareParameter("profileType", "the type of polyphic profile to use for correlation calculation", "{diatonic,krumhansl,temperley,weichai,tonictriad,temperley2005,thpcp,shaath,gomez,noland,faraldo,pentatonic,edmm,edma,bgate,braw}", "bgate");

  }
    void configure() override;
    void compute() override;
    void reset() override;
    static const char* name;
    static const char* category;
    static const char* description;
};
}
