// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_run.h"
#include "aubio_candidate_receiver.h"
#include "comparison_capture.h"
#include "comparison_workers.h"
#include "comparison_export.h"
#include "comparison_input.h"
#include "comparison_config.h"
#include <rhythm_measurement/process_resources.h>
#include "fourier_profile.h"
#include "research_profile.h"
#include <desktop/numeric_project_document.h>
#include <desktop/compute_workers.h>
#include <dsp_graph_adapters/factory.h>
#include <QCommandLineParser>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QJsonDocument>
#include <QFileInfo>
#include <QThread>
#include <QCoreApplication>
#include <QTextStream>
#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <map>
#include <set>
#include <tuple>
#include <limits>
#include <stdexcept>
#include <thread>

namespace {
using namespace dataflow_runtime;
using namespace signal_contracts;
void require(bool value,const char* message) {if(!value)throw std::invalid_argument(message);}
std::uint64_t monotonic(void*) noexcept {
    return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
}
double positive(const QCommandLineParser& parser,const char* key,double maximum) {
    bool valid=false;const auto value=parser.value(QLatin1String(key)).toDouble(&valid);
    require(valid && std::isfinite(value) && value>0 && value<=maximum,"Invalid comparison numeric option");return value;
}
std::uint32_t checked_count(double value,std::uint32_t maximum) {
    require(std::isfinite(value) && value>0 && value<=maximum && std::trunc(value)==value,"Comparison sample/count options require a positive integer within range");
    return static_cast<std::uint32_t>(value);
}
std::uint32_t discrete(const QCommandLineParser& parser,const char* key,std::uint32_t maximum) {
    return checked_count(positive(parser,key,maximum),maximum);
}
void validate_paced_receivers(const ComparisonArguments& args) {
    require(!args.paced_aubio_receiver || (args.aubio_context_timing && !args.input.isEmpty()),
        "Paced Aubio reception needs a decoded file and complete Aubio causal output");
    require(!args.paced_btrack_receiver || (!args.paced_aubio_receiver && args.causal_metrics && !args.input.isEmpty()),
        "Paced BTrack reception needs a decoded file, causal output and exclusive receiver selection");
}
void validate_observation_modes(const ComparisonArguments& args) {
    require(!(args.catalog && args.capacity),"Catalog and capacity modes are mutually exclusive");
    require(!args.configuration.aubio_btrack_pair || (!args.catalog && !args.capacity && !args.capture_selected),
        "Aubio/BTrack pair requires both method streams in an instrumented run");
    require(!args.dispatch_timing || (args.capacity && !args.serial_oracle),"Dispatcher timing requires worker-mode comparison capacity");
    require(!args.causal_metrics || (!args.capacity && !args.catalog),"Causal metrics require an instrumented FullComparison run");
    require(!args.aubio_context_timing || args.causal_metrics,"Aubio context timing requires causal metrics");
    validate_paced_receivers(args);
    require(!args.capture_selected || (!args.capacity && !args.catalog && !args.family.isEmpty() && !args.variant.isEmpty()),
        "Selected comparison capture requires an instrumented run and exact family and variant");
}
bool paced_receiver(const ComparisonArguments& args) noexcept {
    return args.paced_aubio_receiver || args.paced_btrack_receiver;
}
void validate(const ComparisonArguments& args) {
    validate_observation_modes(args);
    require(args.tempogram_workers>0 && args.tempogram_workers<=comparison_maximum_threads,
        "Comparison compute workers must be1..16");
    require(args.catalog || (!args.output.isEmpty() && (args.synthetic!=!args.input.isEmpty())),"Comparison requires exactly one synthetic or WAV input and a fresh output directory");
    require(rhythm_frontend::valid_profile(args.configuration.frontend),"Invalid comparison frontend profile");
    require(args.configuration.packet_samples>0 && args.configuration.packet_samples<=4096,"Comparison packet samples must be 1..4096");
    require(std::isfinite(args.maximum_seconds) && args.maximum_seconds>=0,"Invalid comparison maximum seconds");
    require(args.catalog || !QFileInfo::exists(args.output),"Comparison output must be a fresh destination");
}
std::optional<std::size_t> capture_method(const full_comparison::Composition& composition,const ComparisonArguments& args) {
    if(!args.capture_selected)return {};
    const auto family=args.family.toStdString(),variant=args.variant.toStdString();
    std::optional<std::size_t> index;
    for(std::size_t i=0;i<composition.methods.size();++i){
        const auto& method=composition.methods[i];
        if(method.family!=family || method.variant!=variant)continue;
        require(!index,"Selected comparison capture requires a unique catalog method");
        index=i;
    }
    require(index.has_value(),"Selected comparison capture method is absent from the catalog");
    return index;
}
struct Sample {
    domain::NodeId node=-1;
    std::uint64_t epoch=0,sequence=0,producer_epoch=0,generation=0,revision=0,source_sequence=0,self=0,inclusive=0;
    std::int64_t timestamp=0;
    std::uint64_t frame=std::numeric_limits<std::uint64_t>::max();
    std::uint64_t finish_nanoseconds=0;
};
QJsonObject sample_json(const Sample& sample,std::size_t ordinal) {
    return {{"epoch",qint64(sample.epoch)},{"sequence",qint64(ordinal)},{"stage_id",QString("node/%1").arg(sample.node)},
        {"scope","graph"},{"kind","self"},{"cost_us",double(sample.self)/1000.},
        {"inclusive_us",double(sample.inclusive)/1000.},{"publication_sequence",qint64(sample.sequence)},
        {"source_sequence",qint64(sample.source_sequence)},{"producer_epoch",qint64(sample.producer_epoch)},
        {"generation",qint64(sample.generation)},{"graph_revision",qint64(sample.revision)},{"timestamp_ticks",qint64(sample.timestamp)},
        {"commit_observed_monotonic_nanoseconds",QString::number(qulonglong(sample.finish_nanoseconds))},
        {"analysis_sequence",sample.frame==std::numeric_limits<std::uint64_t>::max()?QJsonValue::Null:QJsonValue(qint64(sample.frame))},
        {"clock_scope",sample.frame==std::numeric_limits<std::uint64_t>::max()?"packet_or_control":"analysis_frame"}};
}
std::set<domain::NodeId> descendants(const domain::NumericProcessingGraph& graph,domain::NodeId marker) {
    std::set<domain::NodeId> result{marker};bool changed=true;
    while(changed){changed=false;for(const auto& edge:graph.edges)
        if(result.contains(edge.from) && result.insert(edge.to).second)changed=true;}
    return result;
}
std::set<domain::NodeId> shared_nodes(const rhythm_frontend::Ports& p) {
    const std::array ports{p.pcm,p.unwindowed_pcm,p.windowed_pcm,p.coefficients,p.sample_rate,p.fft_size,p.hop_samples,p.frame_rate,
        p.bin_hz,p.real,p.imaginary,p.dc,p.magnitude,p.power,p.phase,p.useful_real,p.useful_imaginary,p.useful_magnitude,
        p.useful_power,p.useful_phase,p.calibrated_amplitude,p.useful_calibrated_amplitude};
    std::set<domain::NodeId> result;for(const auto port:ports)result.insert(port.node);return result;
}
struct Charge {std::uint64_t self=0,invocations=0;};
using Charges=std::map<std::tuple<std::uint64_t,std::uint64_t,domain::NodeId>,Charge>;
struct Packet {double elapsed_us=0;std::size_t begin=0,count=0;std::uint64_t ticket=0;};
std::size_t capped_product(std::size_t limit,std::size_t count,std::size_t width) noexcept {
    return count && width>limit/count?limit:count*width;
}
void charge_material(std::size_t& remaining,std::size_t count,std::size_t width) {
    require(width && count<=remaining/width,"Comparison measurement storage exceeds external retained admission budget");
    remaining-=count*width;
}
QString exact_counter(std::uint64_t value) {return QString::number(qulonglong(value));}
struct CommitReceipt {
    domain::PortIdentity endpoint;
    Status status;
    bool available;
    DeliveryStamp delivery;
    ComparisonReadyTrace::Stamp stamp;
    ComparisonReadyTrace::Causal causal_frame;
    std::uint64_t ingress=0,causal=0,producer=0,monotonic_ns=0;
};
struct RouteReceipt {ReadyTaskRouteTrace route;std::uint64_t observed_ns;};
struct SourceAcceptanceReceipt {NumericSourceAcceptance acceptance;std::uint64_t observed_ns;};
std::uint64_t raw_end(const FrameStamp& stamp) noexcept {
    if(!stamp.available || !stamp.has_sample_interval || stamp.sample_begin<0 ||
        stamp.sample_count>UINT64_MAX-std::uint64_t(stamp.sample_begin))return 0;
    return std::uint64_t(stamp.sample_begin)+stamp.sample_count;
}
QJsonObject phase_anchor_json(const comparison_aubio::Anchor& anchor) {
    const auto& key=anchor.key;
    QJsonObject result{{"sample",exact_counter(anchor.sample)},{"ingress",exact_counter(key.ingress)},{"causal",exact_counter(key.causal)},
        {"producer",exact_counter(key.producer)},{"sequence",exact_counter(key.sequence)},{"source_sequence",exact_counter(key.source_sequence)},
        {"timestamp_ticks",qint64(key.timestamp_ticks)},
        {"raw_end",exact_counter(anchor.raw_end)},{"raw_accepted_ns",exact_counter(anchor.raw_accepted_ns)},
        {"last_output_ns",exact_counter(anchor.last_output_ns)},{"accepted_ns",exact_counter(anchor.accepted_ns)}};
    if(anchor.marker_producer){
        result.insert("window_end",exact_counter(anchor.window_end));
        result.insert("marker_producer",exact_counter(anchor.marker_producer));
    }
    return result;
}
QJsonObject phase_candidate_json(const comparison_aubio::Candidate& candidate) {
    QJsonArray anchors,stream;
    for(const auto& anchor:candidate.anchors)anchors.append(phase_anchor_json(anchor));
    for(const auto value:candidate.anchors.front().key.stream)stream.append(exact_counter(value));
    return {{"anchors",anchors},{"stream",stream},{"target_sample",exact_counter(candidate.target)},
        {"target_lower_ns",exact_counter(candidate.target_lower_ns)},{"ready_ns",exact_counter(candidate.ready_ns)},
        {"owner_ns",exact_counter(candidate.owner_ns)},{"receiver_ns",exact_counter(candidate.receiver_ns)},
        {"lead_170ms",candidate.lead_170ms}};
}
QJsonObject source_acceptance_json(const SourceAcceptanceReceipt& receipt) {
    const auto& value=receipt.acceptance;const auto& stamp=value.stamp;
    return {{"ingress_ticket",exact_counter(value.ingress_ticket)},{"node",value.source.node},{"port",value.source.port},
        {"delivery_epoch",exact_counter(value.delivery.epoch)},{"delivery_revision",exact_counter(value.delivery.graph_revision)},
        {"frame_epoch",exact_counter(stamp.epoch)},{"frame_graph_revision",exact_counter(stamp.graph_revision)},
        {"producer_epoch",exact_counter(stamp.producer_epoch)},{"generation",exact_counter(stamp.generation)},
        {"sequence",exact_counter(stamp.sequence)},{"source_sequence",exact_counter(stamp.source_sequence)},
        {"sample_begin",qint64(stamp.sample_begin)},{"sample_count",exact_counter(stamp.sample_count)},
        {"discontinuity",stamp.discontinuity},{"monotonic_nanoseconds",exact_counter(receipt.observed_ns)}};
}
QJsonObject commit_json(const CommitReceipt& receipt) {
    const auto& stamp=receipt.stamp;
    return {{"ingress_ticket",exact_counter(receipt.ingress)},{"causal_ticket",exact_counter(receipt.causal)},
        {"producer_ticket",receipt.producer?QJsonValue(exact_counter(receipt.producer)):QJsonValue(QJsonValue::Null)},
        {"node",receipt.endpoint.node},{"port",receipt.endpoint.port},{"status",int(receipt.status)},{"available",receipt.available},
        {"delivery_epoch",exact_counter(receipt.delivery.epoch)},{"delivery_revision",exact_counter(receipt.delivery.graph_revision)},
        {"frame_epoch",exact_counter(stamp.epoch)},{"frame_graph_revision",exact_counter(stamp.graph_revision)},
        {"producer_epoch",exact_counter(stamp.producer_epoch)},{"generation",exact_counter(stamp.generation)},
        {"sequence",exact_counter(stamp.sequence)},{"source_sequence",exact_counter(stamp.source_sequence)},
        {"timestamp_ticks",qint64(stamp.timestamp_ticks)},{"causal_frame_sequence",exact_counter(receipt.causal_frame.sequence)},
        {"causal_frame_ticks",qint64(receipt.causal_frame.timestamp_ticks)},{"monotonic_nanoseconds",exact_counter(receipt.monotonic_ns)}};
}
QJsonObject route_json(const RouteReceipt& receipt) {
    const auto& r=receipt.route;
    return {{"producer_ticket",exact_counter(r.producer_ticket)},{"consumer_ticket",exact_counter(r.consumer_ticket)},
        {"ingress_ticket",exact_counter(r.ingress_ticket)},{"causal_ticket",exact_counter(r.causal_ticket)},
        {"producer_node",r.producer_node},{"consumer_node",r.consumer_node},{"producer_port",r.producer_port},
        {"consumer_port",r.consumer_port},{"monotonic_nanoseconds",exact_counter(receipt.observed_ns)}};
}
class CausalObservation {
    using Port=std::pair<domain::NodeId,domain::PortId>;
    using SourceReceipts=std::map<std::uint64_t,const SourceAcceptanceReceipt*>;
    struct Window {
        comparison_aubio::Cohort key;
        std::uint64_t end;
    };
    static constexpr std::size_t maximum_routes=1048576,maximum_deliveries=262144;
    std::vector<Port> endpoints_;
    std::vector<CommitReceipt> deliveries_;
    std::vector<RouteReceipt> routes_;
    std::vector<std::uint64_t> offer_ns_;
    std::vector<SourceAcceptanceReceipt> source_receipts_;
    std::size_t seen_=0,excluded_=0,no_ingress_=0,no_causal_=0,no_producer_=0,delivery_truncated_=0,route_truncated_=0;
    std::size_t source_truncated_=0;
    std::optional<domain::NodeId> aubio_context_;
    std::optional<domain::NodeId> btrack_decision_;
    std::optional<comparison_aubio::Receiver> receiver_;
    std::vector<Window> windows_;
    Port frame_marker_;
    std::size_t unbound_context_callbacks_=0;
    std::uint64_t paced_origin_=0;
    std::uint32_t paced_target_rate_=0;
    std::uint32_t btrack_window_samples_=0,btrack_hop_samples_=0;
    bool marker_seen_=false;
    static void append_method_endpoints(std::vector<Port>& endpoints,const full_comparison::Composition& composition) {
        const auto add=[&](rhythm_frontend::Port port){if(port.node>=0)endpoints.emplace_back(port.node,port.port);};
        add(composition.analysis_frame);add(composition.frontend.real);
        for(const auto& method:composition.methods)for(const auto& output:method.outputs)
            if(output.semantic!="diagnostic")add(output.port);
    }
    static std::vector<Port> selected_endpoints(const full_comparison::Composition& composition,
        std::optional<domain::NodeId> context,std::optional<domain::NodeId> btrack) {
        std::vector<Port> endpoints;
        append_method_endpoints(endpoints,composition);
        if(context)for(domain::PortId port=0;port<14;++port)endpoints.emplace_back(*context,port);
        if(btrack){endpoints.emplace_back(*btrack,0);endpoints.emplace_back(*btrack,8);}
        std::ranges::sort(endpoints);endpoints.erase(std::unique(endpoints.begin(),endpoints.end()),endpoints.end());
        return endpoints;
    }
    static domain::NodeId complete_aubio_context(const full_comparison::Composition& composition,
        const domain::NumericProcessingGraph& graph) {
        const auto method=std::ranges::find_if(composition.methods,[](const auto& item){
            return item.family=="aubio" && item.variant=="frequency-content";
        });
        require(method!=composition.methods.end(),"Aubio context timing needs the declared frequency-content method");
        const auto bpm=std::ranges::find(method->outputs,"bpm",&full_comparison::Output::semantic);
        require(bpm!=method->outputs.end() && bpm->port.port==4,"Aubio BPM must name the actual context owner");
        const auto node=std::ranges::find(graph.nodes,bpm->port.node,&domain::ConfiguredProcessingNode::id);
        require(node!=graph.nodes.end() && node->enabled && node->kind=="ContextBeatSequence" && node->outputs.size()==14,
            "Aubio context timing needs the active fourteen-output ContextBeatSequence");
        for(domain::PortId port=0;port<14;++port)
            require(std::ranges::count(node->outputs,port,&domain::ProcessingPort::id)==1,"Exact Aubio context output scope");
        return node->id;
    }
    static domain::NodeId complete_btrack_decision(const full_comparison::Composition& composition,
        const domain::NumericProcessingGraph& graph) {
        const auto method=std::ranges::find_if(composition.methods,[](const auto& item){
            return item.family=="btrack" && item.variant=="positive-complex-difference";
        });
        require(method!=composition.methods.end(),"Paced BTrack reception needs the declared positive complex difference method");
        const auto beats=std::ranges::find(method->outputs,"beats",&full_comparison::Output::semantic);
        const auto ready=std::ranges::find(method->outputs,"readiness",&full_comparison::Output::semantic);
        require(beats!=method->outputs.end() && ready!=method->outputs.end() && beats->port.port==0 &&
            ready->port.port==8 && beats->port.node==ready->port.node,"Paced BTrack needs one beat and readiness producer");
        const auto node=std::ranges::find(graph.nodes,beats->port.node,&domain::ConfiguredProcessingNode::id);
        require(node!=graph.nodes.end() && node->enabled && node->kind=="AdaptedBTrackBeatDecision",
            "Paced BTrack requires the active stock decision node");
        return node->id;
    }
public:
    struct Reservation {
        std::vector<Port> endpoints;
        std::size_t deliveries=0,routes=0,offers=0;
        std::optional<domain::NodeId> aubio_context;
        std::optional<domain::NodeId> btrack_decision;
        Port frame_marker;
        std::size_t receiver_capacity=0;
        std::uint32_t window_samples=0,hop_samples=0;
    };
    ComparisonThreadObservation coordinator;
    static Reservation admit(const full_comparison::Composition& composition,const domain::NumericProcessingGraph& graph,
        const ComparisonArguments& args,std::size_t maximum,std::size_t maximum_packets,std::size_t& remaining) {
        charge_material(remaining,1,sizeof(CausalObservation));
        charge_material(remaining,maximum_packets,sizeof(std::uint64_t));
        charge_material(remaining,maximum_packets,sizeof(SourceAcceptanceReceipt));
        auto plan=select_observation(composition,graph,args,maximum_packets);
        plan.deliveries=capped_product(maximum_deliveries,plan.endpoints.size(),maximum);
        plan.routes=capped_product(maximum_routes,graph.edges.size(),capped_product(maximum_routes,2,maximum));
        charge_material(remaining,plan.endpoints.capacity(),sizeof(Port));
        charge_material(remaining,plan.deliveries,sizeof(CommitReceipt));
        charge_material(remaining,plan.routes,sizeof(RouteReceipt));
        admit_receiver(plan,args,maximum,remaining);
        return plan;
    }
    explicit CausalObservation(Reservation plan):endpoints_(std::move(plan.endpoints)),offer_ns_(plan.offers),
        aubio_context_(plan.aubio_context),btrack_decision_(plan.btrack_decision),frame_marker_(plan.frame_marker),
        btrack_window_samples_(plan.window_samples),btrack_hop_samples_(plan.hop_samples) {
        deliveries_.reserve(plan.deliveries);
        routes_.reserve(plan.routes);
        source_receipts_.reserve(plan.offers);
        if(!plan.receiver_capacity)return;
        using Input=comparison_aubio::Receiver::Input;
        receiver_.emplace(plan.receiver_capacity,btrack_decision_?Input::BTrack:Input::Aubio);
        if(btrack_decision_)windows_.reserve(plan.receiver_capacity);
    }
    void start_receiver(std::uint64_t origin,std::uint32_t rate) noexcept {
        if(!receiver_)return;
        paced_origin_=origin;paced_target_rate_=rate;
        receiver_->start(origin,rate);
    }
    void record_offer(std::size_t packet,std::uint64_t timestamp) noexcept {offer_ns_[packet]=timestamp;}
    std::uint64_t offer(std::size_t packet) const noexcept {return offer_ns_[packet];}
    void observe(const NumericPortFrameView& event,const RuntimeContext& context) noexcept {
        if(event.direction!=domain::PortDirection::Output)return;
        ++seen_;
        const Port endpoint{event.identity.node,event.identity.port};
        if(!std::ranges::binary_search(endpoints_,endpoint)){++excluded_;return;}
        const auto ingress=context.numeric_publication_ingress(event.publication);
        if(!ingress || !event.causal_ticket){
            observe_unbound(endpoint,ingress);
            return;
        }
        observe_delivery(event,ingress,context.numeric_publication_invocation(event.publication));
    }
    void observe_delivery(const NumericPortFrameView& event,std::uint64_t ingress,std::uint64_t producer) noexcept {
        if(deliveries_.size()==deliveries_.capacity()){++delivery_truncated_;return;}
        const auto& stamp=event.frame.stamp;
        if(!producer)++no_producer_;
        deliveries_.push_back({event.identity,event.status,stamp.available,event.delivery,
            {stamp.epoch,stamp.graph_revision,stamp.producer_epoch,stamp.generation,stamp.sequence,stamp.source_sequence,stamp.timestamp_ticks},
            {event.causal_frame.sequence,event.causal_frame.timestamp_ticks},ingress,event.causal_ticket,producer,monotonic(nullptr)});
        if(receiver_)observe_receiver(event,deliveries_.back());
    }
    static void routed(void* user,const ReadyTaskRouteTrace& route) noexcept {
        auto& state=*static_cast<CausalObservation*>(user);
        if(state.routes_.size()==state.routes_.capacity()){++state.route_truncated_;return;}
        state.routes_.push_back({route,monotonic(nullptr)});
    }
    static void accepted_source(void* user,const NumericSourceAcceptance& receipt) noexcept {
        if(receipt.source!=domain::PortIdentity{1,0})return;
        const auto timestamp=monotonic(nullptr);
        auto& state=*static_cast<CausalObservation*>(user);
        if(state.source_receipts_.size()==state.source_receipts_.capacity()){++state.source_truncated_;return;}
        if(state.receiver_)state.check_continuous_source(receipt.stamp);
        state.source_receipts_.push_back({receipt,timestamp});
    }
    std::size_t reserved_bytes() const noexcept {
        return sizeof(*this)+endpoints_.capacity()*sizeof(Port)+deliveries_.capacity()*sizeof(CommitReceipt)+
            routes_.capacity()*sizeof(RouteReceipt)+offer_ns_.capacity()*sizeof(std::uint64_t)+
            source_receipts_.capacity()*sizeof(SourceAcceptanceReceipt)+windows_.capacity()*sizeof(Window)+
            (receiver_?receiver_->reserved_bytes():0);
    }
    QJsonObject storage(std::size_t packets) const {
        const auto used=sizeof(*this)+endpoints_.size()*sizeof(Port)+deliveries_.size()*sizeof(CommitReceipt)+
            routes_.size()*sizeof(RouteReceipt)+packets*sizeof(std::uint64_t)+source_receipts_.size()*sizeof(SourceAcceptanceReceipt);
        return {{"used_bytes",qint64(used+windows_.size()*sizeof(Window)+
            (receiver_?receiver_->received().size()*sizeof(comparison_aubio::Candidate):0))},
            {"reserved_bytes",qint64(reserved_bytes())},
            {"delivery_record_bytes",qint64(sizeof(CommitReceipt))},{"route_record_bytes",qint64(sizeof(RouteReceipt))},
            {"source_acceptance_record_bytes",qint64(sizeof(SourceAcceptanceReceipt))},
            {"allocation_count",QJsonValue::Null},{"scope","causal recorder and explicit vectors only; excludes allocator overhead and cold JSON"}};
    }
    QJsonObject report(std::span<const Packet> packets) const {
        QJsonArray routes,scope;
        const auto receipts=accepted_offers(packets);
        const auto sources=bound_source_receipts(packets);
        std::size_t unmatched=0,reversed=0;
        const auto deliveries=delivery_report(receipts,sources,unmatched,reversed);
        for(const auto& route:routes_)routes.append(route_json(route));
        for(const auto& [node,port]:endpoints_)scope.append(QJsonObject{{"node",node},{"port",port}});
        auto result=report_json(deliveries,routes,scope,unmatched,reversed,receipts.size(),packets.size());
        result.insert("source_acceptance",source_acceptance_report(sources,receipts.size()));
        append_receiver_reports(result);
        return result;
    }
private:
    static Reservation select_observation(const full_comparison::Composition& composition,const domain::NumericProcessingGraph& graph,
        const ComparisonArguments& args,std::size_t maximum_packets) {
        const auto context=args.aubio_context_timing?std::optional(complete_aubio_context(composition,graph)):std::nullopt;
        const auto btrack=args.paced_btrack_receiver?std::optional(complete_btrack_decision(composition,graph)):std::nullopt;
        return {selected_endpoints(composition,context,btrack),0,0,maximum_packets,context,btrack,
            {composition.analysis_frame.node,composition.analysis_frame.port}};
    }
    static void admit_receiver(Reservation& plan,const ComparisonArguments& args,std::size_t maximum,std::size_t& remaining) {
        if(!paced_receiver(args))return;
        plan.receiver_capacity=maximum;
        charge_material(remaining,maximum,sizeof(comparison_aubio::Candidate));
        if(plan.btrack_decision){
            charge_material(remaining,maximum,sizeof(Window));
            plan.window_samples=args.configuration.frontend.fft_size;
            plan.hop_samples=args.configuration.frontend.hop_samples;
        }
    }
    std::optional<domain::NodeId> receiver_node() const noexcept {
        return btrack_decision_?btrack_decision_:aubio_context_;
    }
    void append_receiver_reports(QJsonObject& result) const {
        if(aubio_context_)result.insert("aubio_context_timing",context_timing_scope());
        if(receiver_)result.insert(btrack_decision_?"paced_btrack_receiver":"paced_aubio_receiver",receiver_report());
    }
    void observe_unbound(Port endpoint,std::uint64_t ingress) noexcept {
        if(!ingress)++no_ingress_;else ++no_causal_;
        if(aubio_context_ && (endpoint.first==*aubio_context_ || endpoint==frame_marker_))++unbound_context_callbacks_;
        if(receiver_ && endpoint.first==receiver_node())receiver_->clear_history();
    }
    QJsonArray delivery_report(const std::map<std::uint64_t,std::uint64_t>& receipts,const SourceReceipts& sources,
        std::size_t& unmatched,std::size_t& reversed) const {
        QJsonArray result;
        for(const auto& delivery:deliveries_){
            audit_delivery(receipts,delivery,unmatched,reversed);
            auto row=commit_json(delivery);
            row.insert("trigger_pcm_acceptance_monotonic_nanoseconds",trigger_acceptance(sources,delivery));
            result.append(row);
        }
        return result;
    }
    void check_continuous_source(const FrameStamp& stamp) noexcept {
        const auto begin=source_receipts_.empty()?0:raw_end(source_receipts_.back().acceptance.stamp);
        if(!raw_end(stamp) || stamp.sample_begin<0 || std::uint64_t(stamp.sample_begin)!=begin ||
            (stamp.discontinuity && begin!=0))receiver_->invalidate_origin();
        if(source_receipts_.empty())return;
        const auto& prior=source_receipts_.back().acceptance.stamp;
        if(stamp.epoch!=prior.epoch || stamp.graph_revision!=prior.graph_revision ||
            stamp.producer_epoch!=prior.producer_epoch || stamp.generation!=prior.generation)
            receiver_->invalidate_origin();
    }
    void verify_marker(const NumericPortFrameView& event) noexcept {
        const auto& stamp=event.frame.stamp;
        if((!marker_seen_ && (!stamp.has_sample_interval || stamp.sample_begin!=0 || stamp.timestamp_ticks!=0)) ||
            (marker_seen_ && stamp.discontinuity))receiver_->invalidate_origin();
        marker_seen_=true;
    }
    const SourceAcceptanceReceipt* source_for(const CommitReceipt& row) const noexcept {
        const auto at=std::ranges::lower_bound(source_receipts_,row.ingress,{},[](const auto& source){
            return source.acceptance.ingress_ticket;
        });
        return at!=source_receipts_.end() && at->acceptance.ingress_ticket==row.ingress &&
            source_matches_delivery(*at,row)?&*at:nullptr;
    }
    static comparison_aubio::Cohort cohort_key(const CommitReceipt& row) noexcept {
        const auto& frame=row.stamp;
        return {{row.delivery.graph_revision,row.delivery.epoch,frame.epoch,frame.graph_revision,frame.producer_epoch,
            frame.generation},row.ingress,row.causal,row.producer,frame.sequence,frame.source_sequence,frame.timestamp_ticks};
    }
    void receive_aubio_port(const NumericPortFrameView& event,const CommitReceipt& row,unsigned port) noexcept {
        const auto* source=source_for(row);
        const auto* view=std::get_if<NumericView>(&event.frame.payload);
        const auto type=port==2?DType::Int64:DType::UInt8;
        std::uint64_t payload=0;
        if(!marker_seen_ || !row.producer || !source || !view || load_bits(*view,{0,0,0},type,payload)!=Status::ok){
            receiver_->clear_history();return;
        }
        receiver_->observe({cohort_key(row),0,raw_end(source->acceptance.stamp),source->observed_ns,row.monotonic_ns},
            port,payload,monotonic,nullptr);
    }
    void remember_window(const NumericPortFrameView& event,const CommitReceipt& row) noexcept {
        const auto& stamp=event.frame.stamp;
        const auto end=raw_end(stamp);
        if(!end || !row.producer || !row.causal || stamp.sample_begin!=row.stamp.timestamp_ticks ||
            stamp.sample_count!=btrack_window_samples_ || !continues_analysis_windows(row) ||
            windows_.size()==windows_.capacity()){
            receiver_->invalidate_origin();return;
        }
        windows_.push_back({cohort_key(row),end});
    }
    bool continues_analysis_windows(const CommitReceipt& row) const noexcept {
        if(windows_.empty())return row.stamp.timestamp_ticks==0;
        const auto& previous=windows_.back().key;
        const auto ticks=row.stamp.timestamp_ticks;
        return row.causal>previous.causal && ticks>previous.timestamp_ticks &&
            std::uint64_t(ticks)-std::uint64_t(previous.timestamp_ticks)==btrack_hop_samples_;
    }
    const Window* window_for(const CommitReceipt& row,const comparison_aubio::Cohort& key) const noexcept {
        const auto at=std::ranges::lower_bound(windows_,row.causal,{},[](const Window& window){return window.key.causal;});
        if(at==windows_.end() || at->key.causal!=row.causal || at->key.stream!=key.stream ||
            at->key.ingress!=key.ingress || at->key.source_sequence!=key.source_sequence ||
            at->key.sequence!=row.causal_frame.sequence || at->key.timestamp_ticks!=row.causal_frame.timestamp_ticks ||
            at->key.timestamp_ticks!=key.timestamp_ticks)return nullptr;
        return &*at;
    }
    static std::optional<std::uint64_t> btrack_flag(const NumericView& view,bool ready) noexcept {
        std::uint64_t bits=0;
        if(load_bits(view,{0,0,0},ready?DType::UInt8:DType::Float32,bits)!=Status::ok)return {};
        if(ready)return bits<=1?std::optional{bits}:std::nullopt;
        const auto beat=std::bit_cast<float>(std::uint32_t(bits));
        if(beat!=0.f && beat!=1.f)return {};
        return beat==1.f?1:0;
    }
    void receive_btrack_port(const NumericPortFrameView& event,const CommitReceipt& row) noexcept {
        if(event.identity.port!=0 && event.identity.port!=8)return;
        const auto key=cohort_key(row);
        const auto* source=source_for(row);
        const auto* window=window_for(row,key);
        const auto* view=std::get_if<NumericView>(&event.frame.payload);
        const bool readiness=event.identity.port==8;
        const auto payload=view?btrack_flag(*view,readiness):std::nullopt;
        if(!row.producer || !source || !window || !payload){receiver_->clear_history();return;}
        const comparison_aubio::Anchor anchor{key,std::uint64_t(key.timestamp_ticks),raw_end(source->acceptance.stamp),
            source->observed_ns,row.monotonic_ns,0,window->end,window->key.producer};
        receiver_->observe(anchor,readiness?1:0,*payload,monotonic,nullptr);
    }
    void observe_receiver(const NumericPortFrameView& event,const CommitReceipt& row) noexcept {
        if(Port{event.identity.node,event.identity.port}==frame_marker_ && row.available && row.status==Status::ok){
            verify_marker(event);
            if(btrack_decision_)remember_window(event,row);
        }
        if(event.identity.node!=receiver_node())return;
        if(btrack_decision_){
            receive_btrack_port(event,row);
            return;
        }
        if(event.identity.port<=1)receive_aubio_port(event,row,event.identity.port);
        if(event.identity.port==6)receive_aubio_port(event,row,2);
    }
    QJsonObject receiver_report() const {
        QJsonArray rows;
        for(const auto& candidate:receiver_->received())rows.append(phase_candidate_json(candidate));
        const auto scope=btrack_decision_?"BTrack p0/p8 and analysis-window bounded in-process next-target consumer on paced PCM":
            "Aubio p0/p1/p6 bounded in-process next-target consumer on paced PCM";
        QJsonObject result{{"scope",scope},{"owner_node",*receiver_node()},{"target_sample_rate_hz",qint64(paced_target_rate_)},
            {"origin_ns",exact_counter(paced_origin_)},{"origin_available",receiver_->origin_available()},
            {"received_anchors",qint64(receiver_->anchors())},
            {"truncated_candidates",qint64(receiver_->truncated())},{"candidates",rows}};
        if(btrack_decision_){
            result.insert("frame_marker_node",frame_marker_.first);
            result.insert("frame_marker_port",frame_marker_.second);
        }
        return result;
    }
    QJsonObject context_timing_scope() const {
        QJsonArray ports;for(int port=0;port<14;++port)ports.append(port);
        return {{"family","aubio"},{"variant","frequency-content"},{"owner_node",*aubio_context_},
            {"required_ports",ports},{"frame_marker_node",frame_marker_.first},{"frame_marker_port",frame_marker_.second},
            {"unbound_callbacks",qint64(unbound_context_callbacks_)}};
    }
    static bool source_matches_packet(const SourceAcceptanceReceipt& receipt,const Packet& packet,std::uint64_t offered) noexcept {
        const auto& stamp=receipt.acceptance.stamp;
        return receipt.observed_ns && offered && offered<=receipt.observed_ns && stamp.available &&
            stamp.has_sample_interval && stamp.sample_begin>=0 && std::uint64_t(stamp.sample_begin)==packet.begin &&
            stamp.sample_count && stamp.sample_count==packet.count;
    }
    SourceReceipts bound_source_receipts(std::span<const Packet> packets) const {
        SourceReceipts candidates,result;
        for(const auto& receipt:source_receipts_){
            const auto [at,inserted]=candidates.emplace(receipt.acceptance.ingress_ticket,&receipt);
            if(!inserted)at->second=nullptr;
        }
        for(std::size_t i=0;i<packets.size();++i){
            const auto at=candidates.find(packets[i].ticket);
            if(packets[i].ticket && at!=candidates.end() && at->second && source_matches_packet(*at->second,packets[i],offer(i)))
                result.emplace(at->first,at->second);
        }
        return result;
    }
    static bool source_matches_delivery(const SourceAcceptanceReceipt& source,const CommitReceipt& output) noexcept {
        const auto& raw=source.acceptance.stamp;const auto& stamp=output.stamp;
        return output.available && output.status==Status::ok && source.observed_ns<=output.monotonic_ns &&
            source.acceptance.delivery.epoch==output.delivery.epoch &&
            source.acceptance.delivery.graph_revision==output.delivery.graph_revision && raw.epoch==stamp.epoch &&
            raw.graph_revision==stamp.graph_revision && raw.producer_epoch==stamp.producer_epoch &&
            raw.generation==stamp.generation && raw.source_sequence==stamp.source_sequence;
    }
    static QJsonValue trigger_acceptance(const SourceReceipts& receipts,const CommitReceipt& output) {
        const auto at=receipts.find(output.ingress);
        return at!=receipts.end() && source_matches_delivery(*at->second,output)?
            QJsonValue(exact_counter(at->second->observed_ns)):QJsonValue(QJsonValue::Null);
    }
    QJsonObject source_acceptance_report(const SourceReceipts& receipts,std::size_t expected) const {
        QJsonArray rows;
        for(const auto& entry:receipts)rows.append(source_acceptance_json(*entry.second));
        return {{"scope","serialized owner observed after retaining the RAW ticket and before dispatch"},
            {"publication_join_scope","same triggering PCM ticket and source session; not minimum dependency or complete method"},
            {"records",rows},{"known_packets",qint64(receipts.size())},{"missing_or_incompatible_packets",qint64(expected-receipts.size())},
            {"truncated_callbacks",qint64(source_truncated_)}};
    }
    static void audit_delivery(const std::map<std::uint64_t,std::uint64_t>& receipts,const CommitReceipt& delivery,
                               std::size_t& unmatched,std::size_t& reversed) {
        const auto at=receipts.find(delivery.ingress);
        if(at==receipts.end())++unmatched;
        else if(delivery.monotonic_ns<at->second)++reversed;
    }
    std::map<std::uint64_t,std::uint64_t> accepted_offers(std::span<const Packet> packets) const {
        std::map<std::uint64_t,std::uint64_t> result;
        for(std::size_t i=0;i<packets.size();++i)if(packets[i].ticket)result.emplace(packets[i].ticket,offer(i));
        return result;
    }
    QJsonObject report_json(const QJsonArray& deliveries,const QJsonArray& routes,const QJsonArray& scope,
                            std::size_t unmatched,std::size_t reversed,std::size_t accepted,std::size_t packets) const {
        return {{"clock","std::chrono::steady_clock; monotonic nanoseconds"},
            {"ingress_offer_scope","finite PCM feed entry before the first admission attempt; includes offline backpressure"},
            {"endpoint_scope",scope},{"deliveries",deliveries},{"routes",routes},
            {"storage",storage(packets)},
            {"route_scope","actual routed trigger at accepted consumer dispatch; held, state, resource and sink edges are excluded"},
            {"counts",QJsonObject{{"accepted_packets",qint64(accepted)},{"output_callbacks",qint64(seen_)},{"endpoint_excluded",qint64(excluded_)},
                {"no_ingress_ticket",qint64(no_ingress_)},{"no_causal_ticket",qint64(no_causal_)},{"no_producer_ticket",qint64(no_producer_)},
                {"deliveries_retained",deliveries.size()},{"deliveries_truncated",qint64(delivery_truncated_)},
                {"deliveries_unmatched_packet",qint64(unmatched)},{"deliveries_before_offer",qint64(reversed)},
                {"routes_retained",routes.size()},{"routes_truncated",qint64(route_truncated_)},
                {"delivery_capacity",qint64(deliveries_.capacity())},{"route_capacity",qint64(routes_.capacity())}}}};
    }
};
QJsonObject routing_aliases(const domain::NumericProcessingGraph& graph) {
    domain::NumericProcessingGraph converted,lowered;std::vector<domain::RoutingAlias> aliases;
    const auto limits=offline_research_profile({}).admission;QJsonObject result;
    if(!domain::lower_dtype_edges(graph,limits,converted) || !domain::lower_routing_points(converted,limits,lowered,aliases))return result;
    for(const auto& alias:aliases)result.insert(QString::number(alias.node),QJsonObject{{"node",alias.source},{"port",alias.source_port},
        {"resolution","public domain dtype/routing lowering of the actual prepared source definition; no execution"}});
    return result;
}
QJsonObject worker_resources(const ComparisonWorkerStorage& worker,std::size_t count) {
    QJsonArray stacks;
    for(const auto bytes:std::span(worker.stack_reservations).first(count))
        stacks.append(bytes?QJsonValue(qint64(bytes)):QJsonValue::Null);
    return {{"compute_workers",qint64(count)},{"coordinator_computes",false},{"pool_object_bytes",qint64(worker.object_bytes)},
            {"per_worker_reserved_stack_bytes",stacks},{"charged_external_bytes",qint64(worker.charged_bytes)},
            {"stack_high_water_bytes",QJsonValue::Null},{"opaque_platform_thread_bytes",QJsonValue::Null}};
}
const char* phase_name(ReadyTaskEvent event) noexcept {
    switch(event){
    case ReadyTaskEvent::Ready:return "ready";
    case ReadyTaskEvent::Start:return "start";
    case ReadyTaskEvent::Finish:return "finish";
    case ReadyTaskEvent::Commit:return "commit";
    case ReadyTaskEvent::Discard:return "discard";
    case ReadyTaskEvent::FftEnter:return "fft_enter";
    case ReadyTaskEvent::FftExit:return "fft_exit";
    }
    return "unknown";
}
QJsonObject ready_trace_json(const ComparisonReadyTrace& item,const std::optional<ExecutionCapability>& capability,bool analysis_window) {
    const auto& identity=item.identity;
    const auto& stamp=identity.stamp;
    QJsonObject result{{"phase",QString::fromLatin1(phase_name(item.event))},{"node",identity.node},{"port",identity.output_port},
        {"task_ticket",QString::number(qulonglong(identity.ticket))},{"slot_generation",QString::number(qulonglong(identity.slot_generation))},
        {"workspace_id",QString::number(qulonglong(identity.workspace))},
        {"execution_capability_known",capability.has_value()},{"backend_participants",capability?int(capability->backend_participants):0},
        {"workspace_policy",capability && capability->workspace==ExecutionWorkspace::PerInvocation?"per_invocation":"exclusive_node"},
        {"independent_invocations",capability && capability->independent_invocations},
        {"causal_ticket",QString::number(qulonglong(identity.causal_ticket))},
        {"causal_scope",analysis_window?"analysis_window":"ingress"},
        {"causal_frame_sequence",qint64(identity.causal_frame.sequence)},{"causal_frame_ticks",qint64(identity.causal_frame.timestamp_ticks)},
        {"monotonic_nanoseconds",QString::number(qulonglong(item.nanoseconds))},
        {"graph_revision",qint64(identity.delivery_revision)},{"epoch",qint64(identity.delivery_epoch)},
        {"producer_epoch",qint64(stamp.producer_epoch)},{"generation",qint64(stamp.generation)},
        {"sequence",qint64(stamp.sequence)},{"source_sequence",qint64(stamp.source_sequence)},
        {"timestamp_ticks",qint64(stamp.timestamp_ticks)}};
    if(item.worker_tid)result.insert("os_tid",exact_counter(item.worker_tid));
    return result;
}
struct ReadyLifetime {
    std::unique_ptr<ComparisonReadyExecutor> workers;
    std::unique_ptr<RuntimeContext> context;
    ~ReadyLifetime() {
        if(workers)workers->stop();
        context.reset();
    }
};
class Session {
    ComparisonPublicationObserver observer_;
    const full_comparison::Composition& composition_;
    std::shared_ptr<const PreparedGraph> plan_;
    std::unique_ptr<ComparisonCapture> capture_;
    std::unique_ptr<CausalObservation> causal_;
    ReadyLifetime ready_;
    NumericContract source_;
    std::vector<Sample> samples_;
    std::vector<Packet> packets_;
    std::size_t sample_count_=0,packet_count_=0,processed_=0;
    std::uint32_t source_rate_;
    bool sample_overflow_=false;
    bool capacity_=false;
    bool dispatch_timing_=false;
    bool ingress_accepted_=false;
    Status first_status_=Status::ok;
    std::size_t retained_budget_=0;
    ComparisonWorkerStorage worker_storage_;
    ComparisonProcessResources process_resources_=comparison_process_resources();
    quintptr analysis_thread_=reinterpret_cast<quintptr>(QThread::currentThreadId());
    std::set<domain::NodeId> analysis_nodes_,shared_nodes_;
    std::size_t ready_waits_=0;
    std::size_t ready_workers_=0;
    std::size_t result_slots_per_node_=0;
    double elapsed_us_=0,drain_us_=0;
    struct CoordinatorTiming {std::uint64_t calls=0,total_ns=0;};
    CoordinatorTiming submit_timing_,commit_timing_;
    static void output(void* user,const NumericPortFrameView& event) noexcept {
        auto& self=*static_cast<Session*>(user);const auto marker=self.composition_.analysis_frame;
        if(self.causal_)self.causal_->observe(event,*self.ready_.context);
        if(event.direction==domain::PortDirection::Output && event.identity.node==marker.node && event.identity.port==marker.port &&
            event.status==Status::ok && event.frame.stamp.available){
            const auto ingress=self.ready_.context->numeric_publication_ingress(event.publication);
            self.capture_->begin_frame(event.frame.stamp,ingress,event.causal_ticket);
            self.capture_->finish_frame(event.frame.stamp,0);
        }
        self.capture_->observe(event,self.capture_->observation(event.causal_ticket));
        if(self.observer_.output)self.observer_.output(self.observer_.user,event);
    }
    static void history(void* user,const NumericHistoryRowView& event) noexcept {
        const auto observer=static_cast<Session*>(user)->observer_;
        observer.history(observer.user,event);
    }
    static void failed(void* user,const NumericNodeFailure& event) noexcept {
        auto& self=*static_cast<Session*>(user);
        self.capture_->observe_failure(event,*self.ready_.context);
    }
    static void terminal(void* user,const NumericTerminalEvent& event) noexcept {
        if(event.terminal==NumericTerminal::Failed || event.terminal==NumericTerminal::Cancelled ||
           event.terminal==NumericTerminal::Stale)
            static_cast<Session*>(user)->complete_ready(event.status==Status::ok?Status::invalid_argument:event.status);
    }
    static void measured(void* user,const NumericExecutionSample& event) noexcept {
        auto& self=*static_cast<Session*>(user);
        if(!self.capture_)return;
        if(event.causal_ticket)self.capture_->add_kernel_time(event.causal_frame,event.self_nanoseconds);
        if(!event.analysis_frame)self.record(event);
    }
    void record(const NumericExecutionSample& event) noexcept {
        if(sample_count_==samples_.size()){sample_overflow_=true;return;}
        const auto& s=event.stamp;
        const auto frame=analysis_nodes_.contains(event.node)?capture_->observation(event.causal_frame):std::nullopt;
        samples_[sample_count_++]={event.node,s.epoch,s.sequence,s.producer_epoch,s.generation,s.graph_revision,s.source_sequence,
            event.self_nanoseconds,event.inclusive_nanoseconds,s.timestamp_ticks,
            frame?std::uint64_t(*frame):std::numeric_limits<std::uint64_t>::max(),monotonic(nullptr)};
    }
    NumericRuntimeProfile profile(const domain::NumericProcessingGraph& graph) {
        auto result=offline_research_profile(research_fourier_backend(graph));
        require(numeric_operation_add_bytes(result.resources.retained_working_bytes,worker_storage_.charged_bytes),
            "Ready worker reservation exceeds the external admission range");
        if(ready_.workers){
            result.ready_task_executor=ready_.workers.get();
            result.ready_task_slots=ReadyTaskQueue::maximum_slots;
            result.ready_task_workers=ready_workers_;
            if(!capacity_)result.ready_task_trace_fft_node=composition_.frontend.real.node;
        }
        result.monotonic_nanoseconds=capacity_?nullptr:monotonic;result.execution_sample=capacity_?nullptr:measured;result.execution_sample_user=this;
        result.analysis_frame_node=composition_.analysis_frame.node;return result;
    }
    void prepare_workers(const ComparisonArguments& args,std::size_t maximum,std::size_t nodes) {
        if(args.serial_oracle){require(desktop::ComputeWorkers::initialize_current_thread(),"Serial numerical environment initialization failed");return;}
        require(nodes && maximum<=(SIZE_MAX/nodes-64)/6,"Oversized scheduler trace reservation");
        ready_workers_=args.tempogram_workers;
        const auto traces=capacity_?0:std::min(std::size_t(2097152),nodes*(6*maximum+64));
        ready_.workers=std::make_unique<ComparisonReadyExecutor>(args.tempogram_workers,traces,dispatch_timing_,bool(causal_));
        worker_storage_=ready_.workers->storage();
    }
    void prepare(const domain::NumericProcessingGraph& graph,const ComparisonArguments& args,std::size_t maximum,
                 std::optional<std::size_t> method_index) {
        prepare_workers(args,maximum,graph.nodes.size());
        const auto runtime=profile(graph);
        result_slots_per_node_=runtime.result_slots_per_node;
        require(PreparedGraph::prepare_numeric(graph,runtime,plan_,ready_.context)==Status::ok,"FullComparison graph preparation failed");
        if(causal_){
            ready_.context->set_ready_task_route_observer(CausalObservation::routed,causal_.get());
            ready_.context->set_numeric_source_acceptance_observer(CausalObservation::accepted_source,causal_.get());
        }
        require(!ready_.workers || ready_.context->ready_task_queue(),"Prepared graph scheduler is absent");
        const auto source=plan_->port_contract(1,domain::PortDirection::Output,0);
        require(source && std::holds_alternative<NumericContract>(*source),"Missing FullComparison source contract");
        source_=std::get<NumericContract>(*source);
        validate_source(args);
        if(!capacity_){
            capture_=std::make_unique<ComparisonCapture>(composition_,*plan_,args.configuration.frontend,maximum,true,packets_.size(),method_index);
            ready_.context->set_numeric_failure_observer(failed,this);
        }
        require(reserved_bytes(args.configuration.packet_samples)<=retained_budget_,"Known comparison capture/sample/packet reservation exceeds external retained admission budget");
    }
    FrameStamp stamp(std::size_t count) const noexcept {
        FrameStamp result;result.epoch=result.producer_epoch=result.generation=result.graph_revision=1;
        result.sequence=result.source_sequence=packet_count_+1;result.discontinuity=!processed_;
        result.timestamp_ticks=result.sample_begin=std::int64_t(processed_);result.sample_count=count;result.has_sample_interval=true;
        result.stream_id="comparison-native-pcm";return result;
    }
    void validate_source(const ComparisonArguments& args) const {
        require(source_.dtype==DType::Float32 && source_.shape.rank==Rank::Vector && source_.channel_order.size()==1,"Comparison ingress requires mono Float32 PCM");
        require(source_.shape.extents[0].maximum==args.configuration.packet_samples && source_.shape.extents[0].minimum<=1,"Comparison ingress packet contract differs from configured finite feeder");
        require(source_.clock.sample_rate==source_rate_ && source_.clock.tick_seconds==Ratio{1,source_rate_},"Comparison ingress clock differs from native sample counter");
    }
    void reserve_storage(const domain::NumericProcessingGraph& graph,const ComparisonArguments& args,std::size_t maximum,std::size_t maximum_packets) {
        const auto method_index=capture_method(composition_,args);
        retained_budget_=offline_research_profile({}).resources.retained_working_bytes;
        const auto count=capacity_?0:operation_sample_capacity(graph.nodes.size(),maximum);
        allocate_recorders(graph,args,maximum,maximum_packets,count);
        analysis_nodes_=descendants(graph,composition_.analysis_frame.node);analysis_nodes_.erase(composition_.analysis_frame.node);
        shared_nodes_=shared_nodes(composition_.frontend);prepare(graph,args,maximum,method_index);
    }
    static std::size_t operation_sample_capacity(std::size_t nodes,std::size_t maximum) noexcept {
        constexpr std::size_t limit=2097152;
        const auto windows=2*std::min(maximum,(limit-10)/2)+10;
        return capped_product(limit,nodes,windows);
    }
    void allocate_recorders(const domain::NumericProcessingGraph& graph,const ComparisonArguments& args,std::size_t maximum,
                            std::size_t maximum_packets,std::size_t count) {
        auto remaining=retained_budget_;
        charge_material(remaining,maximum_packets,sizeof(Packet));
        charge_material(remaining,count,sizeof(Sample));
        charge_material(remaining,args.configuration.packet_samples,sizeof(float));
        if(args.causal_metrics){
            auto plan=CausalObservation::admit(composition_,graph,args,maximum,maximum_packets,remaining);
            causal_=std::make_unique<CausalObservation>(std::move(plan));
        }
        samples_.resize(count);packets_.resize(maximum_packets);
    }
    NumericRuntimeCallbacks callbacks() noexcept {
        return {capture_?output:nullptr,nullptr,observer_.history?history:nullptr,this,terminal};
    }
    auto measure_dispatch(CoordinatorTiming& cost,auto&& dispatch) noexcept {
        if(!dispatch_timing_)return dispatch();
        const auto started=monotonic(nullptr);
        auto result=dispatch();
        cost.total_ns+=monotonic(nullptr)-started;
        ++cost.calls;
        return result;
    }
    Status commit_ready() noexcept {
        return measure_dispatch(commit_timing_,[&]{return plan_->commit_ready_tasks(*ready_.context,{1,1},callbacks());});
    }
    void frontier(std::size_t samples) noexcept {
        if(capture_)capture_->set_frontier(double(samples)/source_rate_);
    }
    bool wait_after(std::uint64_t prior,std::chrono::steady_clock::time_point deadline) noexcept {
        ++ready_waits_;
        return ready_.workers->wait_after(prior,deadline);
    }
    Status complete_ready(Status status) noexcept {
        if(status!=Status::ok && first_status_==Status::ok)first_status_=status;
        return status;
    }
    NumericSubmission submit(const DataFrameView& input) noexcept {
        return measure_dispatch(submit_timing_,[&]{return plan_->submit_numeric_ports(1,0,input,*ready_.context,{1,1},callbacks());});
    }
    NumericSubmission feed_ready(const DataFrameView& input,std::size_t count) noexcept {
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        for(;;){
            const auto prior=ready_.workers->completions();
            const auto pending=commit_ready();
            complete_ready(pending);
            frontier(processed_+count);
            const auto submission=submit(input);
            if(submission.admission!=NumericAdmission::NotAccepted)return submission;
            frontier(processed_);
            if(ready_.context->has_ready_completions())continue;
            if(!wait_after(prior,deadline))return submission;
        }
    }
public:
    Session(const full_comparison::Composition& composition,const domain::NumericProcessingGraph& graph,
             const ComparisonArguments& args,std::size_t maximum,std::size_t maximum_packets,
             ComparisonPublicationObserver observer):observer_(observer),composition_(composition),
        source_rate_(args.configuration.source_rate),capacity_(args.capacity),dispatch_timing_(args.dispatch_timing) {
        reserve_storage(graph,args,maximum,maximum_packets);
    }
    Status feed(std::span<const float> backing,std::size_t count) noexcept {
        ingress_accepted_=false;
        if(packet_count_==packets_.size()){first_status_=Status::buffer_too_small;return first_status_;}
        const PlaneLayout plane{0,{sizeof(float),0}};
        const NumericView view{&source_,std::as_bytes(backing),{&plane,1},{count,1}};
        const auto started=monotonic(nullptr);
        const DataFrameView input{stamp(count),view};
        if(!ready_.workers)frontier(processed_+count);
        const auto submission=ready_.workers?feed_ready(input,count):submit(input);
        const auto elapsed=double(monotonic(nullptr)-started)/1000.;
        accept_packet(submission,elapsed,count,started);
        return submission.status;
    }
    Status service_release(std::chrono::steady_clock::time_point deadline) noexcept {
        if(ready_.workers)while(ready_.context->has_pending_tasks() && std::chrono::steady_clock::now()<deadline){
            const auto prior=ready_.workers->completions();
            const auto status=commit_ready();
            if(status!=Status::ok)return complete_ready(status);
            if(!ready_.context->has_pending_tasks())break;
            if(!ready_.context->has_ready_completions() && !wait_after(prior,deadline))break;
        }
        return Status::ok;
    }
    Status drain_queue() noexcept {
        if(!ready_.workers)return first_status_;
        frontier(processed_);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(30);
        while(ready_.context->has_pending_tasks()){
            const auto prior=ready_.workers->completions();
            const auto status=commit_ready();
            complete_ready(status);
            if(!ready_.context->has_pending_tasks())return first_status_;
            if(ready_.context->has_ready_completions())continue;
            if(!wait_after(prior,deadline))return complete_ready(Status::would_block);
        }
        return first_status_;
    }
    Status drain() noexcept {
        const auto started=monotonic(nullptr);
        const auto status=drain_queue();
        drain_us_=double(monotonic(nullptr)-started)/1000.;
        return status;
    }
    void measured_elapsed(std::uint64_t elapsed) noexcept {elapsed_us_=double(elapsed)/1000.;}
    void accept_packet(const NumericSubmission& submission,double elapsed,std::size_t count,std::uint64_t offer_ns) noexcept {
        ingress_accepted_=submission.admission==NumericAdmission::Accepted;
        complete_ready(submission.status);
        const auto ticket=ingress_accepted_?submission.ticket:0;
        if(causal_)causal_->record_offer(packet_count_,offer_ns);
        packets_[packet_count_++]={elapsed,processed_,count,ticket};
        if(ingress_accepted_)processed_+=count;
    }
    bool ingress_accepted() const noexcept {return ingress_accepted_;}
    bool complete() const noexcept {return first_status_==Status::ok && !sample_overflow_ && !errors() &&
        ready_complete() && (capture_?capture_->complete():processed_>0);}
    bool ready_complete() const noexcept {
        return !ready_.workers || (!ready_.context->has_pending_tasks() && !ready_.workers->overflow() && dispatch_observation_complete());
    }
    bool dispatch_observation_complete() const noexcept {
        if(!dispatch_timing_)return true;
        const auto sample=ready_.workers->dispatch_timing();
        return sample.ready && sample.ready==sample.started && sample.started==sample.finished && !sample.running &&
                !sample.discarded_before_start && !sample.unmatched && sample.peak_running<=ready_workers_;
    }
    std::size_t processed() const noexcept {return processed_;}
    std::size_t frames() const noexcept {
        if(capture_)return capture_->frames();
        const auto stats=plan_->node_stats(composition_.frontend.real.node,*ready_.context);return stats?std::size_t(stats->calls):0;
    }
    std::uint64_t errors() const noexcept {
        struct ErrorCount {const PreparedGraph& plan;const RuntimeContext& context;std::uint64_t total=0;};
        ErrorCount count{*plan_,*ready_.context};
        plan_->inspect_numeric_stages([](void* raw,const NumericPreparedStage& stage) noexcept {
            auto& count=*static_cast<ErrorCount*>(raw);
            if(const auto stats=count.plan.node_stats(stage.node,count.context))count.total+=stats->errors;
        },&count);
        return count.total;
    }
    std::size_t reserved_bytes(std::size_t packet_size) const noexcept {
        return samples_.capacity()*sizeof(Sample)+packets_.capacity()*sizeof(Packet)+packet_size*sizeof(float)+
            (capture_?capture_->reserved_bytes():0)+(causal_?causal_->reserved_bytes():0);
    }
    QJsonArray timings() const {
        auto result=capture_->frame_timings();
        Charges charges;
        for(std::size_t i=0;i<sample_count_;++i){const auto& sample=samples_[i];
            if(sample.frame==std::numeric_limits<std::uint64_t>::max() || !sample.epoch)continue;
            auto& charge=charges[{sample.epoch,sample.frame,sample.node}];charge.self+=sample.self;++charge.invocations;}
        for(const auto& [key,charge]:charges){const auto [epoch,frame,node]=key;
            result.append(QJsonObject{{"epoch",qint64(epoch)},{"sequence",qint64(frame)},{"stage_id",QString("node/%1").arg(node)},
                {"scope",shared_nodes_.contains(node)?"shared_frontend":"graph"},{"kind","self"},
                {"cost_us",double(charge.self)/1000.},{"physical_invocations",qint64(charge.invocations)}});}
        return result;
    }
    QJsonArray invocations() const {
        QJsonArray result;for(std::size_t i=0;i<sample_count_;++i)result.append(sample_json(samples_[i],i));return result;
    }
    QJsonArray ready_trace() const {
        QJsonArray result;
        if(ready_.workers)for(const auto& item:ready_.workers->events())result.append(ready_trace_json(item,plan_->node_execution_capability(item.identity.node),analysis_nodes_.contains(item.identity.node)));
        return result;
    }
    QJsonArray packet_timings() const {
        QJsonArray result;
        for(std::size_t i=0;i<packet_count_;++i){const auto& p=packets_[i];QJsonObject packet{{"epoch",1},{"packet_sequence",qint64(i+1)},
            {"sample_begin",qint64(p.begin)},{"sample_count",qint64(p.count)},{"accepted_sample_count",qint64(p.ticket?p.count:0)},
            {"t_available_s",double(p.begin+(p.ticket?p.count:0))/source_rate_},{"attempted_sample_end_s",double(p.begin+p.count)/source_rate_},
            {"ingress_accepted",bool(p.ticket)},{"ingress_ticket",p.ticket?QJsonValue(QString::number(qulonglong(p.ticket))):QJsonValue::Null},
            {"elapsed_us",p.elapsed_us},{"scope","entire PCM ingress call"}};
            append_packet_receipts(packet,p,i);
            result.append(packet);
        }
        return result;
    }
    void append_packet_receipts(QJsonObject& report,const Packet& packet,std::size_t index) const {
        if(causal_)report.insert("ingress_offer_monotonic_nanoseconds",exact_counter(causal_->offer(index)));
        if(!capture_)return;
        const auto failure=capture_->packet_failure(packet.ticket);
        if(!failure.isEmpty())report.insert("execution_error",failure);
    }
    void begin_causal_observation(std::uint64_t timestamp) noexcept {
        if(!causal_)return;
        causal_->coordinator.begin(comparison_os_thread_id(),timestamp);
        causal_->start_receiver(timestamp,composition_.configuration.frontend.sample_rate);
    }
    void end_causal_observation(std::uint64_t timestamp) noexcept {
        if(!causal_)return;
        causal_->coordinator.finish(timestamp);
        if(!ready_.context->has_pending_tasks()){
            causal_->coordinator.stack.end();
            if(ready_.workers)ready_.workers->sample_stacks_after_drain();
        }
    }
    static QJsonValue cpu_sample(std::optional<std::uint64_t> value) {
        return value?QJsonValue(exact_counter(*value)):QJsonValue(QJsonValue::Null);
    }
    void insert_process_cpu(QJsonObject& threads) const {
        const auto start=process_resources_.cpu_first_ns,end=process_resources_.cpu_last_ns;
        threads.insert("process_cpu_first_ns",cpu_sample(start));
        threads.insert("process_cpu_last_ns",cpu_sample(end));
        threads.insert("process_cpu_delta_ns",start && end && *end>=*start?cpu_sample(*end-*start):QJsonValue(QJsonValue::Null));
    }
    void memory_before_process() noexcept {process_resources_.before_process=comparison_process_memory();}
    void cpu_before_process() noexcept {process_resources_.cpu_first_ns=comparison_process_cpu_ns();}
    void cpu_after_process() noexcept {process_resources_.cpu_last_ns=comparison_process_cpu_ns();}
    void memory_after_process() noexcept {process_resources_.after_eof_drain_before_report=comparison_process_memory();}
    QJsonObject process_resources() const {return process_resources_.report();}
    void insert_causal_observation(QJsonObject& result,bool process_owner) const {
        if(!causal_)return;
        result.insert("causal_observation",causal_->report(std::span(packets_).first(packet_count_)));
        if(!process_owner)return;
        auto threads=ready_.workers?ready_.workers->thread_observation(causal_->coordinator):QJsonObject{
            {"coordinator",causal_->coordinator.report("serial_compute_owner")},{"workers",QJsonArray{}},
            {"requested_workers",0},{"unmatched_worker_events",0}};
        threads.insert("coordinator_boundary","processing entry and exit, including ingress waits and EOF drain");
        threads.insert("worker_boundary","first Start through last Finish on each actual worker, including intervening thread overhead and idle wall time");
        insert_process_cpu(threads);
        result.insert("thread_observation",threads);
    }
    QJsonObject packet_distribution() const {
        std::vector<double> costs;costs.reserve(packet_count_);
        for(std::size_t i=0;i<packet_count_;++i)costs.push_back(packets_[i].elapsed_us);
        return comparison_distribution(costs);
    }
    QJsonObject resources() const {
        const auto admission=plan_->numeric_admission();const auto memory=plan_->memory_requirements();
        QJsonObject result{{"state_bytes",qint64(memory.state_bytes)},{"buffer_bytes",qint64(memory.buffer_bytes)},
            {"scratch_bytes",qint64(memory.scratch_bytes)},
            {"per_buffer_coverage","explicit runtime storage only; aliases deduplicated; opaque kernels/backends/container allocator overhead are excluded"},
            {"opaque_kernel_backend_bytes",QJsonValue::Null},{"allocator_overhead_bytes",QJsonValue::Null},
            {"stack_high_water_bytes",QJsonValue::Null},{"stack_high_water_reason","unsupported; admission.stack_bytes is a conservative bound, not a measured high-water mark"},
            {"serialization_peak_bytes",QJsonValue::Null},{"pinned_consumer_peak_bytes",QJsonValue::Null},
            {"transient_coverage","serialization temporaries and pinned consumer peaks are not fully inspected"}};
        result.insert("external_retained_admission_bytes",qint64(retained_budget_+worker_storage_.charged_bytes));
        result.insert("compute_executor",worker_resources(worker_storage_,ready_workers_));
        result.insert("generic_scope","all prepared graph operations through Core scheduler");
        result.insert("known_external_vector_reservation_bytes",qint64(reserved_bytes(composition_.configuration.packet_samples)));
        if(admission){const auto& r=admission->resources;result.insert("admission",QJsonObject{{"plan_bytes",qint64(r.plan_bytes)},
            {"payload_bytes",qint64(r.payload_bytes)},{"scratch_bytes",qint64(r.scratch_bytes)},
            {"stack_bytes",qint64(r.stack_bytes)},{"peak_bytes",qint64(admission->peak_bytes)}});}
        return result;
    }
    QJsonObject scheduler_receipt() const {
        const auto d=ready_.context->scheduler_diagnostics();
        return {{"accepted",qint64(d.accepted)},{"terminal",qint64(d.terminal)},{"retryable_refusals",qint64(d.not_accepted)},
            {"rejected",qint64(d.rejected)},{"failed",qint64(d.failed)},{"cancelled",qint64(d.cancelled)},
            {"stale",qint64(d.stale)},{"dropped_packets",qint64(d.dropped_packets)},{"dropped_samples",qint64(d.dropped_samples)},
            {"active_ingress",qint64(d.active_ingress)},{"active_tasks",qint64(d.active_tasks)},
            {"peak_ingress",qint64(d.peak_ingress)},{"ingress_capacity",qint64(d.ingress_capacity)},
            {"peak_tasks",qint64(d.peak_tasks)},{"task_capacity",qint64(d.task_capacity)},
            {"active_output_leases",qint64(d.active_output_leases)},
            {"peak_output_leases",qint64(d.peak_output_leases)},{"output_lease_capacity",qint64(d.output_lease_capacity)},
            {"result_slots_per_node",qint64(result_slots_per_node_)},{"active_result_records",qint64(d.active_result_records)},
            {"peak_result_records",qint64(d.peak_result_records)},{"result_record_capacity",qint64(d.result_record_capacity)},
            {"peak_ready",qint64(d.peak_ready)},{"ready_capacity",qint64(d.ready_capacity)},
            {"prepared_reserved_bytes",qint64(d.prepared_reserved_bytes)}};
    }
    QJsonValue dispatch_observation() const {
        if(!dispatch_timing_)return QJsonValue::Null;
        const auto d=ready_.workers->dispatch_timing();
        return QJsonObject{{"clock","steady_clock elapsed nanoseconds"},
            {"submit_calls",qint64(submit_timing_.calls)},{"submit_elapsed_ns",qint64(submit_timing_.total_ns)},
            {"commit_calls",qint64(commit_timing_.calls)},{"commit_elapsed_ns",qint64(commit_timing_.total_ns)},
            {"ready",qint64(d.ready)},{"started",qint64(d.started)},{"finished",qint64(d.finished)},
            {"discarded_before_start",qint64(d.discarded_before_start)},{"unmatched",qint64(d.unmatched)},
            {"ready_to_start_total_ns",qint64(d.ready_to_start_total_ns)},
            {"ready_to_start_maximum_ns",qint64(d.ready_to_start_maximum_ns)},
            {"peak_started_not_finished",qint64(d.peak_running)}};
    }
    QJsonArray stage_ledger() const {
        QJsonArray result;const auto* graph=plan_->numeric_definition();
        if(!graph)return result;
        const auto consumers=comparison_consumers(*graph,composition_),aliases=routing_aliases(*graph);
        for(const auto& node:graph->nodes){
            const auto id=QString::number(node.id);
            result.append(stage_row(node.id,node.kind,plan_->node_execution_capability(node.id).has_value(),
                consumers.value(id).toObject(),aliases.value(id)));
        }
        append_lowered_stages(*graph,result);
        return result;
    }
    void append_lowered_stages(const domain::NumericProcessingGraph& graph,QJsonArray& result) const {
        struct Ledger {const Session& session;const domain::NumericProcessingGraph& graph;QJsonArray& rows;};
        Ledger output{*this,graph,result};
        plan_->inspect_numeric_stages([](void* raw,const NumericPreparedStage& stage){
            auto& ledger=*static_cast<Ledger*>(raw);
            if(std::ranges::find(ledger.graph.nodes,stage.node,&domain::ConfiguredProcessingNode::id)!=ledger.graph.nodes.end())return;
            auto row=ledger.session.stage_row(stage.node,stage.kind,true,{},{});
            row.insert("origin",QString::fromLatin1(stage.origin.data(),qsizetype(stage.origin.size())));
            if(stage.metadata_output)row.insert("metadata_output",QJsonObject{{"node",stage.metadata_output->node},{"port",stage.metadata_output->port}});
            ledger.rows.append(row);
        },&output);
    }
    QJsonObject stage_row(domain::NodeId node,std::string_view kind,bool prepared,QJsonObject stage,const QJsonValue& alias) const {
        const auto stats=plan_->node_stats(node,*ready_.context);
        const auto routing_alias=kind=="Reroute" && !prepared;
        stage.insert("node",node);stage.insert("kind",QString::fromUtf8(kind.data(),qsizetype(kind.size())));stage.insert("prepared_physical_stage",prepared);
        stage.insert("physical_operation",prepared);stage.insert("logical_routing_alias",routing_alias);
        if(routing_alias)stage.insert("logical_alias_target",alias.isUndefined()?QJsonValue::Null:alias);
        if(node==composition_.frontend.real.node)stage.insert("backend",backends().value("pcm_rfft"));
        if(stats)stage.insert("measured",QJsonObject{{"calls",qint64(stats->calls)},{"produced",qint64(stats->produced)},
            {"errors",qint64(stats->errors)},{"self_nanoseconds",capacity_?QJsonValue::Null:QJsonValue(qint64(stats->self_nanoseconds))},
            {"maximum_self_nanoseconds",capacity_?QJsonValue::Null:QJsonValue(qint64(stats->max_self_nanoseconds))}});
        return stage;
    }
    QJsonObject telemetry() const {
        auto result=capture_?capture_->telemetry():QJsonObject{{"analysis_frames",qint64(frames())},
            {"frame_cpu_us",QJsonValue::Null},{"frame_cpu_reason","per-operation/frame timing disabled in compute-capacity mode"}};
        result.insert("packet_elapsed_us",packet_distribution());
        result.insert("operation_samples",qint64(sample_count_));result.insert("operation_capture_overflow",sample_overflow_);
        result.insert("node_errors",qint64(errors()));
        result.insert("execution_context",QJsonObject{{"process_id",qint64(QCoreApplication::applicationPid())},
            {"analysis_thread_id",QString::number(qulonglong(analysis_thread_))},
            {"thread_id_provider","QThread::currentThreadId; platform identifier captured on the synchronous Session/feed owner"}});
        result.insert("shared_pcm_rfft_node",composition_.frontend.real.node);
        result.insert("ready_task_node",QJsonValue::Null);
        result.insert("compute_workers",qint64(ready_workers_));
        result.insert("coordinator_computes",!ready_.workers);
        result.insert("ready_task_waits",qint64(ready_waits_));
        result.insert("ready_task_eof_drain_us",drain_us_);
        result.insert("processing_elapsed_us",elapsed_us_);
        result.insert("dropped_ready_task_packets",qint64(ready_.context->dropped_ready_task_packets()));
        result.insert("failed_ready_task_commits",qint64(ready_.context->failed_ready_task_commits()));
        result.insert("physical_stage_ledger",stage_ledger());
        result.insert("frame_cpu_scope",capacity_?"not collected in compute-capacity mode":"legacy frame_cpu_us field: sum of causal-window descendant kernel elapsed wall intervals; overlapping intervals and preemption included; not CPU counters or graph wall latency; upstream source/window assembly reported separately");
        result.insert("packet_elapsed_scope","entire PreparedGraph PCM ingress including serialized commits and offline backpressure waits before acceptance");return result;
    }
    QJsonArray streams(const ComparisonArguments& args) const {return capture_?capture_->streams(args.family,args.variant):QJsonArray{};}
    QJsonArray buffers() const {return comparison_prepared_buffers(*plan_,*ready_.context);}
    QJsonObject backends() const {
        const auto* graph=plan_->numeric_definition();return graph?comparison_backends(*graph,composition_):QJsonObject{};
    }
};
QByteArray encoded(const domain::NumericProcessingGraph& graph) {
    QByteArray result;require(bool(desktop::encode_numeric_graph(graph,result)),"Cannot encode FullComparison graph");return result;
}
QJsonObject measurement(const ComparisonArguments& args,const ComparisonInput& input,const Session& session,const QByteArray& graph) {
    const auto configuration=comparison_configuration(args);
    auto profile=comparison_profile(args,session.backends());
    profile.insert("controlled_overlap",false);
    if(args.causal_metrics)profile.insert("causal_metrics",true);
    if(args.aubio_context_timing)profile.insert("aubio_context_timing",true);
    if(args.capture_selected)profile.insert("stream_capture",QJsonObject{{"scope","selected_method"},
        {"family",args.family},{"variant",args.variant},{"method_failure_attribution","recorded_method_only"}});
    const auto identity=QCryptographicHash::hash(graph+QJsonDocument(configuration).toJson(QJsonDocument::Compact)+
        QJsonDocument(profile).toJson(QJsonDocument::Compact),QCryptographicHash::Sha256).toHex();
    return {{"schema","rhythm-measurements.v1"},{"run_id",QString::fromLatin1(identity)+"/"+args.track_id},
        {"track_id",args.track_id},{"input_sha256",QString::fromLatin1(input.hash())},
        {"input_sha256_basis",input.synthetic()?"little endian Float32 mono generated PCM":"original WAV file bytes"},
        {"configuration_id",QString::fromLatin1(identity)},{"configuration",configuration},{"profile",profile},
        {"processing_graph_sha256",QString::fromLatin1(QCryptographicHash::hash(graph,QCryptographicHash::Sha256).toHex())},
        {"processed_extents",QJsonArray{QJsonObject{{"epoch",1},{"start_s",0.},{"end_s",double(session.processed())/input.sample_rate()},
            {"intended_end_s",double(input.intended_length())/input.sample_rate()}}}},
        {"streams",session.streams(args)},{"timings",session.timings()},{"operation_invocations",session.invocations()},{"prepared_buffers",session.buffers()},
        {"packet_timings",session.packet_timings()},{"ready_task_trace",session.ready_trace()},
        {"controlled_overlap",QJsonValue::Null},
        {"resources",session.resources()},{"process_resources",session.process_resources()},{"telemetry",session.telemetry()},{"complete",session.complete()}};
}
QJsonObject capacity_report(const ComparisonArguments& args,const ComparisonInput& input,const Session& session,const QByteArray& graph) {
    return {{"schema","rhythm-capacity.v1"},{"track_id",args.track_id},{"input_sha256",QString::fromLatin1(input.hash())},
        {"configuration",comparison_configuration(args)},{"profile",comparison_profile(args,session.backends())},
        {"processing_graph_sha256",QString::fromLatin1(QCryptographicHash::hash(graph,QCryptographicHash::Sha256).toHex())},
        {"processed_extents",QJsonArray{QJsonObject{{"epoch",1},{"start_s",0.},{"end_s",double(session.processed())/input.sample_rate()},
            {"intended_end_s",double(input.intended_length())/input.sample_rate()}}}},
        {"packet_timings",session.packet_timings()},{"resources",session.resources()},{"process_resources",session.process_resources()},{"prepared_buffers",session.buffers()},
        {"telemetry",session.telemetry()},{"complete",session.complete()},
        {"scheduler",session.scheduler_receipt()},{"dispatch_observation",session.dispatch_observation()},
        {"observation_policy","output collection and per-operation clocks disabled; every graph method still computes; no quality observations"}};
}
struct FeedTarget {
    Session& session;
    Status status=Status::ok;
    void remember(Status next) noexcept {if(status==Status::ok)status=next;}
    bool complete(std::uint64_t samples) const noexcept {
        return status==Status::ok && session.processed()==samples && session.complete();
    }
};
bool offer(std::span<FeedTarget> targets,std::span<const float> packet,std::size_t count) {
    bool accepted=true;
    for(auto& target:targets){
        const auto status=target.session.feed(packet,count);
        if(target.session.ingress_accepted())target.remember(status);
        else{
            target.status=status==Status::ok?Status::invalid_argument:status;
            accepted=false;
        }
    }
    return accepted;
}
Status release(FeedTarget& target,std::uint64_t origin,std::size_t count) noexcept {
    const auto due=desktop::pcm_clock_nanoseconds(origin,target.session.processed()+count,48000,desktop::PcmTimeBound::Upper);
    if(!due || *due>INT64_MAX)return Status::invalid_argument;
    const auto deadline=std::chrono::time_point<std::chrono::steady_clock,std::chrono::nanoseconds>(
        std::chrono::nanoseconds(std::int64_t(*due)));
    const auto clock_deadline=std::chrono::ceil<std::chrono::steady_clock::duration>(deadline);
    const auto status=target.session.service_release(clock_deadline);
    if(status!=Status::ok)return status;
    const bool released=comparison_aubio::await_pcm_release(*due,[]{return monotonic(nullptr);},
        [clock_deadline]{std::this_thread::sleep_until(clock_deadline);});
    return released?Status::ok:Status::invalid_argument;
}
bool release_for_offer(FeedTarget& target,std::optional<std::uint64_t> origin,std::size_t count) noexcept {
    if(!origin)return true;
    const auto status=release(target,*origin,count);
    if(status==Status::ok)return true;
    target.remember(status);
    return false;
}
void process(std::span<FeedTarget> targets,ComparisonInput& input,std::size_t packet_size,std::optional<std::uint64_t> origin) {
    std::vector<float> packet(packet_size);
    for(std::size_t count=input.read(packet);count;count=input.read(packet)){
        if(!release_for_offer(targets.front(),origin,count))break;
        if(offer(targets,packet,count))continue;
        if(targets.size()==1)return;
        break;
    }
    for(auto& target:targets)target.remember(target.session.drain());
}
full_comparison::Config configuration(const QCommandLineParser& parser) {
    full_comparison::Config result;auto& p=result.frontend;
    result.aubio_btrack_pair=parser.isSet("comparison-aubio-btrack-pair");
    if(parser.isSet("comparison-aubio-acf-every-window"))result.aubio_acf=full_comparison::AubioAcfArm::EveryWindow;
    p.sample_rate=discrete(parser,"analysis-fs",192000);p.fft_size=discrete(parser,"analysis-fft",32768);
    const auto hop=double(p.sample_rate)/positive(parser,"analysis-rate",1000);
    require(parser.isSet("analysis-hop") || std::abs(hop-std::round(hop))<1e-9,"Analysis rate requires an integral hop; use explicit --analysis-hop");
    p.hop_samples=parser.isSet("analysis-hop")?discrete(parser,"analysis-hop",32768):checked_count(std::round(hop),32768);
    p.grid_refresh_seconds=positive(parser,"grid-refresh",120);result.packet_samples=discrete(parser,"packet-samples",4096);return result;
}
void measured_process(std::span<FeedTarget> targets,ComparisonInput& input,std::size_t packet_size,bool paced=false) {
    auto& owner=targets.front().session;
    owner.memory_before_process();
    const auto started=monotonic(nullptr);
    owner.begin_causal_observation(started);
    owner.cpu_before_process();
    process(targets,input,packet_size,paced?std::optional{started}:std::nullopt);
    owner.cpu_after_process();
    const auto finished=monotonic(nullptr);
    owner.end_causal_observation(finished);
    owner.memory_after_process();
    for(auto& target:targets)target.session.measured_elapsed(finished-started);
}
std::size_t analysis_capacity(const ComparisonArguments& args,const ComparisonInput& input) {
    const auto& profile=args.configuration.frontend;
    return std::size_t(std::ceil(double(input.length())*profile.sample_rate/input.sample_rate()/profile.hop_samples))+16;
}
struct SplitExecution {unsigned session_index;bool session_complete,complete;};
void describe_split(QJsonObject& report,const ComparisonArguments& args,const FeedTarget& target,SplitExecution split) {
    const bool owner=split.session_index==0;
    report.insert("input_feeder",QJsonObject{{"session_index",int(split.session_index)},{"sessions",2},
        {"session_complete",split.session_complete},
        {"shared_input_packet_bytes",owner?QJsonValue(qint64(args.configuration.packet_samples*sizeof(float))):QJsonValue(QJsonValue::Null)},
        {"process_resource_session_index",0}});
    report.insert("complete",split.complete);
    auto resources=report.value("resources").toObject();
    resources.insert("known_external_vector_reservation_bytes",qint64(target.session.reserved_bytes(0)));
    report.insert("resources",resources);
    auto process_resources=report.value("process_resources").toObject();
    process_resources.insert("scope","one process from shared input entry through both session drains");
    report.insert("process_resources",owner?QJsonValue(process_resources):QJsonValue(QJsonValue::Null));
}
void save_execution(const ComparisonArguments& args,const ComparisonInput& input,const full_comparison::Composition& composition,
                    const domain::NumericProcessingGraph& graph,const FeedTarget& target,std::optional<SplitExecution> split={}) {
    const auto bytes=encoded(graph);
    auto report=args.capacity?capacity_report(args,input,target.session,bytes):measurement(args,input,target.session,bytes);
    target.session.insert_causal_observation(report,!split || split->session_index==0);
    if(split)describe_split(report,args,target,*split);
    report.insert("processing_status",int(target.status));
    report.insert("catalog",comparison_catalog(composition));save_comparison_artifacts(args,graph,report);
    qInfo().noquote()<<QJsonDocument(target.session.telemetry()).toJson(QJsonDocument::Compact);
}
int execute(const ComparisonArguments& args,ComparisonInput& input,full_comparison::Composition& composition,
            ComparisonPublicationObserver observer={}) {
    require(!paced_receiver(args) || input.sample_rate()==48000,"Paced beat reception requires a 48 kHz decoded file");
    const auto graph=composition.graph.finish();const auto size=args.configuration.packet_samples;
    Session session(composition,graph,args,analysis_capacity(args,input),std::size_t(input.length()/size)+1,observer);
    FeedTarget target{session};
    measured_process({&target,1},input,size,paced_receiver(args));
    save_execution(args,input,composition,graph,target);
    return target.status==Status::ok && session.complete()?0:3;
}
ComparisonArguments lane_arguments(const ComparisonArguments& common,const ComparisonLane& lane) {
    auto args=common;args.configuration=lane.composition.configuration;
    args.output=lane.output;validate(args);
    return args;
}
void validate_split(const ComparisonArguments& first,const ComparisonArguments& second) {
    const auto a=QDir::cleanPath(QFileInfo(first.output).absoluteFilePath());
    const auto b=QDir::cleanPath(QFileInfo(second.output).absoluteFilePath());
#ifdef _WIN32
    constexpr auto path_case=Qt::CaseInsensitive;
#else
    constexpr auto path_case=Qt::CaseSensitive;
#endif
    require(QString::compare(a,b,path_case)!=0 && !a.startsWith(b+"/",path_case) && !b.startsWith(a+"/",path_case),
        "Split comparison requires distinct output directories");
    const auto& x=first.configuration;const auto& y=second.configuration;
    require(x.source_rate==y.source_rate && x.packet_samples==y.packet_samples &&
        x.frontend.sample_rate==y.frontend.sample_rate && x.frontend.fft_size==y.frontend.fft_size &&
        x.frontend.hop_samples==y.frontend.hop_samples && x.frontend.window_function==y.frontend.window_function &&
        x.frontend.periodic==y.frontend.periodic && x.frontend.grid_refresh_seconds==y.frontend.grid_refresh_seconds,
        "Split comparison requires the same source, packet, and frontend geometry");
}
}

