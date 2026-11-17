#pragma once
#include "algorithmfactory.h"

namespace mir_essentia_native { namespace standard {


class Audio2Pitch : public Algorithm {

  protected: 
    Input<std::vector<Real>> _frame;
    Output<Real> _pitch;
    Output<Real> _pitchConfidence;
    Output<Real> _loudness;
    Output<int> _voiced;

    std::unique_ptr<Algorithm> _pitchAlgorithm;
    std::unique_ptr<Algorithm> _loudnessAlgorithm;
    // auxiliary algorithms for FFT-based pitch
    std::unique_ptr<Algorithm> _windowing;
    std::unique_ptr<Algorithm> _spectrum;

    Real _sampleRate;
    int _frameSize;
    Real _minFrequency;
    Real _maxFrequency;
    std::string _pitchAlgorithmName;
    Real _tolerance;
    Real _pitchConfidenceThreshold;
    Real _loudnessThreshold;
    Real _loudnessThresholdGain;
    
    bool isAboveThresholds(Real pitchConfidence, Real loudness);

  public:
    Audio2Pitch() {
      declareInput(_frame, "frame", "the input frame to analyse");
      declareOutput(_pitch, "pitch", "detected pitch in Hz");
      declareOutput(_pitchConfidence, "pitchConfidence", "confidence of detected pitch (from 0.0 to 1.0)");
      declareOutput(_loudness, "loudness", "detected loudness in decibels");
      declareOutput(_voiced, "voiced", "voiced frame categorization, 1 for voiced and 0 for unvoiced frame");
    }

    ~Audio2Pitch() = default;

    void declareParameters() {
      declareParameter("sampleRate", "sample rate of incoming audio frames", "[8000,inf)", 44100);
      declareParameter("frameSize", "size of input frame in samples", "[1,inf)", 1024);
      declareParameter("minFrequency", "minimum frequency to detect in Hz", "[10,20000]", 60.0);
      declareParameter("maxFrequency", "maximum frequency to detect in Hz", "[10,20000]", 2300.0);
      declareParameter("pitchAlgorithm", "pitch algorithm to use", "{pitchyin,pitchyinfft}", "pitchyinfft");
      declareParameter("weighting", "string to assign a weighting function", "{custom,A,B,C,D,Z}", "custom");
      declareParameter("tolerance", "sets tolerance for peak detection on pitch algorithm", "[0,1]", 1.0);
      declareParameter("pitchConfidenceThreshold", "level of pitch confidence above/below which note ON/OFF start to be considered", "[0,1]", 0.25);
      declareParameter("loudnessThreshold", "loudness level above/below which note ON/OFF start to be considered, in decibels", "[-inf,0]", -51.0);
        }

    void validateConfiguration();
    void createAlgorithms();
    void configurePitchAlgorithm();
    void computePitch(const std::vector<Real>& frame, Real& pitch, Real& pitchConfidence);
    void configure();
    void compute();

    static const char* name;
    static const char* category;
    static const char* description;
};


}}
