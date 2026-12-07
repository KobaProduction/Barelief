#pragma once
#include <signal_contracts/data_frame.h>
#include <dataflow_runtime/runtime.h>
#include <domain/graph/node_factory.h>
#include <libs/dataflow_runtime/src/rhythm_output_projection.h>
#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>
#include <variant>

namespace streaming_rhythm_test {
inline signal_contracts::FrameStamp window(std::int64_t begin=0,std::uint64_t count=4096,
                                           signal_contracts::Ratio delay={1,1000}) {
    signal_contracts::FrameStamp stamp;
    stamp.epoch=1;stamp.producer_epoch=2;stamp.generation=3;stamp.graph_revision=4;
    stamp.sequence=5;stamp.source_sequence=6;stamp.stream_id="streaming-rhythm-evidence-fixture";
    stamp.timestamp_ticks=begin;stamp.sample_begin=begin;stamp.sample_count=count;
    stamp.has_sample_interval=true;stamp.latency_seconds=delay;
    return stamp;
}
// Independent literal coordinates for N4096/H600/Fs36000 and 1 ms nominal delay.
inline constexpr std::array<double,3> first_window{
    -.001,.05588888888888889,.11277777777777778
};
inline constexpr std::array<double,3> second_window{
    .015666666666666666,.07255555555555555,.12944444444444445
};
// SHA256 of the independent schema2 canonical literal stream (2556 bytes).
// Its unchanged v1 prefix was1172 bytes and hashed to e541f22512ecd88b... .
inline constexpr std::string_view cohort_fingerprint=
    "4789c80fa0d99fa54303b9169bc7c368b8906a2880e447fb2e3f2a3621e87616";
// Same actual shapes, raw available=true and status4660: headers only, no payload (172 bytes).
inline constexpr std::string_view error_cohort_fingerprint=
    "d074e10c38d98278db51fb35cbbfa239115063154764909db77941724ae041c4";
inline std::array<signal_contracts::FrameStamp,4> invalid_raw_windows() {
    auto values=std::array{window(-1),window(0,0),window(INT64_MAX,UINT64_MAX),window()};
    values[3].latency_seconds.denominator=0;
    return values;
}
inline void cohort_candidates(dsp_kernels::rhythm::Output& output) {
    output.candidate_count=2;
    auto& first=output.candidates[0];
    first.bpm=120;first.period_s=.5;first.score=.75f;first.ioi=.5f;first.acf=.25f;
    first.phase_support=.125f;first.t_obs=0.;
    auto& second=output.candidates[1];
    second.bpm=80;second.period_s=.75;second.score=.5f;second.ioi=.25f;second.acf=.125f;
}
inline dsp_kernels::rhythm::Output cohort_output() {
    dsp_kernels::rhythm::Output output;
    cohort_candidates(output);
    output.event_count=1;output.onset_channel_count=1;
    output.events[0]={{0.,.5f,dsp_kernels::rhythm::Kind::Unknown,0,0},
        UINT64_C(9007199254740993),false,0.,1};
    return output;
}
inline constexpr std::array<std::array<std::size_t,2>,8> maximum_shapes{{
    {6,21},{42,9},{256,8},{256,1},{26,1},{2,9},{95,1},{6,1}
}};
using Check=void (*)(bool,const char*);
struct Projection {
    domain::OwnedProcessingContract legacy_owner;
    signal_contracts::NumericContract legacy_contract;
    std::array<domain::OwnedProcessingContract,8> owners;
    std::array<signal_contracts::NumericContract,8> contracts;
    std::array<signal_contracts::PlaneLayout,8> planes;
    alignas(double) std::array<std::byte,23624> storage;
    std::array<signal_contracts::MutableNumericView,8> targets;
    explicit Projection(Check check) {
        constexpr signal_contracts::FrameLimits frames{1,65536,1048576,65536,1024,65536};
        constexpr domain::ProcessingAdmissionLimits limits{64,128,20,32,1048576,4194304,frames};
        domain::ConfiguredProcessingNode node;
        check(bool(domain::make_processing_node("RhythmAnalyzer",42,limits,node,{36000,4096,256,512})),
            "prepare real projection contracts for app observer");
        check(node.outputs.size()==20,"all eight projection contracts exist");
        legacy_owner=node.outputs[0].contract;
        legacy_contract=std::get<signal_contracts::NumericContract>(legacy_owner.view());
        std::size_t offset=0;
        for(std::size_t index=0;index<8;++index) {
            owners[index]=node.outputs[index+12].contract;
            contracts[index]=std::get<signal_contracts::NumericContract>(owners[index].view());
            const auto shape=maximum_shapes[index];
            const auto matrix=contracts[index].shape.rank==signal_contracts::Rank::Matrix;
            planes[index]={0,{matrix?shape[1]*8:8,matrix?8u:0u}};
            const auto bytes=shape[0]*shape[1]*8;
            targets[index]={&contracts[index],std::span{storage}.subspan(offset,bytes),{&planes[index],1},shape};
            offset+=bytes;
        }
    }
    signal_contracts::Status project(const dsp_kernels::rhythm::Output& output) {
        return dataflow_runtime::detail::project_rhythm_output(output,targets);
    }
    dataflow_runtime::NumericPortFrameView event(std::size_t index,
                                                signal_contracts::FrameStamp stamp=window()) const {
        dataflow_runtime::NumericPortFrameView value;
        value.graph_id="streaming-rhythm-evidence-fixture";value.identity={42,domain::PortId(index+12)};
        value.direction=domain::PortDirection::Output;value.kind="RhythmAnalyzer";
        value.contract=contracts[index];value.frame={stamp,targets[index].view()};
        value.delivery={4,1};
        return value;
    }
};
}
