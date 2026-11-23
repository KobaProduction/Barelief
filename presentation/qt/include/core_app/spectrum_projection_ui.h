#pragma once
#include <application/display_analysis.h>
#include <QStringList>

namespace presentation {
inline constexpr const char* spectrum_compensation_caption="FFT and window compensation";
inline const char* spectrum_projection_caption(application::display_analysis::SpectrumProjection value) {
    using enum application::display_analysis::SpectrumProjection;
    switch(value){case Real:return "Real";case Imaginary:return "Imaginary";case Phase:return "Phase, radians";
    case Magnitude:return "FFT magnitude: raw or window-scaled";case PeakAmplitude:return "One-sided peak amplitude";
    case Power:return "Power spectrum (spectrum scaling)";case Psd:return "Power spectral density (PSD)";
    case RmsAmplitude:return "One-sided RMS amplitude";
    case BinPower:return "Bin power (PSD x frequency step)";
    case WindowScaledMagnitude:return "Window-scaled magnitude";}return "";
}
inline const char* spectrum_projection_caption(int value) {
    return spectrum_projection_caption(static_cast<application::display_analysis::SpectrumProjection>(value));
}
inline void amplitude_spectrum_choices(QStringList& keys,QStringList& captions) {
    using namespace application::display_analysis;
    for(const auto value:amplitude_spectrum_projections()){
        keys.push_back(QString::fromUtf8(spectrum_projection_name(value)));
        captions.push_back(QString::fromUtf8(spectrum_projection_caption(value)));
    }
}
}