namespace {
void add_frontend_options(QCommandLineParser& parser) {
    parser.addOption({"analysis-rate","Requested analysis Hz (must divide analysis Fs unless --analysis-hop is given)","Hz","60"});
    parser.addOption({"analysis-fs","Shared analysis sample rate","Hz","36000"});
    parser.addOption({"analysis-hop","Explicit shared analysis hop in samples","samples"});
    parser.addOption({"analysis-fft","Shared analysis FFT/window size","samples","4096"});
    parser.addOption({"grid-refresh","Physical snapshot refresh period","seconds","0.2"});
}
}
void add_comparison_options(QCommandLineParser& parser) {
    parser.addOption({"full-comparison","Run every classical family on one shared PCM frontend and export actual measurements"});
    parser.addOption({"comparison-aubio-btrack-pair","Run Aubio frequency content and BTrack positive complex difference with the shared PCM frontend and compact observer"});
    parser.addOption({"comparison-aubio-acf-every-window","Use external per-window Aubio autocorrelation in the Aubio/BTrack pair"});
    parser.addOption({"comparison-catalog","Print the complete typed common-method catalog without processing input"});
    parser.addOption({"comparison-capacity","Measure complete packet CPU capacity with all methods active and per-operation/output collection disabled"});
    parser.addOption({"comparison-dispatch-timing","Collect bounded dispatcher and ready-to-start timing in worker-mode comparison capacity"});
    parser.addOption({"comparison-causal-metrics","Collect bounded PCM-to-output and actual participant CPU observations in instrumented comparison"});
    parser.addOption({"comparison-aubio-context-timing","Retain all fourteen Aubio context callbacks with causal metrics"});
    parser.addOption({"comparison-paced-aubio-receiver","Observe a bounded Aubio next-beat receiver on paced 48 kHz file input"});
    parser.addOption({"comparison-paced-btrack-receiver","Observe a bounded BTrack next-beat receiver on paced 48 kHz file input"});
    parser.addOption({"comparison-config","Strict versioned configuration for common method controls","path"});
    parser.addOption({"comparison-threads","Legacy total DSP threads including coordinator:1 selects serial oracle;2..16 reserve N-1 compute workers","count"});
    parser.addOption({"comparison-workers","Compute workers excluding coordinator (1..16)","count","4"});
    parser.addOption({"comparison-serial","Use the synchronous serial oracle"});
    parser.addOption({"comparison-family","Mark one family selected; every catalog member continues executing","family"});
    parser.addOption({"comparison-variant","Mark one variant selected; every catalog member continues executing","variant"});
    parser.addOption({"comparison-capture-selected","Record only the exact selected family and variant; every catalog member continues executing"});
    parser.addOption({"comparison-track-id","External corpus track identity","id","changing-eight-tones"});
    parser.addOption({"comparison-max-seconds","Bound decoded WAV processing; 0 processes the entire input","seconds","0"});
    add_frontend_options(parser);
}
namespace {
void comparison_modes(const QCommandLineParser& parser,ComparisonArguments& result) {
    result.synthetic=parser.isSet("synthetic");result.catalog=parser.isSet("comparison-catalog");
    result.capacity=parser.isSet("comparison-capacity");
    result.dispatch_timing=parser.isSet("comparison-dispatch-timing");
    result.causal_metrics=parser.isSet("comparison-causal-metrics");
    result.aubio_context_timing=parser.isSet("comparison-aubio-context-timing");
    result.paced_aubio_receiver=parser.isSet("comparison-paced-aubio-receiver");
    result.paced_btrack_receiver=parser.isSet("comparison-paced-btrack-receiver");
    result.capture_selected=parser.isSet("comparison-capture-selected");
}
void comparison_scheduler(const QCommandLineParser& parser,ComparisonArguments& result) {
    require(!(parser.isSet("comparison-threads") && (parser.isSet("comparison-workers") || parser.isSet("comparison-serial"))),"Select legacy total threads or explicit compute workers/serial oracle");
    result.tempogram_workers=discrete(parser,"comparison-workers",comparison_maximum_threads);
    result.serial_oracle=parser.isSet("comparison-serial");
    if(parser.isSet("comparison-threads")){
        const auto total=discrete(parser,"comparison-threads",comparison_maximum_threads);
        result.serial_oracle=total==1;result.tempogram_workers=total>1?total-1:1;
    }
}
}
ComparisonArguments comparison_arguments(const QCommandLineParser& parser) {
    ComparisonArguments result;result.input=parser.value("input");result.output=parser.value("output");
    comparison_modes(parser,result);
    comparison_scheduler(parser,result);
    result.track_id=parser.value("comparison-track-id");result.family=parser.value("comparison-family");result.variant=parser.value("comparison-variant");
    result.synthetic_seconds=positive(parser,"duration",120000)/1000.;
    bool valid=false;result.maximum_seconds=parser.value("comparison-max-seconds").toDouble(&valid);
    require(valid,"Invalid comparison maximum seconds");
    result.configuration=configuration(parser);
    if(parser.isSet("comparison-config"))apply_comparison_config(parser.value("comparison-config"),result.configuration);
    validate(result);return result;
}
int run_comparison(const ComparisonArguments& requested) {
    validate(requested);auto args=requested;
    if(args.catalog){QTextStream(stdout)<<QJsonDocument(comparison_catalog(full_comparison::make(args.configuration))).toJson();return 0;}
    ComparisonInput input(args.input,args.synthetic_seconds,args.maximum_seconds);args.configuration.source_rate=input.sample_rate();
    auto composition=full_comparison::make(args.configuration);
    args.configuration=composition.configuration;
    return execute(args,input,composition);
}
int run_comparison(const ComparisonArguments& requested,full_comparison::Composition composition,
                   ComparisonPublicationObserver observer) {
    auto args=requested;args.configuration=composition.configuration;validate(args);
    require(!args.catalog,"Explicit composition entry point requires a finite input run");
    require(!args.capacity || (!observer.output && !observer.history),"Publication observation requires comparison capture");
    ComparisonInput input(args.input,args.synthetic_seconds,args.maximum_seconds);
    require(input.sample_rate()==args.configuration.source_rate,"Explicit composition native rate differs from decoded PCM");
    return execute(args,input,composition,observer);
}
int run_split_comparison(const ComparisonArguments& common,std::array<ComparisonLane,2> lanes) {
    require(common.serial_oracle && !common.capacity && !common.catalog && !paced_receiver(common),
        "Split comparison requires finite serial output observation");
    const auto a=lane_arguments(common,lanes[0]),b=lane_arguments(common,lanes[1]);
    validate_split(a,b);
    ComparisonInput input(common.input,common.synthetic_seconds,common.maximum_seconds);
    require(input.sample_rate()==a.configuration.source_rate,"Split comparison native rate differs from decoded PCM");
    const auto first=lanes[0].composition.graph.finish(),second=lanes[1].composition.graph.finish();
    const auto size=a.configuration.packet_samples;
    const auto packets=std::size_t(input.length()/size)+1;
    const auto maximum=analysis_capacity(a,input);
    Session left(lanes[0].composition,first,a,maximum,packets,lanes[0].observer);
    Session right(lanes[1].composition,second,b,maximum,packets,lanes[1].observer);
    FeedTarget targets[]{{left},{right}};
    measured_process(targets,input,size);
    const bool left_complete=targets[0].complete(input.length()),right_complete=targets[1].complete(input.length());
    const bool complete=left_complete && right_complete;
    save_execution(a,input,lanes[0].composition,first,targets[0],SplitExecution{0,left_complete,complete});
    save_execution(b,input,lanes[1].composition,second,targets[1],SplitExecution{1,right_complete,complete});
    return complete?0:3;
}
