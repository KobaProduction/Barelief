// SPDX-License-Identifier: MIT
#include "rhythm_comparison_plot.h"
#include <pipeline/numeric_projection.h>
#include <barelief/ui_text.h>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>

namespace core_app {
namespace {
bool read_observer_row(const signal_contracts::DataFrameView& frame,std::span<std::uint8_t> values) {
    const auto* numeric=std::get_if<signal_contracts::NumericView>(&frame.payload);
    if(!numeric || numeric->actual[0]*numeric->actual[1]!=values.size())return false;
    for(std::size_t i=0;i<values.size();++i)
        if(signal_contracts::load_element(*numeric,{0,i,0},values[i])!=signal_contracts::Status::ok)return false;
    return true;
}
QPainterPath preview_path(const std::vector<double>& values,const QRect& bounds,bool events) {
    const auto [minimum,maximum]=std::minmax_element(values.begin(),values.end());
    const double range=std::max(*maximum-*minimum,1e-12);
    QPainterPath path;
    for(std::size_t i=0;i<values.size();++i) {
        const double x=bounds.left()+double(i)*bounds.width()/double(values.size()-1);
        const double y=bounds.bottom()-(values[i]-*minimum)*bounds.height()/range;
        if(events)path.addEllipse(QPointF(x,y),2,2);
        else if(!i)path.moveTo(x,y);else path.lineTo(x,y);
    }
    return path;
}
}
RhythmComparisonPlot::RhythmComparisonPlot(QWidget* parent):QWidget(parent),history_(512,96,QImage::Format_Grayscale8) {
    setObjectName("rhythmComparisonPlot");setMinimumHeight(210);history_.fill(0);
}
void RhythmComparisonPlot::clear() {
    reset_history();preview_.clear();label_.clear();update();
}
void RhythmComparisonPlot::reset_history(){history_.fill(0);next_=filled_=0;ordinal_=0;accepted_rows_=0;receipt_capacity_=0;receipt_stamp_={};}
void RhythmComparisonPlot::set_overlays(bool enabled){overlays_=enabled;update();}
void RhythmComparisonPlot::set_preview(std::vector<double> values,QString label,bool events) {
    preview_=std::move(values);label_=std::move(label);events_=events;update();
}
void RhythmComparisonPlot::accept_history(const pipeline::DeliveredNumericHistoryRow& row) {
    if(row.event!=pipeline::NumericHistoryEvent::Row || !row.compact.frame){clear();return;}
    const auto frame=row.compact.frame.view();
    if(row.capacity!=512)return;
    if(frame.stamp.discontinuity)reset_history();
    if(ordinal_ && row.accepted_row_ordinal<=ordinal_)return;
    append_history_row(row);
}
void RhythmComparisonPlot::append_history_row(const pipeline::DeliveredNumericHistoryRow& row) {
    const auto frame=row.compact.frame.view();
    std::array<std::uint8_t,96> values{};
    if(!read_observer_row(frame,values))return;
    append_observer(values,row.accepted_row_ordinal);record_receipt(row,frame.stamp);update();
}
void RhythmComparisonPlot::record_receipt(const pipeline::DeliveredNumericHistoryRow& row,signal_contracts::FrameStamp stamp) {
    ++accepted_rows_;receipt_capacity_=row.capacity;stamp.stream_id={};receipt_stamp_=stamp;
}
void RhythmComparisonPlot::append_observer(std::span<const std::uint8_t> values,std::uint64_t ordinal) {
    const auto gap=ordinal_?std::min(ordinal-ordinal_-1,std::uint64_t(512)):0;
    for(std::size_t column=0;column<gap;++column) {
        for(int band=0;band<96;++band)history_.scanLine(band)[next_]=0;
        next_=(next_+1)%512;
    }
    for(std::size_t i=0;i<values.size();++i)history_.scanLine(95-int(i))[next_]=values[i];
    next_=(next_+1)%512;filled_=std::min(filled_+gap+1,std::size_t(512));ordinal_=ordinal;
}
void RhythmComparisonPlot::paint_history(QPainter& painter,const QRect& bounds) {
    painter.fillRect(bounds,palette().brush(QPalette::Base));
    if(!filled_)return;
    const auto oldest=(next_+512-filled_)%512;
    const auto first=std::min(filled_,512-oldest);
    const int start=bounds.right()-int(filled_*std::size_t(bounds.width())/512)+1;
    const int split=start+int(first*std::size_t(bounds.width())/512);
    painter.drawImage(QRect(start,bounds.top(),split-start,bounds.height()),history_,QRect(int(oldest),0,int(first),96));
    if(first<filled_)painter.drawImage(QRect(split,bounds.top(),bounds.right()-split+1,bounds.height()),history_,QRect(0,0,int(filled_-first),96));
    painter.setPen(palette().color(QPalette::Mid));painter.drawLine(bounds.left(),bounds.center().y(),bounds.right(),bounds.center().y());
}
void RhythmComparisonPlot::paint_preview(QPainter& painter,const QRect& bounds) {
    if(!overlays_ || preview_.size()<2)return;
    const auto path=preview_path(preview_,bounds,events_);
    painter.setPen(palette().color(QPalette::Highlight));painter.drawPath(path);
}
void RhythmComparisonPlot::paintEvent(QPaintEvent*) {
    QPainter painter(this);painter.fillRect(rect(),palette().brush(QPalette::Window));
    painter.setPen(palette().color(QPalette::WindowText));
    painter.drawText(QRect(8,0,width()-16,22),ui::text("Compact observer: 48 bands + 48 notes; newest at right"));
    const QRect observer(8,24,width()-16,std::max(50,height()/2-30));
    paint_history(painter,observer);
    painter.setPen(palette().color(QPalette::WindowText));
    painter.drawText(QRect(8,observer.bottom()+5,width()-16,22),label_);
    const QRect preview(8,observer.bottom()+30,width()-16,std::max(20,height()-observer.bottom()-40));
    painter.fillRect(preview,palette().brush(QPalette::Base));paint_preview(painter,preview);
}
}
