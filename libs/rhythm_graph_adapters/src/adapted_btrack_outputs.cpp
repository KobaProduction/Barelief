// SPDX-License-Identifier: AGPL-3.0-or-later
#include "adapted_btrack_operations.h"
#include "operation_io.h"
#include "pcm_stage_write.h"

namespace rhythm_graph_adapters::detail {
using namespace dataflow_runtime;
using namespace signal_contracts;
Status AdaptedBTrackOperation::publish_comb(NumericOperationOutput& o,const NumericOperationOrigin& stamp) noexcept {
        if(o.port==0)return write_vector(o,observations_,stamp);
        if(o.port==1)return write_vector(o,filtered_response_,stamp);
        if(o.port==2)return write_vector(o,balanced_,stamp);
        std::array<float,41> grid{};
        for(std::size_t i=0;i<grid.size();++i)grid[i]=tempo_.tempo_bpm(i);
        return write_vector(o,grid,stamp);
}
Status AdaptedBTrackOperation::publish_decision(NumericOperationOutput& o,const NumericOperationOrigin& stamp) noexcept {
    if(o.port==9)return publish_tempo_update(o);
    if(o.port==4)return write_vector(o,prediction_.cumulative_scores(),stamp);
    if(o.port==7)return write_vector(o,tempo_.state_probabilities(),stamp);
    if(o.port==5 || o.port==6)return write_pcm_scalar(o,std::int64_t(o.port==5?prediction_result_.next_beat:prediction_result_.next_prediction),stamp);
    if(o.port==8)return write_pcm_scalar(o,std::uint8_t(observed_ && frames_>=plan_.history),stamp);
    const std::array<float,4> values{prediction_result_.beat_due?1.f:0.f,tempo_.bpm(),prediction_result_.period_frames,prediction_.latest_cumulative_score()};
    return write_scalar(o,values[o.port],stamp);
}
Status AdaptedBTrackOperation::publish_tempo_update(NumericOperationOutput& output) noexcept {
    if(!tempo_updated_ || !last_tempo_receipt_)return Status::ok;
    return write_scalar(output,tempo_.bpm(),*last_tempo_receipt_);
}
Status AdaptedBTrackOperation::publish_one(NumericOperationOutput& o,const NumericOperationOrigin& stamp) noexcept {
    if(plan_.kind==AdaptedBTrackKind::Onset && o.port)return write_scalar(o,adjusted_,stamp);
    if(plan_.kind==AdaptedBTrackKind::History && o.port==1)return write_vector(o,history_.values(),stamp);
    if(plan_.kind==AdaptedBTrackKind::Resample)return write_vector(o,resampled_,stamp);
    if(plan_.kind==AdaptedBTrackKind::Comb)return publish_comb(o,stamp);
    return plan_.kind==AdaptedBTrackKind::Decision?publish_decision(o,stamp):write_scalar(o,scalar_,stamp);
}
Status AdaptedBTrackOperation::publish(std::span<NumericOperationOutput> outputs,const NumericOperationOrigin& stamp) noexcept {
    for(auto& o:outputs){
        const bool snapshot=(plan_.kind==AdaptedBTrackKind::History && o.port==1) || (plan_.kind==AdaptedBTrackKind::Decision && o.port==4);
        if(snapshot && snapshot_phase_){o.origin=stamp;o.status=Status::unavailable;continue;}
        const auto status=publish_one(o,stamp);if(status!=Status::ok)return status;
    }
    if(++snapshot_phase_==plan_.refresh)snapshot_phase_=0;
    return Status::ok;
}
}
