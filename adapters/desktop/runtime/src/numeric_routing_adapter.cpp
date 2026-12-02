#include <pipeline/session_frame_access.h>
#include <graph_core/frame_contract.h>
#include <pipeline/graph_editor_access.h>
#include <control/numeric_routing_adapter.h>
#include <control/numeric_remote_endpoint.h>
#include <pipeline/numeric_engine.h>
#include <control/numeric_remote_support.h>
#include <domain/graph/processing_model.h>
#include <aggregator/aggregator_client.h>
#include <aggregator/capabilities.h>
#include <QTimer>
#include <QPointer>
#include <QUuid>
#include <QJsonArray>
#include <map>
#include <set>
#include <algorithm>
#include <climits>
#include <array>

namespace pipeline {
namespace frames=graph_core::frames;
namespace {
bool integer(const QJsonValue& v,int maximum){return v.isDouble()&&v.toDouble()>=0&&v.toDouble()<=maximum&&v.toDouble()==v.toInt(-1);}
bool text(const QString& s){return !s.isEmpty()&&s.toUtf8().size()<=256&&!s.contains(QChar(0));}
bool endpoint(const QJsonObject& o,EndpointIdentity& out){
    const auto graph=o["graph_id"].toString(),direction=o["direction"].toString();
    if(!text(graph)||!integer(o["node_id"],INT_MAX)||!integer(o["port_index"],65535)||(direction!="input"&&direction!="output"))return false;
    out={graph.toStdString(),o["node_id"].toInt(),direction=="input"?pipeline::PortDirection::Input:pipeline::PortDirection::Output,std::uint16_t(o["port_index"].toInt())};return true;
}
struct Declaration {domain::NodeId node=-1;QJsonObject adapter;};
bool adapter_text_valid(const QJsonObject& adapter,QString& error) {
    for(const auto key:{"provider_uuid","stream_id","host","device_identity"}) {
        if(!adapter.contains(key) || (adapter[key].isString() && text(adapter[key].toString())))continue;
        error=QString("Invalid route %1").arg(key);
        return false;
    }
    return true;
}
bool adapter_valid(const QJsonObject& a,QString& error){
    if(!adapter_text_valid(a,error))return false;
    if(a.contains("provider_uuid")&&QUuid(a["provider_uuid"].toString()).isNull()){error="Invalid route provider_uuid";return false;}
    if(a.contains("port")&&(!integer(a["port"],65535)||!a["port"].toInt())){error="Invalid route port";return false;}
    if(a.contains("remote_endpoint")){EndpointIdentity e;if(!a["remote_endpoint"].isObject()||!endpoint(a["remote_endpoint"].toObject(),e)){error="Invalid route remote_endpoint";return false;}}
    return true;
}
bool parse_declaration(const QJsonValue& value,std::set<int>& ids,Declaration& out,QString& error) {
    if(!value.isObject()){error="Route must be an object";return false;}
    auto object=value.toObject();
    if(!integer(object["node_id"],INT_MAX) || !ids.insert(object["node_id"].toInt()).second) {
        error="Invalid or duplicate route node_id";
        return false;
    }
    const auto node=object.take("node_id").toInt();
    if(!adapter_valid(object,error))return false;
    out={node,std::move(object)};
    return true;
}
bool parse(const QJsonArray& array,std::vector<Declaration>& out,QString& error){
    if(array.size()>int(NumericRoutingAdapter::MaxRoutes)){error="Too many numeric routes";return false;}
    std::vector<Declaration> next;std::set<int> ids;
    for(const auto value:array) {
        Declaration declaration;
        if(!parse_declaration(value,ids,declaration,error))return false;
        next.push_back(std::move(declaration));
    }
    out=std::move(next);return true;
}
}
struct NumericRoutingAdapter::Impl {
    struct Peer;
    struct PendingFrame {
        DeliveredNumericFrame frame;
        std::optional<std::uint64_t> ordinal,filled;
        bool unavailable_before=false;
    };
    struct Route {
        Declaration declaration;domain::PortId local_port=0;domain::OwnedProcessingContract contract;EndpointIdentity source;
        std::weak_ptr<Peer> peer;QString peer_key,error,remote_error;bool unavailable=true,gap=true,ring=false,fenced=false;
        frames::Stamp last_stamp;std::string last_stream;
        std::uint64_t sequence=0,producer=0,generation=0,accepted=0,rejected=0,ordinal=0,receipt=0;
        NumericDeliveryMailbox<PendingFrame,remote_numeric::QueueSize> incoming;
        std::optional<PendingFrame> head;
        NumericEngine::ExternalIngressHead data_head,marker_head;
        std::size_t pending_markers=0;
        bool incoming_gap=false,unavailable_after_tail=false;
    };
    struct Peer {
        QString key,host,device;quint16 port=0;std::uint64_t incarnation=0;
        std::unique_ptr<NumericRemoteEndpoint> remote;
        std::vector<EndpointIdentity> endpoints;
        std::vector<EndpointIdentity> refused_endpoints;
        QString subscription_error;
        std::uint64_t retry_subscription_at=0;
        domain::NumericProcessingGraph graph;quint64 graph_revision=UINT64_MAX,epoch=0;
        bool ready=false,query=false,query_again=false;quint64 query_id=0;std::uint64_t last_query=0,last_connect=0;
    };
    NumericEngine& engine;QPointer<AggregatorClient> registry;QObject* owner;QTimer timer,retry_timer;
    std::vector<Declaration> explicit_routes,graph_routes;bool explicit_config=false,shutting_down=false,refreshing=false;
    std::map<int,std::shared_ptr<Route>> routes;std::map<QString,std::shared_ptr<Peer>> peers;
    std::array<std::shared_ptr<Route>,NumericRoutingAdapter::MaxRoutes> retiring_routes;
    bool marker_capacity_full=false;
    domain::NodeId retry_after=-1;
    domain::NumericProcessingGraph graph;EngineSnapshot state;quint64 revision=UINT64_MAX,epoch=0;
    QString warning;
    Impl(NumericEngine& e,AggregatorClient* r,QObject* o):engine(e),registry(r),owner(o),timer(o),retry_timer(o){
        timer.setInterval(25);QObject::connect(&timer,&QTimer::timeout,owner,[this]{refresh(nullptr);});timer.start();
        retry_timer.setInterval(1);retry_timer.setSingleShot(true);retry_timer.setTimerType(Qt::PreciseTimer);
        QObject::connect(&retry_timer,&QTimer::timeout,owner,[this]{retry_pending_frames();});
    }
    ~Impl(){
        shutting_down=true;timer.stop();retry_timer.stop();
        for(auto& [id,route]:routes)release_heads(*route);
        for(auto& route:retiring_routes)if(route)release_heads(*route);
        peers.clear();
    }
    void release_heads(Route& route) {
        engine.release_external_head(route.data_head);engine.release_external_head(route.marker_head);
    }
    bool running() const{return state.statuses.value("analyzer").state==State::Running;}
    graph_core::frames::Stamp unavailable_stamp(const Route& r) const {
        auto stamp=r.last_stamp;stamp.stream_id=r.last_stream;
        stamp.available=false;stamp.producer_epoch=r.producer;stamp.generation=r.generation;
        return stamp;
    }
    bool submit_unavailable(Route& route) {
        route.gap=true;
        engine.reserve_external_head(route.marker_head,route.declaration.node,route.local_port);
        const auto status=engine.mark_external_unavailable(route.declaration.node,route.local_port,unavailable_stamp(route),&route.marker_head,route.receipt);
        if(status==frames::Status::would_block)return false;
        engine.release_external_head(route.marker_head);
        --route.pending_markers;
        route.unavailable=true;
        route.receipt=0;
        if(status!=frames::Status::ok && status!=frames::Status::unavailable)route.error=QStringLiteral("Unavailable marker refused (%1)").arg(int(status));
        return true;
    }
    bool submit_tail_marker(Route& route) {
        if(!route.unavailable_after_tail)return true;
        if(!submit_unavailable(route))return false;
        route.unavailable_after_tail=false;
        return true;
    }
    bool queue_unavailable(Route& route) {
        if(!running() || route.unavailable_after_tail)return false;
        const bool has_frames=route.head || route.incoming.size();
        if(route.unavailable && !has_frames)return false;
        route.unavailable_after_tail=true;
        ++route.pending_markers;
        return true;
    }
    void unavailable(Route& route) {
        if(!queue_unavailable(route))return;
        if(route.head || route.incoming.size() || !settle_retiring(route.declaration.node,route.local_port) ||
            !submit_tail_marker(route))schedule_retry();
    }
    void retry_unavailable() {
        if(!running())return;
        for(auto& route:retiring_routes)if(route && submit_tail_marker(*route))route.reset();
    }
    bool peer_current(const Peer& p) const{return p.epoch&&(!p.incarnation||p.incarnation==p.epoch);}
    static QString remote_contract_error(const Route& route,const Peer& peer) {
        const auto* port=remote_numeric::find_port(peer.graph,route.source);
        if(!port)return QStringLiteral("Remote numeric route port is missing");
        if(!frames::same_contract(frames::describe(port->contract),frames::describe(route.contract)))
            return QStringLiteral("Remote numeric route contract changed");
        return {};
    }
    bool matches(Route& r,const Peer& p,const DeliveredNumericFrame& f){
        if(r.fenced||!running()||!peer_current(p)||!f.context||f.context->endpoint!=r.source||f.delivery.epoch!=p.epoch||f.delivery.graph_revision!=p.graph_revision)return false;
        return remote_contract_error(r,p).isEmpty();
    }
    static void remember_delivery(Route& route,const graph_core::frames::Stamp& stamp,std::optional<std::uint64_t> ordinal) {
        route.sequence=stamp.sequence;
        route.last_stamp=stamp;route.last_stamp.stream_id={};route.last_stream.assign(stamp.stream_id);
        route.producer=stamp.producer_epoch;
        route.generation=stamp.generation;
        route.unavailable=!stamp.available;
        route.gap=route.unavailable;
        route.receipt=route.data_head.accepted_receipt();
        ++route.accepted;
        route.ordinal=ordinal.value_or(0);
        route.ring=ordinal.has_value();
        route.error.clear();
    }
    bool delivery_matches(Route& route,const Peer& peer,const DeliveredNumericFrame& frame) {
        if(!matches(route,peer,frame)){
            ++route.rejected;route.error="Route contract or delivery fence mismatch";unavailable(route);return false;
        }
        if(frame.status!=SessionStatus::ok || !frame.frame){unavailable(route);return false;}
        return true;
    }
    static bool reject_packet(Route& route) {++route.rejected;route.gap=true;return false;}
    void deliver_route(Route& route,const Peer& peer,const DeliveredNumericFrame& frame,
        std::optional<std::uint64_t> ordinal,std::optional<std::uint64_t> filled) {
        if(!delivery_matches(route,peer,frame))return;
        // Moving the tail marker to an admitted frame preserves its position
        // without consuming any of the bounded FIFO's data slots.
        PendingFrame pending{frame,ordinal,filled,route.unavailable_after_tail};
        if(route.incoming_gap)pending.frame.frame=pending.frame.frame.with_discontinuity();
        if(!route.incoming.push(std::move(pending))){++route.rejected;route.incoming_gap=true;}
        else {route.incoming_gap=false;route.unavailable_after_tail=false;}
        if(!drain_route(route))schedule_retry();
    }
    bool submit_head(Route& route,const PendingFrame& pending) {
        const auto& frame=pending.frame;
        const auto lease=FrameLeaseAccess::lease(frame.frame);
        const auto delivered=route.gap?lease.with_discontinuity():lease;
        engine.reserve_external_head(route.data_head,route.declaration.node,route.local_port);
        const auto status=engine.feed_owned_frame(route.declaration.node,delivered,pending.ordinal,
            frame.context->retention_owner,pending.filled,route.local_port,&route.data_head);
        if(status==frames::Status::would_block)return false;
        engine.release_external_head(route.data_head);
        if(status==frames::Status::ok)remember_delivery(route,lease.view().stamp,pending.ordinal);
        else reject_packet(route);
        return true;
    }
    bool drain_head(Route& route,PendingFrame& head) {
        if(head.unavailable_before && !submit_unavailable(route))return false;
        head.unavailable_before=false;
        return submit_head(route,head);
    }
    bool drain_route(Route& route) {
        if(!settle_retiring(route.declaration.node,route.local_port))return false;
        if(!route.head)route.head=route.incoming.pop();
        while(route.head){
            if(!drain_head(route,*route.head))return false;
            route.head=route.incoming.pop();
        }
        return submit_tail_marker(route);
    }
    void schedule_retry() {if(!retry_timer.isActive())retry_timer.start();}
    auto first_retry_route() {
        const auto next=routes.upper_bound(retry_after);
        return next==routes.end()?routes.begin():next;
    }
    void retry_pending_frames() {
        if(!running())return;
        retry_unavailable();
        if(routes.empty())return;
        auto next=first_retry_route();
        retry_after=next->first;
        for(std::size_t offset=0;offset<routes.size();++offset){
            if(!drain_route(*next->second))schedule_retry();
            if(++next==routes.end())next=routes.begin();
        }
    }
    void fence_route_frames(Route& route) {
        engine.release_external_head(route.data_head);
        route.rejected+=route.incoming.size()+std::size_t(bool(route.head));
        route.incoming.clear();route.head.reset();route.incoming_gap=false;
        route.unavailable_after_tail=route.pending_markers!=0;
        route.pending_markers=std::size_t(route.unavailable_after_tail);
    }
    bool settle_retiring(domain::NodeId node,domain::PortId port) {
        for(auto& route:retiring_routes){
            if(!route || route->declaration.node!=node || route->local_port!=port)continue;
            if(!submit_tail_marker(*route))return false;
            route.reset();
        }
        return true;
    }
    void delivered(const std::shared_ptr<Peer>& p,DeliveredNumericFrame f,std::optional<std::uint64_t> ordinal={},std::optional<std::uint64_t> filled_count={}){
        if(shutting_down)return;
        // DATA can be dispatched in the same socket pump as a queued State reply.
        if(f.delivery.epoch!=p->epoch || f.delivery.graph_revision!=p->graph_revision) {
            const auto snapshot=p->remote->snapshot();
            if(f.delivery.epoch!=snapshot.epoch || f.delivery.graph_revision!=snapshot.graph_revision)return;
            peer_snapshot(p,snapshot);
        }
        for(auto& [id,r]:routes)
            if(!r->fenced && r->peer.lock()==p && f.context && f.context->endpoint==r->source)deliver_route(*r,*p,f,ordinal,filled_count);
    }
    void peer_unavailable(const std::shared_ptr<Peer>& peer) {
        for(auto& [id,route]:routes)if(route->peer.lock()==peer)unavailable(*route);
    }
    void reconcile_peer_routes(const Peer& peer) {
        for(auto& [id,route]:routes) {
            if(route->peer.lock().get()!=&peer)continue;
            if(route->head || route->incoming.size()){fence_route_frames(*route);route->incoming_gap=true;}
            if(!remote_contract_error(*route,peer).isEmpty())unavailable(*route);
        }
    }
    void update_peer_graph(Peer& peer,const EngineSnapshot& snapshot) {
        if(snapshot.epoch==peer.epoch && snapshot.graph_revision==peer.graph_revision)return;
        domain::NumericProcessingGraph candidate;
        if(snapshot.processing)candidate=*CoreGraphAccess::definition(snapshot.processing);
        peer.graph=std::move(candidate);
        peer.epoch=snapshot.epoch;
        peer.graph_revision=snapshot.graph_revision;
        peer.query_again=true;
        reconcile_peer_routes(peer);
    }
    void peer_snapshot(const std::shared_ptr<Peer>& peer,const EngineSnapshot& snapshot) {
        if(shutting_down)return;
        peer->ready=snapshot.capabilities.has_value();
        if(!snapshot.epoch) {
            peer_unavailable(peer);
            peer->epoch=0;
            peer->query=false;
            peer->query_again=false;
            return;
        }
        if(peer->incarnation && snapshot.epoch!=peer->incarnation)peer_unavailable(peer);
        update_peer_graph(*peer,snapshot);
    }
    void peer_history(const std::shared_ptr<Peer>& peer,const DeliveredNumericHistoryRow& row) {
        if(shutting_down)return;
        if(row.event==NumericHistoryEvent::Row){if(running())peer->query_again=true;return;}
        for(auto& [id,route]:routes)
            if(route->peer.lock()==peer && row.compact.context && row.compact.context->endpoint==route->source
                && matches(*route,*peer,row.compact))unavailable(*route);
    }
    void bind_peer_delivery(const std::shared_ptr<Peer>& peer) {
        const std::weak_ptr<Peer> weak=peer;
        peer->remote->set_numeric_frame_handler([this,weak](auto frame){if(auto p=weak.lock())delivered(p,std::move(frame));});
        peer->remote->set_numeric_history_handler([this,weak](const auto& row){if(auto p=weak.lock())peer_history(p,row);});
        peer->remote->set_numeric_history_snapshot_handler([this,weak](auto frame,std::uint64_t ordinal,std::uint64_t filled) {
            if(auto p=weak.lock())delivered(p,std::move(frame),ordinal,filled);
        });
    }
    void bind_peer_control(const std::shared_ptr<Peer>& peer) {
        const std::weak_ptr<Peer> weak=peer;
        peer->remote->set_snapshot_handler([this,weak](const auto& snapshot){if(auto p=weak.lock())peer_snapshot(p,snapshot);});
        peer->remote->set_reply_handler([this,weak](const auto& reply) {
            if(shutting_down)return;
            const auto p=weak.lock();
            if(p && p->query && reply.request_id==p->query_id)p->query=false;
        });
    }
    std::shared_ptr<Peer> make_peer(QString key,QString host,quint16 port,QString device,std::uint64_t incarnation){
        auto p=std::make_shared<Peer>();p->key=std::move(key);p->host=std::move(host);p->port=port;p->device=std::move(device);p->incarnation=incarnation;
        p->remote=std::make_unique<NumericRemoteEndpoint>(p->host,p->port);
        p->remote->configure_network({{"device_identity",p->device}});
        bind_peer_control(p);
        bind_peer_delivery(p);
        p->remote->connect_remote();return p;
    }
    QJsonObject directory_metadata(Route& route) const {
        const auto& adapter=route.declaration.adapter;
        if(!adapter.contains("stream_id")){route.error="Directory route requires stream_id";return {};}
        if(!registry){route.error="Directory is not configured";return {};}
        QString error;
        const auto metadata=registry->resolve_engine(QUuid(adapter["provider_uuid"].toString()),&error);
        if(metadata.isEmpty())route.error=error;
        return metadata;
    }
    static QJsonObject directory_stream(const QJsonObject& metadata,const QJsonValue& stream_id) {
        const auto streams=metadata.value("streams").toArray();
        for(const auto& entry:streams){
            const auto stream=entry.toObject();
            if(stream.value("id")==stream_id)return stream;
        }
        return {};
    }
    bool resolve_directory(Route& route,QString& host,quint16& port,std::uint64_t& incarnation,EndpointIdentity& source) {
        const auto metadata=directory_metadata(route);
        if(metadata.isEmpty())return false;
        const auto stream=directory_stream(metadata,route.declaration.adapter["stream_id"]);
        if(stream.isEmpty() || !endpoint(stream,source)){route.error="Canonical stream binding unavailable";return false;}
        host=metadata["address"].toString();
        port=quint16(metadata["port"].toInt());
        incarnation=metadata["publisher_incarnation"].toString().toULongLong();
        return true;
    }
    static bool resolve_direct(Route& route,QString& host,quint16& port,EndpointIdentity& source) {
        const auto& adapter=route.declaration.adapter;
        if(!adapter.contains("host") || !adapter.contains("port") || !adapter.contains("remote_endpoint")) {
            route.error="Direct route requires host, port and remote_endpoint";
            return false;
        }
        host=adapter["host"].toString();
        port=quint16(adapter["port"].toInt());
        endpoint(adapter["remote_endpoint"].toObject(),source);
        return true;
    }
    bool resolve(Route& r,QString& host,quint16& port,QString& device,std::uint64_t& incarnation,EndpointIdentity& source) {
        const auto& adapter=r.declaration.adapter;
        device=adapter.value("device_identity").toString("numeric-desktop");
        incarnation=0;
        if(adapter.contains("provider_uuid"))return resolve_directory(r,host,port,incarnation,source);
        return resolve_direct(r,host,port,source);
    }
    using RouteMap=std::map<int,std::shared_ptr<Route>>;
    using Subscriptions=std::map<QString,std::vector<EndpointIdentity>>;
    struct ResolvedRoute {
        QString host,device;
        quint16 port=0;
        std::uint64_t incarnation=0;
        EndpointIdentity source;
    };
    void load_applied_graph() {
        if(state.epoch==epoch && state.graph_revision==revision)return;
        graph=state.processing?*CoreGraphAccess::definition(state.processing):domain::NumericProcessingGraph{};
        epoch=state.epoch;
        revision=state.graph_revision;
    }
    std::shared_ptr<Route> retained_route(const Declaration& declaration,const domain::ProcessingPort& output) {
        const auto previous=routes.find(declaration.node);
        if(previous!=routes.end() && !previous->second->fenced && previous->second->local_port==output.id && previous->second->declaration.adapter==declaration.adapter
            && frames::same_contract(frames::describe(previous->second->contract),frames::describe(output.contract)))return previous->second;
        auto route=std::make_shared<Route>();
        route->declaration=declaration;
        route->local_port=output.id;
        route->last_stream.reserve(engine.capabilities().numeric->runtime.admission.frame.max_string_bytes);
        route->contract=output.contract;
        return route;
    }
    RouteMap collect_routes(const std::vector<Declaration>& declarations) {
        std::map<int,std::shared_ptr<Route>> next;
        for(const auto& d:declarations){
            const auto node=std::find_if(graph.nodes.begin(),graph.nodes.end(),[&](const auto& n){return n.id==d.node;});
            if(node==graph.nodes.end()||node->kind!="NetworkInput"||!node->enabled)continue;
            const auto outputs=domain::data_outputs(*node);
            if(outputs.size()!=1)continue;
            next.emplace(d.node,retained_route(d,outputs.front()));
        }
        return next;
    }
    static bool replaces_route(const RouteMap& next,int id,const std::shared_ptr<Route>& route) {
        const auto found=next.find(id);return found==next.end() || found->second!=route;
    }
    std::size_t required_retirements(const RouteMap& next) const {
        std::size_t count=0;
        for(const auto& [id,route]:routes)if(replaces_route(next,id,route) && (!route->unavailable || route->pending_markers))++count;
        return count;
    }
    void fence_route(Route& route) {
        if(route.fenced)return;
        route.fenced=true;
        fence_route_frames(route);
        queue_unavailable(route);
        route.peer.reset();
    }
    void retire_route(const std::shared_ptr<Route>& route) {
        fence_route(*route);
        if(route->pending_markers)*std::find(retiring_routes.begin(),retiring_routes.end(),nullptr)=route;
    }
    bool install_routes(RouteMap&& next) {
        const auto free=std::count(retiring_routes.begin(),retiring_routes.end(),nullptr);
        if(required_retirements(next)>std::size_t(free))return false;
        for(const auto& [id,route]:routes)if(replaces_route(next,id,route))retire_route(route);
        routes=std::move(next);return true;
    }
    void fence_replaced_routes(const RouteMap& desired) {
        for(const auto& [id,route]:routes)
            if(replaces_route(desired,id,route))fence_route(*route);
    }
    static QString route_peer_key(const ResolvedRoute& resolved) {
        return QString::fromLatin1(QJsonDocument(QJsonArray{resolved.host,int(resolved.port),resolved.device,
            QString::number(resolved.incarnation)}).toJson(QJsonDocument::Compact).toHex());
    }
    void change_route_peer(Route& route,const QString& key,const EndpointIdentity& source) {
        if(route.peer_key==key && route.source==source)return;
        fence_route_frames(route);
        unavailable(route);
        route.peer.reset();
        route.peer_key=key;
        route.source=source;
        route.gap=true;
        route.ordinal=0;
    }
    std::shared_ptr<Peer> acquire_route_peer(Route& route,const QString& key,const ResolvedRoute& resolved) {
        auto peer=peers.find(key);
        if(peer!=peers.end())return peer->second;
        if(peers.size()>=MaxPeers) {
            route.error="Numeric route peer limit exceeded";
            unavailable(route);
            return {};
        }
        return peers.emplace(key,make_peer(key,resolved.host,resolved.port,resolved.device,resolved.incarnation)).first->second;
    }
    std::shared_ptr<Peer> resolve_route_peer(Route& route,ResolvedRoute& resolved) {
        if(!resolve(route,resolved.host,resolved.port,resolved.device,resolved.incarnation,resolved.source)) {
            unavailable(route);
            route.peer.reset();
            route.peer_key.clear();
            return {};
        }
        const auto key=route_peer_key(resolved);
        change_route_peer(route,key,resolved.source);
        const auto peer=acquire_route_peer(route,key,resolved);
        if(peer)route.peer=peer;
        return peer;
    }
    Subscriptions desired_subscriptions() {
        Subscriptions desired;
        for(auto& [id,route]:routes) {
            if(route->fenced)continue;
            ResolvedRoute resolved;
            const auto peer=resolve_route_peer(*route,resolved);
            if(!peer)continue;
            auto& endpoints=desired[peer->key];
            if(std::find(endpoints.begin(),endpoints.end(),resolved.source)==endpoints.end())endpoints.push_back(resolved.source);
        }
        return desired;
    }
    bool history_endpoint(const std::shared_ptr<Peer>& peer,const EndpointIdentity& endpoint) const {
        for(const auto& [id,route]:routes) {
            if(route->peer.lock()!=peer || route->source!=endpoint)continue;
            const auto contract=frames::describe(route->contract);
            const auto* numeric=std::get_if<frames::NumericContract>(&contract);
            return numeric && numeric->shape.rank==frames::Rank::Matrix;
        }
        return false;
    }
    static void settle_subscription(Peer& peer) {
        peer.refused_endpoints.clear();
        peer.subscription_error.clear();
        peer.retry_subscription_at=0;
    }
    QString subscription_refusal(const std::shared_ptr<Peer>& peer,const std::vector<EndpointIdentity>& wanted) const {
        if(wanted.size()>remote_numeric::MaxBindings)return QStringLiteral("Too many remote numeric ports");
        const auto histories=std::count_if(wanted.begin(),wanted.end(),
            [&](const auto& endpoint){return history_endpoint(peer,endpoint);});
        if(std::size_t(histories)>MaxHistoryEndpointsPerPeer)return QStringLiteral("Too many History route endpoints");
        return {};
    }
    void subscribe_peer(const std::shared_ptr<Peer>& peer,const std::vector<EndpointIdentity>& wanted) {
        if(peer->endpoints==wanted){settle_subscription(*peer);return;}
        const auto now=remote_numeric::Clock{}.now_ms();
        if(peer->refused_endpoints==wanted && now<peer->retry_subscription_at)return;
        auto error=subscription_refusal(peer,wanted);
        const auto retry_at=error.isEmpty()?now+500:UINT64_MAX;
        if(!error.isEmpty() || !peer->remote->subscribe_numeric_frames(wanted,&error)) {
            peer->refused_endpoints=wanted;
            peer->subscription_error=std::move(error);
            peer->retry_subscription_at=retry_at;
            return;
        }
        settle_subscription(*peer);
        peer->endpoints=wanted;
        peer->query_again=true;
    }
    void query_peer(const std::shared_ptr<Peer>& peer,std::uint64_t now) {
        if(running() && peer_current(*peer) && peer->query_again && !peer->query && now-peer->last_query>=50) {
            // Capabilities and periodic State already deliver the full graph.
            // Only History needs the explicit cold snapshot and row queries.
            if(std::none_of(peer->endpoints.begin(),peer->endpoints.end(),
                [&](const auto& endpoint){return history_endpoint(peer,endpoint);}))return;
            peer->query=true;
            peer->query_again=false;
            peer->last_query=now;
            EngineCommand command;
            command.kind=EngineCommand::Snapshot;
            peer->query_id=peer->remote->submit(command);
        }
    }
    void poll_peer(const std::shared_ptr<Peer>& peer) {
        const auto now=remote_numeric::Clock{}.now_ms();
        if(!peer->remote->snapshot().epoch && now-peer->last_connect>=500) {
            peer->last_connect=now;
            peer->remote->connect_remote();
        }
        query_peer(peer,now);
        if(!running())for(auto& [id,route]:routes)if(route->peer.lock()==peer)route->gap=true;
    }
    void refresh_peers(const Subscriptions& desired) {
        for(auto it=peers.begin();it!=peers.end();) {
            const auto peer=it->second;
            const auto wanted=desired.find(it->first);
            if(wanted==desired.end()){it=peers.erase(it);continue;}
            subscribe_peer(peer,wanted->second);
            poll_peer(peer);
            ++it;
        }
    }
    QString route_remote_error(const Route& route,const Peer& peer) const {
        if(!peer_current(peer)) {
            const auto warning=peer.remote->network_warning();
            return warning.isEmpty()?QStringLiteral("Remote numeric connection is pending"):warning;
        }
        if(!peer.subscription_error.isEmpty() && std::find(peer.endpoints.begin(),peer.endpoints.end(),route.source)==peer.endpoints.end())
            return peer.subscription_error;
        if(!peer.ready)return peer.remote->network_warning();
        return remote_contract_error(route,peer);
    }
    static QString route_warning(const Route& route) {
        return route.remote_error.isEmpty()?route.error:route.remote_error;
    }
    void update_route_statuses() {
        for(auto& [id,route]:routes) {
            const auto peer=route->peer.lock();
            route->remote_error=peer?route_remote_error(*route,*peer):QString{};
        }
    }
    bool collect_warning(QString* error) {
        warning.clear();
        if(marker_capacity_full)warning=marker_capacity_error();
        else for(const auto& [id,route]:routes)if(const auto error=route_warning(*route);!error.isEmpty()){warning=error;break;}
        if(error)*error=warning;
        return warning.isEmpty();
    }
    static QString marker_capacity_error() {return QStringLiteral("Unavailable marker capacity exhausted");}
    void service_installed_routes() {
        refresh_peers(desired_subscriptions());
        retry_pending_frames();
        update_route_statuses();
    }
    bool refresh(QString* error) {
        if(refreshing || shutting_down)return false;
        refreshing=true;
        struct Reset {bool& flag;~Reset(){flag=false;}} reset{refreshing};
        state=engine.snapshot();
        load_applied_graph();
        retry_unavailable();
        auto desired=collect_routes(explicit_config?explicit_routes:graph_routes);
        marker_capacity_full=!install_routes(std::move(desired));
        if(marker_capacity_full)fence_replaced_routes(desired);
        service_installed_routes();
        return collect_warning(error);
    }
    bool install_explicit_routes(bool supplied,std::vector<Declaration> next,QString* error) {
        refresh(nullptr);
        if(!install_routes(collect_routes(supplied?next:graph_routes))){
            if(error)*error=marker_capacity_error();
            return false;
        }
        explicit_config=supplied;
        explicit_routes=std::move(next);
        marker_capacity_full=false;
        service_installed_routes();
        collect_warning(nullptr);
        if(error)error->clear();
        return true;
    }
};
NumericRoutingAdapter::NumericRoutingAdapter(NumericEngine& e,AggregatorClient* r,QObject* parent):QObject(parent),impl_(std::make_unique<Impl>(e,r,this)){}
NumericRoutingAdapter::~NumericRoutingAdapter()=default;
void NumericRoutingAdapter::set_registry(AggregatorClient* registry){impl_->registry=registry;impl_->refresh(nullptr);}
static bool parse_explicit_route_setting(const QJsonValue& value,std::vector<Declaration>& routes,QString* error) {
    QString failure;
    if(value.isArray() && parse(value.toArray(),routes,failure))return true;
    if(error)*error=failure.isEmpty()?"network.routes must be an array":failure;
    return false;
}
bool NumericRoutingAdapter::configure(const QJsonObject& config,QString* error){
    std::vector<Declaration> next;
    const auto network=config.value("network").toObject();
    const bool supplied=network.contains("routes");
    if(supplied && !parse_explicit_route_setting(network.value("routes"),next,error))return false;
    return impl_->install_explicit_routes(supplied,std::move(next),error);
}
namespace {
bool graph_route_entry(const QJsonObject& node,QJsonArray& entries,QString* error) {
    auto adapter=node.value("adapter");
    if(adapter.isUndefined())adapter=node.value("internal-data").toObject().value("adapter");
    if(adapter.isUndefined() || (adapter.isObject() && adapter.toObject().isEmpty()))return true;
    if(!adapter.isObject()) {
        if(error)*error="Node adapter must be an object";
        return false;
    }
    auto entry=adapter.toObject();
    entry["node_id"]=node["id"];
    entries.append(entry);
    return true;
}
bool collect_graph_routes(const QJsonObject& graph,QJsonArray& array,QString* error){
    const auto nodes=graph.value("nodes").toArray();
    for(const auto& value:nodes)if(!graph_route_entry(value.toObject(),array,error))return false;
    return true;
}
bool graph_declarations(const QJsonObject& graph,std::vector<Declaration>& declarations,QString* error){
    QJsonArray array;
    if(!collect_graph_routes(graph,array,error))return false;
    QString failure;std::vector<Declaration> next;if(!parse(array,next,failure)){if(error)*error=failure;return false;}
    declarations=std::move(next);if(error)error->clear();return true;
}
}
bool NumericRoutingAdapter::validate_graph_routes(const QJsonObject& graph,QString* error) const{std::vector<Declaration> next;return graph_declarations(graph,next,error);}
bool NumericRoutingAdapter::configure_graph_routes(const QJsonObject& graph,QString* error){
    std::vector<Declaration> next;
    if(!graph_declarations(graph,next,error))return false;
    impl_->graph_routes=std::move(next);
    impl_->refresh(error);
    return !impl_->marker_capacity_full;
}
bool NumericRoutingAdapter::refresh(QString* error){return impl_->refresh(error);}
QString NumericRoutingAdapter::warning() const{return impl_->warning;}
QJsonObject NumericRoutingAdapter::diagnostics() const{
    QJsonArray rows;for(const auto& [id,r]:impl_->routes)rows.append(QJsonObject{{"node_id",id},{"local_port",int(r->local_port)},{"available",!r->fenced && !r->unavailable},{"accepted",QString::number(r->accepted)},
        {"rejected",QString::number(r->rejected)},{"queued",int(r->incoming.size()+std::size_t(bool(r->head)))},
        {"fenced",r->fenced},{"pending_unavailable",r->pending_markers!=0},{"history_ordinal",QString::number(r->ordinal)},{"error",Impl::route_warning(*r)}});
    return {{"routes",rows},{"peer_count",int(impl_->peers.size())},{"error",warning()},
        {"graph_revision",QString::number(impl_->revision)},{"installation_pending",impl_->marker_capacity_full}};
}
}
