#pragma once
#include "support.h"
#include <rhythm_replay/spectrum_beat_replay.h>
#include <exception>

namespace rhythm_replay::detail {
class BeatComparison {
public:
    BeatComparison(BeatGraph graph,unsigned source_rate,const SpectrumBeatReplay*);
    domain::NumericProcessingGraph graph() const;
    domain::NodeId source() const noexcept;
    void open(const QString& directory);
    void begin_packet(double ready) noexcept;
    void finish_packet(double elapsed_us);
    static void receive(void*,const dataflow_runtime::NumericPortFrameView&) noexcept;
    QJsonObject finish(const dataflow_runtime::PreparedGraph&,const dataflow_runtime::RuntimeContext&,
        const dataflow_runtime::NumericRuntimeProfile&);
    std::size_t frames() const noexcept {return onset_rows_.size();}
private:
    using Event=dataflow_runtime::NumericPortFrameView;
    void observe(const Event&);
    void capture_window(const signal_contracts::FrameStamp&);
    void onset(const Event&,const signal_contracts::NumericView&);
    void tempo(const signal_contracts::NumericView&);
    void beats(const signal_contracts::NumericView&);
    void sparse_beats(const signal_contracts::NumericView&);
    bool observes_port(const Event&) const noexcept;
    bool is_reference() const noexcept {return graph_==BeatGraph::Reference;}

    BeatGraph graph_;
    const SpectrumBeatReplay* spectrum_;
    unsigned source_rate_;
    CsvFile onsets_,tempo_,beats_;
    struct OnsetRow {
        double center,ready;
        float value;
        bool discontinuity;
        std::int64_t begin;
        std::uint64_t count;
    };
    struct TempoRow {std::size_t frame;double ready;float bpm;};
    struct BeatRow {std::size_t snapshot,frame;double ready;};
    std::optional<OnsetRow> window_;
    std::vector<OnsetRow> onset_rows_;
    std::vector<TempoRow> tempo_rows_;
    std::vector<BeatRow> beat_rows_;
    std::vector<double> packet_us_,frame_packet_us_;
    void write_rows();
    std::exception_ptr observation_error_;
    double ready_=0;
    std::size_t frame_at_packet_start_=0;
};
}
