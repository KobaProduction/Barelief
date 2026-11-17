// SPDX-License-Identifier: GPL-2.0-or-later
#include <mir_silvet_ports/native_stages.h>
#include "cq/cq/CQSpectrogram.h"
#include "cq/src/dsp/Window.h"
#include "EM.h"
#include "FlattenDynamics.h"
#include "LiveInstruments.h"
#include <stdexcept>

namespace mir_silvet_ports {
using Matrix32=std::vector<std::vector<float>>;
SourceCqt::SourceCqt(Pipeline::ProcessingMode mode,std::shared_ptr<const mir_fourier::NativeFourierService> fourier):
    stage_(std::make_unique<cq::CQSpectrogram>(make_source_cqt_parameters(mode,std::move(fourier)),cq::CQSpectrogram::InterpolateLinear)) {}
SourceCqt::~SourceCqt()=default;
std::vector<std::vector<double>> SourceCqt::process(const std::vector<double>& input) {return stage_->process(input);}
std::vector<std::vector<double>> SourceCqt::remaining_output() {return stage_->getRemainingOutput();}

namespace {
class Pack {
    std::vector<InstrumentPack> models_,live_;
    const InstrumentPack* selected_;
public:
    explicit Pack(SourceInstrumentSettings settings):models_(InstrumentPack::listInstrumentPacks()),live_(LiveAdapter::adaptAll(models_)),
        selected_(&select(settings)) {}
    const InstrumentPack& get() const noexcept {return *selected_;}
private:
    const InstrumentPack& select(SourceInstrumentSettings settings) const {
        if(settings.index>=models_.size())throw std::out_of_range("Silvet source instrument index");
        return settings.mode==0?live_[settings.index]:models_[settings.index];
    }
};
Matrix32 rows(const float* const* data,int count,int width) {
    Matrix32 output;
    for(int i=0;i<count;++i)output.emplace_back(data[i],data[i]+width);
    return output;
}
}
SourceTemplates source_templates(SourceInstrumentSettings settings) {
    const Pack selected(settings);
    const auto& pack=selected.get();
    SourceTemplates result{pack.name,{}, {},pack.maxPolyphony,pack.levelThreshold};
    for(const auto& source:pack.templates){
        result.models.insert(result.models.end(),source.data.begin(),source.data.end());
        result.bounds.push_back({source.lowestNote,source.highestNote});
    }
    return result;
}
struct SourceEm::State {
    Pack pack;
    bool shifts;
    EM stage;
    State(SourceInstrumentSettings settings,bool use_shifts,std::optional<float> pitch_sparsity,std::optional<float> source_sparsity):
        pack(settings),shifts(use_shifts),stage(&pack.get(),shifts) {
        stage.setPitchSparsity(pitch_sparsity.value_or(pack.get().pitchSparsity));
        stage.setSourceSparsity(source_sparsity.value_or(pack.get().sourceSparsity));
    }
    SourceEmResult result() const;
};
SourceEmResult SourceEm::State::result() const {
    SourceEmResult output;
    output.pitches.assign(stage.getPitchDistribution(),stage.getPitchDistribution()+stage.getNoteCount());
    output.estimate.assign(stage.getEstimate(),stage.getEstimate()+stage.getBinCount());
    output.sources=rows(stage.getSources(),stage.getSourceCount(),stage.getNoteCount());
    if(shifts)output.shifts=rows(stage.getShifts(),stage.getShiftCount(),stage.getNoteCount());
    return output;
}
SourceEm::SourceEm(SourceInstrumentSettings settings,bool shifts,std::optional<float> pitch_sparsity,std::optional<float> source_sparsity):
    state_(std::make_unique<State>(settings,shifts,pitch_sparsity,source_sparsity)) {}
SourceEm::~SourceEm()=default;
SourceEmResult SourceEm::process(std::span<const double> column) {
    if(column.size()!=std::size_t(state_->stage.getBinCount()))throw std::invalid_argument("source EM column height");
    state_->stage.iterate(column.data());
    return state_->result();
}
SourceCompressor::SourceCompressor(int rate):stage_(std::make_unique<FlattenDynamics>(rate)) {}
SourceCompressor::SourceCompressor(const SourceCompressor& source):stage_(std::make_unique<FlattenDynamics>(*source.stage_)) {}
SourceCompressor::~SourceCompressor()=default;
bool SourceCompressor::storage_bytes(int rate,std::size_t& output) noexcept {
    return FlattenDynamics::required_bytes(rate,output);
}
std::size_t SourceCompressor::owned_bytes() const noexcept {return stage_->owned_bytes();}
SourceCompressorResult SourceCompressor::process(std::span<const float> input) {
    if(input.size()>std::size_t(INT32_MAX))throw std::invalid_argument("Silvet compressor packet exceeds source int");
    SourceCompressorResult result{std::vector<float>(input.size()),1.f};
    process_into(input,result.samples,result.gain);
    return result;
}
bool SourceCompressor::process_into(std::span<const float> input,std::span<float> output,float& gain) noexcept {
    return stage_->process(input,output,gain);
}
void SourceCompressor::reset() noexcept {stage_->reset();}
bool SourceCompressor::copy_state_from(const SourceCompressor& source) noexcept {
    return stage_->copy_state_from(*source.stage_);
}
SourceWindowResult source_window(int type,std::span<const double> samples) {
    cq::Window<double> window(cq::WindowType(type),int(samples.size()));
    SourceWindowResult result{{samples.begin(),samples.end()},window.getWindowData()};
    window.cut(result.samples.data());
    return result;
}
int source_default_window_type() noexcept {return cq::HanningWindow;}
}
