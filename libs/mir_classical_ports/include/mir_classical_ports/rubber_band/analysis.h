// SPDX-License-Identifier: GPL-2.0-or-later
// Rubber Band e4296ac8, Copyright 2007-2024 Particular Programs Ltd.
#pragma once
#include <mir_classical_ports/rubber_band/moving_median.h>
namespace mir_classical_ports::rubber_band {
class PercussiveAudioCurve {
public:
    struct Parameters {int sampleRate;int fftSize;};
    explicit PercussiveAudioCurve(Parameters);
    void setSampleRate(int);
    void setFftSize(int);
    void setParameters(Parameters p) {setSampleRate(p.sampleRate);setFftSize(p.fftSize);}
    Parameters getParameters() const noexcept {return parameters_;}
    int getSampleRate() const noexcept {return parameters_.sampleRate;}
    int getFftSize() const noexcept {return parameters_.fftSize;}
    void reset() noexcept;
    float processFloat(const float*,int increment);
    double processDouble(const double*,int increment);
    const char* getUnit() const noexcept {return "bin/total";}
    double getConfidence() const noexcept {return 1.;}
private:
    void recalculate();
    template<class T> T process(const T*,T,T);
    Parameters parameters_;
    int last_bin_=0;
    std::vector<double> previous_;
};
// Source default process_t is Double. Float32 is an explicit source build variant.
template<class T=double> class BasicBinClassifier {
public:
    enum class Classification {Harmonic=0,Percussive=1,Residual=2};
    struct Parameters {
        int binCount,horizontalFilterLength,horizontalFilterLag,verticalFilterLength;
        double harmonicThreshold,percussiveThreshold;
    };
    explicit BasicBinClassifier(Parameters);
    void reset();
    void classify(const T* magnitude,Classification*);
    Parameters parameters() const noexcept {return parameters_;}
private:
    void filter(const T*);
    Classification classify_bin(std::size_t) const noexcept;
    Parameters parameters_;
    std::vector<MovingMedian<T>> horizontal_;
    MovingMedian<T> vertical_;
    std::vector<T> hf_,vf_;
    std::vector<std::vector<T>> lag_;
    std::size_t lag_head_=0;
};
using BinClassifier=BasicBinClassifier<double>;
extern template class BasicBinClassifier<float>;
extern template class BasicBinClassifier<double>;
}
