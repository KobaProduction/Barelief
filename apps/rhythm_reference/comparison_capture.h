// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <core_app/numeric_full_comparison.h>
#include <dataflow_runtime/runtime.h>
#include <QJsonArray>
#include <QJsonObject>
#include <memory>
#include <optional>

// An owner-commit bounded measurement adapter. All storage is allocated before
// processing; borrowed NumericViews never escape observe(). JSON is cold-only.
class ComparisonCapture {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    ComparisonCapture(const full_comparison::Composition&,const dataflow_runtime::PreparedGraph&,
                      const rhythm_frontend::Profile&,std::size_t maximum_frames,bool delayed_tempogram=false,
                      std::size_t maximum_source_events=0,std::optional<std::size_t> method_index={});
    ~ComparisonCapture();
    void set_frontier(double seconds) noexcept;
    // Actual FrameBuffer publication; asynchronous descendants use lineage.
    void begin_frame(const signal_contracts::FrameStamp&,std::uint64_t ingress_ticket=0,
        std::uint64_t causal_ticket=0) noexcept;
    std::optional<std::size_t> current_frame() const noexcept;
    std::optional<std::size_t> observation(const signal_contracts::FrameStamp&) const noexcept;
    std::optional<std::size_t> observation(std::uint64_t causal_ticket) const noexcept;
    void observe(const dataflow_runtime::NumericPortFrameView&,
        std::optional<std::size_t> delayed_observation={}) noexcept;
    void observe_publication(const dataflow_runtime::NumericPortFrameView&, const domain::PortIdentity& frame_marker,
        const dataflow_runtime::RuntimeContext&) noexcept;
    void finish_frame(const signal_contracts::FrameStamp&,std::uint64_t elapsed_nanoseconds) noexcept;
    void add_kernel_time(const signal_contracts::FrameStamp&,std::uint64_t self_nanoseconds) noexcept;
    void observe_failure(const dataflow_runtime::NumericNodeFailure&,const dataflow_runtime::RuntimeContext&) noexcept;
    bool complete() const noexcept;
    std::size_t frames() const noexcept;
    std::size_t reserved_bytes() const noexcept;
    QJsonArray streams(const QString& family_filter={},const QString& variant_filter={}) const;
    QJsonObject packet_failure(std::uint64_t ingress_ticket) const;
    QJsonArray frame_timings() const;
    QJsonObject telemetry() const;
};

QJsonObject comparison_distribution(std::span<const double> microseconds);
