#pragma once
#include "streaming_ingress_ledger.h"
#include <dataflow_runtime/runtime.h>
#include <rhythm_measurement/process_resources.h>
#include <QJsonObject>
#include <QString>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

namespace rhythm_replay::detail {
enum StreamingCapacityError : std::uint32_t {
    CapacityPayload=1,CapacityIdentity=2,CapacityDuplicate=4,CapacityIncomplete=8,
    CapacityOverflow=16,CapacityProcessing=32,CapacityTerminal=64,CapacityExtent=128,
    CapacityOutcome=256,CapacityClock=512
};
struct StreamingOutputCounter {
    std::uint64_t total=0,available=0,unavailable=0,error=0;
};
struct StreamingCapacityStorage {
    std::size_t session_bytes=0,ledger_capacity=0,ledger_reserved_bytes=0;
    std::uint64_t runtime_owned_requested_bytes=0,runtime_borrowed_requested_bytes=0;
    bool runtime_sum_valid=true;
};
struct StreamingCapacityIdentity {QString source_sha256,graph_sha256,binary_sha256;QJsonObject timing_binding,policy;};
class StreamingCapacity {
public:
    bool prepare(const dataflow_runtime::PreparedGraph&,domain::NodeId,std::uint64_t intended,std::uint64_t generation);
    void observe(const dataflow_runtime::NumericPortFrameView&,
                 const std::optional<dataflow_runtime::StreamingPublicationReceipt>&) noexcept;
    void observe_failure(const std::optional<dataflow_runtime::StreamingPublicationReceipt>&) noexcept;
    void emitted_target_samples(std::uint64_t) noexcept;
    void terminal(const dataflow_runtime::NumericTerminalEvent&,StreamingIngressStatus) noexcept;
    void processing_failed() noexcept {errors_|=CapacityProcessing;}
    void finish(const StreamingIngressLedger&,std::uint64_t decoded,const dataflow_runtime::SchedulerDiagnostics&) noexcept;
    bool complete() const noexcept {return prepared_ && finished_ && !errors_;}
    std::uint64_t cohorts() const noexcept {return cohorts_;}
    const auto& counters() const noexcept {return counters_;}
    std::uint32_t errors() const noexcept {return errors_;}
    void begin_measurement() noexcept;
    void end_measurement() noexcept;
    QJsonObject report(const StreamingCapacityIdentity&,const StreamingCapacityStorage&,const StreamingIngressLedger&,
                       const dataflow_runtime::SchedulerDiagnostics&,std::uint64_t decoded,
                       std::size_t packet,unsigned workers) const;
private:
    domain::NodeId analyzer_=-1;
    std::array<signal_contracts::NumericContract,20> contracts_;
    std::array<StreamingOutputCounter,20> counters_{};
    dataflow_runtime::StreamingPublicationReceipt current_;
    signal_contracts::FrameStamp stamp_;
    signal_contracts::ClockContract clock_;
    std::array<char,128> stream_{},domain_{};
    std::uint64_t generation_=0,intended_=0,emitted_=0,cohorts_=0,no_delivery_=0,refused_=0,last_invocation_=0,last_failure_=0;
    std::uint32_t mask_=0,errors_=0;
    bool prepared_=false,finished_=false,measuring_=false,measured_=false;
    ComparisonProcessResources resources_;
    std::uint64_t steady_started_=0,steady_finished_=0;
    bool begin_cohort(const dataflow_runtime::NumericPortFrameView&,const dataflow_runtime::StreamingPublicationReceipt&) noexcept;
    bool matches(const dataflow_runtime::NumericPortFrameView&,const dataflow_runtime::StreamingPublicationReceipt&) const noexcept;
    bool record(unsigned,bool,bool) noexcept;
    bool payload_valid(unsigned,const dataflow_runtime::NumericPortFrameView&) const noexcept;
    bool add(std::uint64_t&,std::uint64_t) noexcept;
    void close_cohort() noexcept;
    bool prepare_contracts(const dataflow_runtime::PreparedGraph&,domain::NodeId);
    bool observe_payload(unsigned,const dataflow_runtime::NumericPortFrameView&) noexcept;
    bool observe_identity(const dataflow_runtime::NumericPortFrameView&,
                          const std::optional<dataflow_runtime::StreamingPublicationReceipt>&) noexcept;
    void observe_cohort(unsigned,const dataflow_runtime::NumericPortFrameView&,const dataflow_runtime::StreamingPublicationReceipt&) noexcept;
    void reconcile_outputs(const dataflow_runtime::SchedulerDiagnostics&) noexcept;
};
StreamingCapacityStorage streaming_capacity_storage(const dataflow_runtime::PreparedGraph&,const dataflow_runtime::RuntimeContext&,
                                              const StreamingIngressLedger&,std::size_t session_bytes);
}
