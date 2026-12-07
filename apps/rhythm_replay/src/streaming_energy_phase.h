#pragma once
#include <dataflow_runtime/runtime.h>
#include <dsp_kernels/energy_phase.h>
#include <QJsonObject>
#include <vector>

namespace rhythm_replay::detail {
struct StreamingEvidenceSettings;
struct StreamingEvidenceState;
struct StreamingFrameRecord;
struct StreamingDecisionFrameRecord;
struct StreamingTimingFrameRecord;
struct StreamingPublicationReceipt;
struct StreamingEnergyPhaseSettings {
    domain::NodeId rms_node=-1;
    std::uint64_t requested_raw_end=0;
};
// One requested assessment in the prepared replay receiver. PCM frames stay
// in the graph; only reduced scalars and their owned receipts are retained.
class StreamingEnergyPhase {
public:
    explicit StreamingEnergyPhase(const StreamingEvidenceSettings&);
    void observe(const dataflow_runtime::NumericPortFrameView&,const StreamingPublicationReceipt&,
        const StreamingEvidenceState&) noexcept;
    void assess(const StreamingEvidenceState&,const StreamingFrameRecord&,const StreamingTimingFrameRecord&,
        const StreamingDecisionFrameRecord&) noexcept;
    QJsonObject report() const;
    std::size_t reserved_bytes() const noexcept;
private:
    struct Block {
        std::uint64_t ingress=0,invocation=0,trigger_end=0,offered_ns=0,ready_ns=0;
        bool invalid=false;
    };
    struct Assessment {
        std::uint64_t analysis_version=0,invocation=0,epoch=0,trigger_end=0,receiver_ns=0;
        std::uint64_t support_begin=0,support_end=0,rms_ready_ns=0,result_ready_ns=0;
        std::size_t rank=0;
        double period_s=0,bpm=0,candidate_t_obs_s=0;
        std::optional<dsp_kernels::rhythm::EnergyPhase> phase;
        const char* reason="no_received_checkpoint";
    };
    std::vector<double> energies_;
    std::vector<Block> blocks_;
    StreamingEnergyPhaseSettings settings_;
    Assessment assessment_;
    std::optional<std::size_t> block_index(const signal_contracts::FrameStamp&,std::uint64_t epoch) const noexcept;
    void retain_block(std::size_t,const dataflow_runtime::NumericPortFrameView&,const StreamingPublicationReceipt&,
        const StreamingEvidenceState&) noexcept;
    void fit(std::uint64_t receiver_ns,std::uint64_t trigger_end,const StreamingDecisionFrameRecord&,const StreamingFrameRecord&) noexcept;
    void save_fit(const StreamingDecisionFrameRecord&,std::size_t,double,const dsp_kernels::rhythm::EnergyPhase&) noexcept;
    void finish_assessment(const StreamingEvidenceState&) noexcept;
    bool support_available(std::size_t first,std::size_t end,std::uint64_t trigger_end,
        std::uint64_t receiver_ns) noexcept;
};
}
