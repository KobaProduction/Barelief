// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <core_app/numeric_full_comparison.h>
#include <dataflow_runtime/runtime.h>
#include <QJsonArray>
#include <QJsonObject>
#include <memory>
#include <optional>

// A synchronous, bounded measurement adapter. All storage is allocated before
// processing; borrowed NumericViews never escape observe(). JSON is cold-only.
class ComparisonCapture {
    struct Impl;
    std::unique_ptr<Impl> impl_;
public:
    ComparisonCapture(const full_comparison::Composition&,const dataflow_runtime::PreparedGraph&,
                      const rhythm_frontend::Profile&,std::size_t maximum_frames,bool delayed_tempogram=false);
    ~ComparisonCapture();
    void set_frontier(double seconds) noexcept;
    // Actual FrameBuffer publication, before any of its synchronous routes.
    void begin_frame(const signal_contracts::FrameStamp&) noexcept;
    std::optional<std::size_t> current_frame() const noexcept;
    void observe(const dataflow_runtime::NumericPortFrameView&,
        std::optional<std::size_t> delayed_observation={}) noexcept;
    void finish_frame(const signal_contracts::FrameStamp&,std::uint64_t elapsed_nanoseconds) noexcept;
    void mark_packet_error(std::size_t first_frame) noexcept;
    bool complete() const noexcept;
    std::size_t frames() const noexcept;
    std::size_t reserved_bytes() const noexcept;
    QJsonArray streams(const QString& family_filter={},const QString& variant_filter={}) const;
    QJsonArray frame_timings() const;
    QJsonObject telemetry() const;
};

QJsonObject comparison_distribution(std::span<const double> microseconds);
