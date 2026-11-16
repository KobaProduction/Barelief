#pragma once
#include <signal_contracts/data_frame.h>
#include <cmath>

namespace numeric_application_oracle {
inline bool temporal_matrix(const signal_contracts::NumericView& matrix,double expected_bin_hz) {
    using namespace signal_contracts;
    if(matrix.actual[0]!=50 || matrix.actual[1]!=257)return false;
    if(matrix.contract->quantity!=Quantity::SpectrumReal || matrix.contract->unit!=NumericUnit::RawAmplitude)return false;
    if(matrix.contract->shape.axes[0]!=Axis::Band || matrix.contract->shape.axes[1]!=Axis::Bin)return false;
    const auto& axis=matrix.contract->coordinates[1];
    if(axis.mode!=CoordinateMode::Regular || axis.unit!=NumericUnit::Hertz || axis.origin!=Ratio{0,1} || !axis.step.denominator)return false;
    if(!matrix.coordinates.axes[1].empty())return false;
    const auto step=double(axis.step.numerator)/double(axis.step.denominator);
    return std::isfinite(step) && std::abs(step-expected_bin_hz)<1e-6;
}
inline bool positive_matrix_energy(const signal_contracts::NumericView& values) {
    double energy=0;
    for(std::size_t band=0;band<50;++band)for(std::size_t bin=0;bin<257;++bin) {
        float value=0;
        if(signal_contracts::load_element(values,{0,band,bin},value)!=signal_contracts::Status::ok || !std::isfinite(value))return false;
        energy+=double(value)*value;
    }
    return energy>0;
}
}
