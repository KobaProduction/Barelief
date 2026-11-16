// SPDX-License-Identifier: MIT
#pragma once
#include <pipeline/numeric_delivery.h>
#include <QWidget>
#include <QImage>
#include <QString>
#include <vector>
class QPainter;

namespace core_app {
class RhythmComparisonPlot final : public QWidget {
public:
    explicit RhythmComparisonPlot(QWidget* parent=nullptr);
    void accept_history(const pipeline::DeliveredNumericHistoryRow&);
    void set_preview(std::vector<double>,QString,bool events);
    void set_overlays(bool enabled);
    void clear();
    std::uint64_t accepted_rows() const noexcept{return accepted_rows_;}
    std::size_t history_capacity() const noexcept{return receipt_capacity_;}
    std::size_t history_columns() const noexcept{return accepted_rows_?96:0;}
    signal_contracts::FrameStamp last_stamp() const noexcept{return receipt_stamp_;}
protected:
    void paintEvent(QPaintEvent*) override;
private:
    QImage history_;
    std::size_t next_=0,filled_=0;
    std::vector<double> preview_;
    QString label_;
    bool overlays_=true,events_=false;
    std::uint64_t ordinal_=0;
    std::uint64_t accepted_rows_=0;
    std::size_t receipt_capacity_=0;
    signal_contracts::FrameStamp receipt_stamp_;
    void paint_history(QPainter&,const QRect&);
    void paint_preview(QPainter&,const QRect&);
    void append_observer(std::span<const std::uint8_t>,std::uint64_t ordinal);
    void reset_history();
    void record_receipt(const pipeline::DeliveredNumericHistoryRow&,signal_contracts::FrameStamp);
    void append_history_row(const pipeline::DeliveredNumericHistoryRow&);
};
}
