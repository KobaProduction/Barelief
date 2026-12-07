#pragma once
#include <apps/rhythm_replay/src/streaming_run_hooks.h>
#include <apps/rhythm_replay/src/streaming_frame_identity.h>
#include <signal_contracts/data_frame.h>
#include <domain/graph/processing_model.h>
#include <domain/music/rhythm_projection.h>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <array>
#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace streaming_capacity_test {
using namespace signal_contracts;
using namespace dataflow_runtime;
namespace rr=rhythm_replay;
namespace r=dsp_kernels::rhythm;
inline constexpr std::uint64_t wide_provider_id=UINT64_C(9007199254740993),wide_mapping_ref=UINT64_C(9007199254740995);
inline void put(QByteArray& data,std::uint64_t value,unsigned bytes) {
    for(unsigned index=0;index<bytes;++index)data.append(char((value>>(8*index))&255));
}
inline QString silence(const QString& path,unsigned samples) {
    QByteArray data("RIFF",4);put(data,36+samples*2,4);data.append("WAVEfmt ",8);put(data,16,4);
    put(data,1,2);put(data,1,2);put(data,48000,4);put(data,96000,4);put(data,2,2);put(data,16,2);
    data.append("data",4);put(data,samples*2,4);data.append(QByteArray(samples*2,char(0)));
    QFile file(path);assert(file.open(QIODevice::WriteOnly));assert(file.write(data)==data.size());return path;
}
inline QJsonObject read(const QString& path) {
    QFile file(path);assert(file.open(QIODevice::ReadOnly));QJsonParseError error;
    const auto value=QJsonDocument::fromJson(file.readAll(),&error);assert(error.error==QJsonParseError::NoError);return value.object();
}
struct ControlledClock {
    mutable std::atomic_uint64_t calls=0;
    bool unknown=false;
    static r::ClockReading sample(const void* raw) noexcept {
        const auto& self=*static_cast<const ControlledClock*>(raw);
        const auto call=self.calls.fetch_add(1,std::memory_order_relaxed);
        if(!call)return {0,1,7,0};
        return self.unknown?r::ClockReading{}:r::ClockReading{UINT64_C(30000000000),1,7,0};
    }
    rr::detail::StreamingClockFixture fixture(const std::shared_ptr<ControlledClock>& owner) {
        rr::detail::StreamingClockFixture value{{sample,this,owner},{1,1,1,1,1,0,0,UINT64_MAX,0,0,1,0,0,0,8191}};
        value.mapping.provider_id=wide_provider_id;value.mapping.mapping_ref=wide_mapping_ref;return value;
    }
};
struct Row {
    unsigned port=0;Status status=Status::ok;std::array<std::size_t,2> actual{};
    FrameStamp stamp;std::array<char,128> stream{};DeliveryStamp delivery;
    std::optional<StreamingPublicationReceipt> outcome;std::size_t first=0,count=0;
};
struct Capture {
    static constexpr unsigned maximum_cohorts=64;
    std::array<domain::OwnedProcessingContract,20> owners;
    std::array<NumericContract,20> contracts;
    std::vector<Row> rows;
    std::vector<std::uint64_t> bits;
    RuntimeContext* context=nullptr;
    domain::NodeId analyzer=-1;
    std::size_t used=0,used_bits=0;
    bool valid=true;
    void prepare(const PreparedGraph& plan,RuntimeContext& state) {
        context=&state;rows.resize(maximum_cohorts*20);bits.resize(maximum_cohorts*2965);
        const auto* graph=plan.numeric_definition();assert(graph);
        for(const auto& node:graph->nodes)if(node.kind=="RhythmAnalyzer")analyzer=node.id;
        assert(analyzer>=0);
        for(unsigned port=0;port<20;++port)prepare_port(plan,port);
    }
    void prepare_port(const PreparedGraph& plan,unsigned port) {
        constexpr FrameLimits limits{1,8192,65536,65536,1024,65536};
        const auto value=plan.port_contract(analyzer,domain::PortDirection::Output,domain::PortId(port));assert(value);
        assert(domain::own_processing_contract(*value,limits,65536,owners[port])==Status::ok);
        contracts[port]=std::get<NumericContract>(owners[port].view());
    }
    bool append_bits(Row& row,const NumericView& view,std::size_t plane,std::size_t r,std::size_t c) noexcept {
        if(used_bits==bits.size()){valid=false;return false;}
        if(load_bits(view,{plane,r,c},view.contract->dtype,bits[used_bits])!=Status::ok){valid=false;return false;}
        ++used_bits;++row.count;return true;
    }
    void values(Row& row,const NumericView& view) noexcept {
        row.first=used_bits;
        for(std::size_t plane=0;plane<view.planes.size();++plane)
            for(std::size_t r=0;r<view.actual[0];++r)
                for(std::size_t c=0;c<view.actual[1];++c)
                    if(!append_bits(row,view,plane,r,c))return;
    }
    bool matches_view(const NumericPortFrameView& event,const NumericView* view,const NumericContract& expected) const noexcept {
        constexpr FrameLimits limits{1,8192,65536,65536,1024,65536};
        return view && view->contract && same_contract(event.contract,expected) &&
            same_contract(*view->contract,expected) && validate_view(event.frame,limits)==event.status;
    }
    bool record_row(Row& row,const NumericPortFrameView& event,const NumericView& view) noexcept {
        row.port=event.identity.port;row.status=event.status;row.actual=view.actual;
        row.stamp=event.frame.stamp;row.delivery=event.delivery;row.outcome=context->streaming_publication_receipt(event.publication);
        return rr::detail::frame_identity::own_text(row.stamp.stream_id,row.stream,row.stamp.stream_id);
    }
    void output(const NumericPortFrameView& event) noexcept {
        if(used==rows.size() || event.identity.node!=analyzer || event.identity.port>=20){valid=false;return;}
        const auto* view=std::get_if<NumericView>(&event.frame.payload);
        if(!matches_view(event,view,contracts[event.identity.port])){valid=false;return;}
        auto& row=rows[used++];
        if(!record_row(row,event,*view)){valid=false;return;}
        if(event.status==Status::ok && row.stamp.available)values(row,*view);
    }
    static std::size_t invocation_column() noexcept {
        const auto& columns=domain::rhythm_projection::diagnostics;
        const auto column=std::find_if(columns.begin(),columns.end(),[](const auto& value){return value.id=="producer_invocation";});
        return std::size_t(column-columns.begin());
    }
    bool valid_outcome(const Row& row) const noexcept {
        NumericPortFrameView event;event.identity.node=analyzer;event.identity.port=domain::PortId(row.port);
        event.frame.stamp=row.stamp;event.delivery=row.delivery;
        return row.outcome && rr::detail::frame_identity::valid_outcome(*row.outcome,event);
    }
    bool diagnostic_invocation_matches(const Row& row) const noexcept {
        if(row.port!=18 || row.status!=Status::ok || !row.stamp.available)return true;
        const auto column=invocation_column();
        return column<domain::rhythm_projection::diagnostics.size() &&
            row.count==domain::rhythm_projection::diagnostics.size() &&
            bits[row.first+column]==row.outcome->header.producer_invocation;
    }
    bool valid_cohort(std::size_t first) const noexcept {
        const auto& anchor=rows[first];
        if(!anchor.outcome || !anchor.outcome->header.producer_invocation)return false;
        for(std::size_t previous=0;previous<first;previous+=20)
            if(rows[previous].outcome->header.producer_invocation==anchor.outcome->header.producer_invocation)return false;
        for(unsigned port=0;port<20;++port) {
            const auto& row=rows[first+port];
            if(row.port!=port || row.outcome!=anchor.outcome || !valid_outcome(row) ||
                row.delivery.graph_revision!=anchor.delivery.graph_revision || row.delivery.epoch!=anchor.delivery.epoch ||
                !rr::detail::frame_identity::same_lineage(row.stamp,anchor.stamp) ||
                !rr::detail::frame_identity::same_time(row.stamp,anchor.stamp) || !diagnostic_invocation_matches(row))return false;
        }
        return true;
    }
    static bool mapped_outcome_equal(const Row& a,const Row& b) noexcept {
        // The matched semantic cohort defines one pair in a run-local ID bijection.
        // Keep both raw receipts intact; every other header/outer field is exact.
        auto mapped=*b.outcome;mapped.header.producer_invocation=a.outcome->header.producer_invocation;
        return *a.outcome==mapped;
    }
    bool payload_equal(const Capture& other,const Row& a,const Row& b) const noexcept {
        if(a.count!=b.count)return false;
        const auto invocation=invocation_column();
        for(std::size_t index=0;index<a.count;++index) {
            // Both raw cells were independently bound to their own raw receipt.
            if(a.port==18 && index==invocation)continue;
            if(bits[a.first+index]!=other.bits[b.first+index])return false;
        }
        return true;
    }
    bool row_equal(const Capture& other,std::size_t index) const noexcept {
        const auto& a=rows[index];const auto& b=other.rows[index];
        return a.port==b.port && a.status==b.status && a.actual==b.actual &&
            a.delivery.graph_revision==b.delivery.graph_revision && a.delivery.epoch==b.delivery.epoch &&
            mapped_outcome_equal(a,b) && a.stamp.available==b.stamp.available &&
            rr::detail::frame_identity::same_lineage(a.stamp,b.stamp) &&
            rr::detail::frame_identity::same_time(a.stamp,b.stamp) && payload_equal(other,a,b);
    }
    bool preserves_wide_identity() const noexcept {
        const auto& columns=domain::rhythm_projection::diagnostics;
        const auto column=std::find_if(columns.begin(),columns.end(),[](const auto& value){return value.id=="publication_mapping_ref";});
        if(column==columns.end())return false;
        bool found=false;
        for(std::size_t index=0;index<used;++index)if(rows[index].port==18 && rows[index].stamp.available) {
            if(rows[index].count!=columns.size() || bits[rows[index].first+std::size_t(column-columns.begin())]!=wide_mapping_ref)return false;
            found=true;
        }
        return found;
    }
    bool contracts_equal(const Capture& other) const noexcept {
        for(unsigned port=0;port<20;++port)if(!same_contract(contracts[port],other.contracts[port]))return false;
        return true;
    }
    bool cohorts_valid(const Capture& other) const noexcept {
        for(std::size_t first=0;first<used;first+=20)if(!valid_cohort(first) || !other.valid_cohort(first))return false;
        return true;
    }
    bool equals(const Capture& other) const noexcept {
        if(!valid || !other.valid || used!=other.used || !used || used%20 || used_bits!=other.used_bits)return false;
        if(!contracts_equal(other) || !cohorts_valid(other))return false;
        for(std::size_t index=0;index<used;++index)if(!row_equal(other,index))return false;
        return true;
    }
};
}
