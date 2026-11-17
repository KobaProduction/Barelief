// SPDX-License-Identifier: GPL-2.0-or-later
// PLCA source Float32 state, from Cannam/Benetos Silvet pin830d348f.
#pragma once
#include "Instruments.h"
#include <span>
namespace mir_silvet_ports {
class EM {
public:
    EM(const InstrumentPack*,bool use_shifts);
    void setPitchSparsity(float value) {pitch_sparsity_=value;}
    void setSourceSparsity(float value) {source_sparsity_=value;}
    void iterate(const double* column);
    const float* getEstimate() const {return estimate_.data();}
    const float* getPitchDistribution() const {return pitches_.data();}
    const float* const* getShifts() const;
    const float* const* getSources() const;
    int getBinCount() const {return bins_;}
    int getNoteCount() const {return notes_;}
    int getSourceCount() const {return sources_count_;}
    int getShiftCount() const {return shifts_count_;}
private:
    using Grid=std::vector<std::vector<float>>;
    const InstrumentPack* pack_;
    int notes_,shifts_count_,bins_,sources_count_;
    bool use_shifts_;
    float pitch_sparsity_=1.1f,shift_sparsity_=1.1f,source_sparsity_=1.2f;
    std::vector<float> pitches_,update_pitches_,estimate_,quotient_;
    Grid shifts_,update_shifts_,sources_,update_sources_;
    mutable std::vector<const float*> shift_view_,source_view_;
    const float* template_for(int source,int note,int shift) const;
    void expectation_source(int shift,int source);
    void expectation(std::span<const float> column);
    void maximisation_source(int shift,int source,std::span<float> contributions);
    void maximisation();
    void clear_updates();
    void apply_sparsity();
    void commit_updates();
    void initialize_sources();
};
}
