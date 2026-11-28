#include BARELIEF_SDK_STREAMER_SOURCE
#include "../../support/control_fixture_limits.h"
#include <control/numeric_processing_message_mapper.h>
#include <bdsp_protocol/numeric_control_codec.h>
namespace wire_control=bdsp_protocol::numeric_control;
#include <map>
#include "../../support/test_assertions.h"
#include <cstdio>
#include <cstring>
#include <deque>
#include <limits>
static std::size_t available_memory=8*1024*1024;
static std::map<std::string,std::vector<std::uint8_t>> records;
static unsigned writes=0,opens=0,closes=0;
static bool fail_control_task=false,deleted_quiescent_producer=false;
static std::vector<int> uart_setup_calls;
static bool fail_uart_install=false,fail_uart_threshold=false;
#ifdef BARELIEF_STREAMER_READY_WORKER
struct ReadyStartupFixture {
    StaticTask_t* worker=nullptr;
    void (*entry)(void*)=nullptr;
    void* context=nullptr;
    bool control_creation_failed=false;
    bool suspended=false,worker_deleted=false,producer_deleted=false;
    bool completed_to_live_producer=false;
};
static ReadyStartupFixture startup;

extern "C" void vTaskSuspend(TaskHandle_t task) {startup.suspended=task==nullptr;}
extern "C" TaskHandle_t xTaskGetCurrentTaskHandle() {return &acquisition_control;}
extern "C" std::uint32_t ulTaskNotifyTake(BaseType_t,TickType_t) {return 0;}
extern "C" BaseType_t xTaskNotifyGive(TaskHandle_t task) {
    if(task==&acquisition_control)startup.completed_to_live_producer=!startup.producer_deleted && bool(device);
    if(task==startup.worker && startup.entry) {
        // Model an in-flight completion on the DSP task before it acknowledges stop.
        device->ready_worker.completed();
        startup.entry(startup.context);
    }
    return pdTRUE;
}
#endif
extern "C" void vTaskDelay(TickType_t) {
    if(fail_control_task && acquisition_stopping.load())acquisition_stopped.store(true);
}
extern "C" void vTaskDelete(TaskHandle_t task) {
    if(!fail_control_task)return;
#ifdef BARELIEF_STREAMER_READY_WORKER
    if(task==startup.worker)startup.worker_deleted=startup.suspended;
#endif
    if(task==&acquisition_control) {
        deleted_quiescent_producer=acquisition_stopped.load() && bool(device);
#ifdef BARELIEF_STREAMER_READY_WORKER
        startup.producer_deleted=true;
        deleted_quiescent_producer &= startup.worker_deleted;
#endif
    }
}
extern "C" TaskHandle_t xTaskCreateStatic(void (*entry)(void*),const char* name,std::uint32_t,void* context,unsigned,StackType_t*,StaticTask_t* task) {
#ifdef BARELIEF_STREAMER_READY_WORKER
    if(fail_control_task && std::string_view(name)=="numeric-dsp") {
        startup.worker=task;
        startup.entry=entry;
        startup.context=context;
        return task;
    }
    if(fail_control_task && std::string_view(name)=="numeric-acquisition")device->ready_worker.attach_owner();
    if(fail_control_task && std::string_view(name)=="numeric-device")startup.control_creation_failed=true;
#else
    (void)entry;
    (void)context;
    (void)task;
#endif
    if(fail_control_task && std::string_view(name)=="numeric-acquisition")return &acquisition_control;
    return nullptr;
}
extern "C" int fcntl(int,int,...){return 0;}
extern "C" int recv(int,void*,std::size_t,int){return -1;}
extern "C" int send(int,const void*,std::size_t,int){return -1;}
extern "C" BaseType_t xQueueReceive(QueueHandle_t,void*,TickType_t){return 0;}
extern "C" BaseType_t xQueueReset(QueueHandle_t){return 1;}
extern "C" int uart_read_bytes(uart_port_t,void*,std::uint32_t,TickType_t){return 0;}
extern "C" int uart_tx_chars(uart_port_t,const char*,std::uint32_t){return 0;}
extern "C" esp_err_t uart_param_config(uart_port_t,const uart_config_t*){return ESP_OK;}
extern "C" esp_err_t uart_set_pin(uart_port_t,int,int,int,int){return ESP_OK;}
extern "C" esp_err_t uart_driver_install(uart_port_t,int,int,int,QueueHandle_t* queue,int){
    uart_setup_calls.push_back(1);
    if(fail_uart_install)return ESP_FAIL;
    static int handle; if(queue)*queue=&handle;return ESP_OK;
}
extern "C" esp_err_t uart_set_rx_full_threshold(uart_port_t,int threshold){
    uart_setup_calls.push_back(threshold);return fail_uart_threshold?ESP_FAIL:ESP_OK;
}
extern "C" esp_err_t uart_driver_delete(uart_port_t){uart_setup_calls.push_back(-1);return ESP_OK;}
extern "C" esp_err_t uart_flush_input(uart_port_t){return ESP_OK;}
std::size_t heap_caps_get_free_size(unsigned){return available_memory;}
extern "C" std::int64_t esp_timer_get_time(){return 1000000;}
esp_err_t nvs_flash_init(){return ESP_OK;}
esp_err_t nvs_open(const char*,nvs_open_mode_t,nvs_handle_t* out){++opens;*out=1;return ESP_OK;}
void nvs_close(nvs_handle_t){++closes;}
esp_err_t nvs_get_blob(nvs_handle_t,const char* key,void* out,std::size_t* size){
    const auto it=records.find(key);if(it==records.end())return ESP_ERR_NVS_NOT_FOUND;
    if(!out){*size=it->second.size();return ESP_OK;}
    if(*size<it->second.size())return ESP_ERR_NVS_INVALID_LENGTH;
    std::memcpy(out,it->second.data(),it->second.size());*size=it->second.size();return ESP_OK;
}
esp_err_t nvs_set_blob(nvs_handle_t,const char* key,const void* bytes,std::size_t size){
    const auto* begin=static_cast<const std::uint8_t*>(bytes);records[key]={begin,begin+size};++writes;return ESP_OK;
}
esp_err_t nvs_commit(nvs_handle_t){return ESP_OK;}
#define CHECK(x) test_assertions::require(bool(x),#x,__FILE__,__LINE__)
struct FakeIo final:graph_core::ByteTransport {
    std::deque<std::uint8_t> input;FakeIo* other=nullptr;std::size_t segment=17;
    graph_core::TransportState state() const noexcept override{return graph_core::TransportState::Connected;}
    graph_core::ByteTransfer read(std::span<std::uint8_t> out) noexcept override {
        const auto count=std::min({segment,out.size(),input.size()});
        for(std::size_t i=0;i<count;++i){out[i]=input.front();input.pop_front();}return {graph_core::frames::Status::ok,count};
    }
    graph_core::ByteTransfer write(std::span<const std::uint8_t> bytes) noexcept override {
        const auto count=std::min(segment,bytes.size());other->input.insert(other->input.end(),bytes.begin(),bytes.begin()+count);return {graph_core::frames::Status::ok,count};
    }
};
static bool drain_control(nc::Session& client,Device& device,FakeIo& a,FakeIo& b){
 for(unsigned i=0;i<10000 && (client.pending_bytes()||device.control->pending_bytes()||!a.input.empty()||!b.input.empty());++i)
  if(client.poll(a)!=frames::Status::ok||device.control->poll(b)!=frames::Status::ok){
   std::fprintf(stderr,"CONTROL drain failed: client state=%d error=%d pending=%zu device state=%d error=%d pending=%zu input=%zu/%zu\n",int(client.state()),int(client.error()),client.pending_bytes(),int(device.control->state()),int(device.control->error()),device.control->pending_bytes(),a.input.size(),b.input.size());return false;
  }
 return !client.pending_bytes()&&!device.control->pending_bytes()&&a.input.empty()&&b.input.empty();
}
static int control_cold_budget(Device& device){
        CHECK(!device.cold.leased);const auto revision=device.state.graph_revision;
        const auto busy=device.submit(graph_core::GetState{});CHECK(!busy.accepted && busy.error==graph_core::ControlError::limit_exceeded);
        CHECK(device.state.graph_revision==revision && device.state.applied_numeric && !device.local.session);
        const auto observed=device.service->observe_state();CHECK(observed.graph_revision==revision && !observed.own_prepared_token);
        device.control->reset();
    return 0;
}
static int control_handshake(nc::Session& client,Device& device,FakeIo& a,FakeIo& b,unsigned mask){
        CHECK(client.open(mask==1?101:7)==frames::Status::ok);CHECK(drain_control(client,device,a,b));CHECK(client.state()==nc::SessionState::Ready);
    return 0;
}
static int control_state_codec(Device& device,unsigned mask){
        nc::SessionConfig config;config.endpoint_authorized=true;config.device_identity="numeric-esp32";
        config.codec_mask=mask;config.max_packet_bytes=PacketBytes;config.codec_limits=device.control_limits();
        nc::Session client(config,device.clock);FakeIo a,b;a.other=&b;b.other=&a;b.segment=19;
        unsigned replies=0;bool valid=false;
        struct Reply {unsigned* count;bool* valid;} capture{&replies,&valid};
        client.set_reply_handler([](const nc::Message& message,void* user) {
            auto& c=*static_cast<Reply*>(user);const auto& reply=std::get<nc::Reply>(message.body);
            ++*c.count;*c.valid=reply.error==nc::Error::None && reply.state.applied && reply.state.applied->nodes.size()==(Spectral?10:3);
        },&capture);
        CHECK(control_handshake(client,device,a,b,mask)==0);
        nc::Command command;command.id=nc::CommandId::State;CHECK(client.send(command,1)==frames::Status::ok);CHECK(drain_control(client,device,a,b));CHECK(replies==1 && valid);
        CHECK(control_cold_budget(device)==0);
    return 0;
}
static int control_state_both(Device& device) {
    for(const auto mask:{1u,2u}) {
        CHECK(control_state_codec(device,mask)==0);
    }
    return 0;
}
struct SubscriptionCapture {
    Buffers buffers;
    std::array<std::uint8_t,FrameBytes> storage{};
    nd::FrameAssembler assembler{storage};
    std::array<nd::Binding,2> references;
    std::uint64_t nonce,session,revision;
    nd::Limits limits;
    bool valid=true;
    std::vector<std::pair<std::uint8_t,std::uint64_t>> arrivals;
    SubscriptionCapture(const nd::Message& selected,nd::Limits data_limits)
        :nonce(selected.delivery.nonce),session(selected.delivery.session),revision(selected.delivery.revision),limits(data_limits) {
        references[0]={{1,1},selected.endpoint,StreamId,selected.contract,{},selected.values};
        references[1]=references[0];references[1].reference.binding=2;
    }
    void packet(graph_core::PacketView packet) {
        auto bytes=packet.payload;
        if(packet.id==nd::FragmentId) {
            const auto status=assembler.accept(bytes,bytes);
            if(status==frames::Status::would_block)return;
            if(status!=frames::Status::ok){valid=false;return;}
        }
        nd::Message message;
        const auto result=nd::decode(std::as_bytes(bytes),message,buffers.arena(),limits,{nonce,session,revision,references});
        if(!result){valid=false;return;}
        if(packet.id==nd::AckId)arrivals.emplace_back(nd::AckId,message.delivery.delivery_generation);
        else {valid &= message.frame.stamp.generation==7;arrivals.emplace_back(nd::EventsId,message.delivery.delivery_sequence);}
    }
};
static nd::Message subscribe_message(Device& d,std::uint64_t generation,std::uint64_t request) {
    const auto& graph=*d.state.applied_numeric;
    const auto node=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& node){return node.kind=="NetworkOutput";});
    const auto& port=node->inputs.front();nd::Message selected;
    selected.kind=nd::Kind::Unavailable;selected.frame.stamp.available=false;selected.frame.stamp.stream_id=StreamId;
    selected.endpoint={graph.graph_id,node->id,nd::Direction::Input,port.id};selected.contract=frames::describe(port.contract);
    selected.delivery={d.control->nonce(),d.control->identity().session,1,d.control->identity().epoch,generation,d.state.graph_revision,request};
    return selected;
}
static int send_subscription(Device& d,nc::Session& client,FakeIo& a,FakeIo& b,const nd::Message& selected) {
    std::array<std::byte,FrameBytes> wire{},scratch{};
    const auto encoded=nd::encode(selected,wire,scratch,d.data_limits);CHECK(encoded);
    CHECK(client.send_packet(nd::SubscribeId,{reinterpret_cast<const std::uint8_t*>(wire.data()),encoded.produced})==frames::Status::ok);
    CHECK(drain_control(client,d,a,b));return 0;
}
static int drain_subscription(Device& d,nc::Session& client,FakeIo& a,FakeIo& b) {
    for(unsigned i=0;i<32;++i) {
        d.advance_subscription();d.acknowledge();CHECK(drain_control(client,d,a,b));
        if(!d.pending_subscription && !d.ack_pending && (!d.data || !d.data->pending_bytes()))return 0;
    }
    CHECK(false);return 1;
}
static int publish_subscription_frame(Device& d) {
    const auto contract=d.binding.binding.contract;
    const auto& numeric=std::get<frames::NumericContract>(contract);
    std::array<float,BlockSamples> samples{};samples.fill(.25f);
    const std::array<frames::PlaneLayout,1> planes{{{0,{4,0}}}};
    frames::Stamp stamp;stamp.sequence=stamp.source_sequence=11;stamp.generation=stamp.producer_epoch=7;
    const auto message=d.output_message({stamp,frames::NumericView{numeric,std::as_bytes(std::span(samples)),frames::PlaneLayouts(planes),{BlockSamples,1}}});
    CHECK(d.data->publish(message)==Status::ok);return 0;
}
static int rejected_subscription_replacements(Device& d,nc::Session& client,FakeIo& a,FakeIo& b) {
    CHECK(send_subscription(d,client,a,b,subscribe_message(d,2,3))==0);
    CHECK(!d.pending_subscription && !d.ack_pending && d.binding.binding.reference.binding==2);
    CHECK(send_subscription(d,client,a,b,subscribe_message(d,1,4))==0);
    CHECK(!d.pending_subscription && d.selection_generation==2);
    auto invalid=subscribe_message(d,3,5);invalid.endpoint.port=UINT16_MAX;
    CHECK(send_subscription(d,client,a,b,invalid)==0);
    CHECK(!d.pending_subscription && d.selection_generation==2 && d.data->last_delivery_sequence()==2);
    CHECK(send_subscription(d,client,a,b,subscribe_message(d,UINT64_MAX,6))==0);
    CHECK(drain_subscription(d,client,a,b)==0);CHECK(d.selection_generation==UINT64_MAX);
    CHECK(send_subscription(d,client,a,b,subscribe_message(d,0,7))==0);
    CHECK(!d.pending_subscription && d.selection_generation==UINT64_MAX && d.data->last_delivery_sequence()==2);
    return 0;
}
struct FailingSubscriptionSender {
    Device& device;unsigned calls=0;
    static Status send(void* user,std::uint8_t id,std::span<const std::uint8_t> bytes) {
        auto& sender=*static_cast<FailingSubscriptionSender*>(user);
        if(++sender.calls>1)return Status::disconnected;
        return Status(sender.device.control->send_packet(id,bytes));
    }
};
static int failed_subscription_drain(Device& d,nc::Session& client,FakeIo& a,FakeIo& b) {
    client.reset();client.set_packet_handler([](graph_core::PacketView,void*){},nullptr);
    CHECK(control_handshake(client,d,a,b,1)==0);d.discard_data=false;
    CHECK(send_subscription(d,client,a,b,subscribe_message(d,1,1))==0);
    CHECK(drain_subscription(d,client,a,b)==0);
    FailingSubscriptionSender sender{d};
    d.data=std::make_unique<embedded_support::NumericSession>(embedded_support::Role::publisher,d.binding,
        d.buffers.spans(),d.data_limits,FailingSubscriptionSender::send,&sender,d.control->packet_payload_capacity());
    CHECK(d.data->begin()==Status::ok);CHECK(publish_subscription_frame(d)==0);
    CHECK(send_subscription(d,client,a,b,subscribe_message(d,2,2))==0);
    CHECK(d.pending_subscription && d.data->pending_bytes()>0);
    d.advance_subscription();d.acknowledge();
    CHECK(sender.calls==2 && d.retire && !d.data && !d.pending_subscription && !d.ack_pending);
    CHECK(d.control->pending_bytes()==0);d.control->reset();
    return 0;
}
static int subscription_replacement(Device& d) {
    if constexpr(Spectral)return 0; // RAW spans multiple packets at the stock 1024-byte capacity.
    nc::SessionConfig config;config.endpoint_authorized=true;config.device_identity="numeric-esp32";
    config.max_packet_bytes=PacketBytes;config.codec_limits=d.control_limits();
    nc::Session client(config,d.clock);FakeIo a,b;a.other=&b;b.other=&a;
    CHECK(control_handshake(client,d,a,b,1)==0);
    CHECK(d.control->discard_outbound_data()==frames::Status::ok);d.discard_data=false;
    const auto initial=subscribe_message(d,1,1);
    SubscriptionCapture capture(initial,d.data_limits);
    client.set_packet_handler([](graph_core::PacketView packet,void* user){static_cast<SubscriptionCapture*>(user)->packet(packet);},&capture);
    CHECK(send_subscription(d,client,a,b,initial)==0);CHECK(drain_subscription(d,client,a,b)==0);
    CHECK(d.selection_generation==1 && d.data && !d.ack_pending);
    CHECK(publish_subscription_frame(d)==0);CHECK(d.data->pending_bytes()>0);
    CHECK(send_subscription(d,client,a,b,subscribe_message(d,2,2))==0);
    CHECK(d.pending_subscription && d.selection_generation==1 && !d.ack_pending);
    CHECK(capture.arrivals.size()==1 && capture.assembler.pending_bytes()>0);
    CHECK(drain_subscription(d,client,a,b)==0);CHECK(capture.valid);
    CHECK((capture.arrivals==std::vector<std::pair<std::uint8_t,std::uint64_t>>{{nd::AckId,1},{nd::EventsId,1},{nd::AckId,2}}));
    CHECK(publish_subscription_frame(d)==0);CHECK(drain_subscription(d,client,a,b)==0);
    CHECK((capture.arrivals.back()==std::pair<std::uint8_t,std::uint64_t>{nd::EventsId,2}));
    CHECK(send_subscription(d,client,a,b,subscribe_message(d,2,2))==0);
    CHECK(!d.pending_subscription && d.ack_pending && d.data->last_delivery_sequence()==2);
    CHECK(drain_subscription(d,client,a,b)==0);CHECK(rejected_subscription_replacements(d,client,a,b)==0);
    WorkerConnection connection{d};CHECK(!connection.reconnect());
    CHECK(!d.data && !d.pending_subscription && d.selection_generation==0 && d.delivery_sequence==0);
    CHECK(failed_subscription_drain(d,client,a,b)==0);
    return 0;
}
static void print_host_model(Device& d){
        {auto stock=embedded_support::default_processing_graph(d.profile,StreamId);std::size_t owned=0;const auto bytes_status=domain::processing_graph_owned_bytes(stock,d.effective.runtime.admission,owned);std::fprintf(stderr,"host fixture DTO owned=%zu status=%d ceiling=%zu\n",owned,int(bytes_status),d.effective.runtime.admission.max_owned_metadata_bytes);}
        {auto stock=embedded_support::default_processing_graph(d.profile,StreamId);auto diagnostic_caps=d.capabilities();
            diagnostic_caps.profile.max_peak_bytes=SIZE_MAX;
            std::array<std::size_t,2*nc::device_limits().nodes> workspace{};domain::ProcessingGraphAdmission required;
            const auto admitted=domain::admit_processing_graph(stock,d.effective.runtime.admission,diagnostic_caps,workspace,required);
            std::fprintf(stderr,"host fixture model validation=%d node=%d required_peak=%zu plan=%zu payload=%zu scratch=%zu stack=%zu retained=%zu limit=%zu\n",
                int(admitted.error),int(admitted.node),required.peak_bytes,required.resources.plan_bytes,required.resources.payload_bytes,
                required.resources.scratch_bytes,required.resources.stack_bytes,diagnostic_caps.profile.retained_working_bytes,d.effective.runtime.resources.max_peak_bytes);}
}
static void print_node_support(Device& d,const domain::ConfiguredProcessingNode& node){
    domain::ResolvedProcessingNode resolved;
    const auto diagnostic=domain::resolve_processing_node(node,d.effective.runtime.admission,resolved);
    if(!diagnostic){std::fprintf(stderr,"node=%d resolution=%d\n",int(node.id),int(diagnostic.error));return;}
    const auto caps=d.capabilities();const auto support=caps.query(caps.context,resolved,caps.profile);
    std::fprintf(stderr,"node=%d plan=%zu payload=%zu scratch=%zu stack=%zu\n",int(node.id),support.resources.plan_bytes,
                 support.resources.payload_bytes,support.resources.scratch_bytes,support.resources.stack_bytes);
}
static void print_definition_stage(const char* label,const domain::NumericProcessingGraph& graph,domain::ProcessingAdmissionLimits limits) {
    limits.max_owned_metadata_bytes=SIZE_MAX;std::size_t bytes=0;
    const auto status=domain::processing_graph_owned_bytes(graph,limits,bytes);
    std::fprintf(stderr,"%s nodes=%zu edges=%zu owned=%zu measurement_status=%d\n",label,graph.nodes.size(),graph.edges.size(),bytes,int(status));
}
static void print_preparation_definitions(Device& d,const domain::NumericProcessingGraph& source) {
    const auto& limits=d.effective.runtime.admission;
    domain::NumericProcessingGraph evaluated,values,metadata,converted,routed;
    std::vector<domain::RoutingAlias> aliases;
    auto result=domain::resolve_numeric_parameter_bindings(source,limits,evaluated,values,-1,&d.effective.runtime.preparation_values);
    std::fprintf(stderr,"bind diagnostic=%d node=%d\n",int(result.error),int(result.node));if(!result)return;
    print_definition_stage("evaluated",evaluated,limits);print_definition_stage("values",values,limits);
    result=domain::lower_numeric_metadata_outputs(values,limits,metadata,aliases,&d.effective.runtime.preparation_values);
    std::fprintf(stderr,"metadata diagnostic=%d node=%d\n",int(result.error),int(result.node));if(!result)return;
    print_definition_stage("metadata",metadata,limits);
    result=domain::lower_dtype_edges(metadata,limits,converted);
    std::fprintf(stderr,"dtype diagnostic=%d node=%d\n",int(result.error),int(result.node));if(!result)return;
    print_definition_stage("converted",converted,limits);
    result=domain::lower_routing_points(converted,limits,routed,aliases);
    std::fprintf(stderr,"routing diagnostic=%d node=%d\n",int(result.error),int(result.node));if(!result)return;
    print_definition_stage("routed",routed,limits);
}
static void print_prepare_refusal(Device& d,Status status){
    if(status==Status::ok||!d.service)return;
    std::fprintf(stderr,"initial stage: working=%d running=%d control=%d control_error=%d local_session=%llu\n",int(bool(d.state.applied_numeric)),int(d.executor&&d.executor->running()),int(bool(d.control)),d.control?int(d.control->error()):-1,static_cast<unsigned long long>(d.local.session));
    graph_core::ProcessingDTO probe;probe.numeric=embedded_support::default_processing_graph(d.profile,StreamId);
    auto envelope_limits=d.control_limits();envelope_limits.wire_bytes=envelope_limits.arena_bytes=16*1024;
    const auto envelope=nc::reply_envelope_fits(*probe.numeric,envelope_limits,d.advertised);
    std::fprintf(stderr,"expanded reply measurement status=%d wire=%zu scratch=%zu arena=%zu text=%zu\n",int(envelope.status),envelope.required_wire,envelope.required_scratch,envelope.required_arena,envelope.required_text);
    print_preparation_definitions(d,*probe.numeric);
    const auto reply=d.submit(graph_core::PrepareProcessing{&probe});
    std::fprintf(stderr,"prepare status=%d control=%d validation=%d node=%d\n",int(reply.status),int(reply.error),int(reply.numeric_validation.error),int(reply.numeric_validation.node));
    for(const auto& node:probe.numeric->nodes)print_node_support(d,node);
}
static Status prepare_host_bootstrap(Device& d){
    // Fake-IDF executes on the host stack. Reserve a truthful host fixture budget;
    // the configured acquisition stack is not physically executed by the host fixture.
    d.profile.task_stack_bytes=96*1024;
    d.effective=embedded_support::device_profile(d.profile);
    return d.prepare();
}
static void print_floor_assessment(Device& d) {
    Device::StockGraphBudget budget;const auto measured=d.stock_graph_budget(budget);
    std::fprintf(stderr,"floor assessment measured=%d initial_peak=%zu detached_peak=%zu metadata_minimum=%zu task_stack=%zu runtime_remaining=%zu metadata_remaining=%zu M=%zu memory=%zu CONTROL=%zu/%zu\n",
        int(measured),budget.initial_peak,budget.detached_peak,budget.metadata_bytes,d.profile.task_stack_bytes,d.effective.runtime.resources.max_peak_bytes,
        d.effective.runtime.admission.max_owned_metadata_bytes,d.graph_metadata_ceiling,d.profile.memory_bytes,ControlWire,ControlArena);
}
static int graph_control_budget(const Device& d) {
    const auto snapshot=graph_core::control_snapshot_bytes(d.caps);CHECK(snapshot);
    const auto metadata=d.caps.numeric->runtime.admission.max_owned_metadata_bytes;
    CHECK(metadata>0 && metadata==d.graph_metadata_ceiling);
    CHECK(metadata<=GraphMetadataBytes);
    CHECK(metadata==d.effective.runtime.admission.max_owned_metadata_bytes);
    CHECK(*snapshot==d.caps.control.max_replay_bytes_per_session);
    CHECK(*snapshot*d.slots_.size()==d.caps.control.max_replay_bytes_total);
    auto fixed=d.caps;fixed.numeric->runtime.admission.max_owned_metadata_bytes=0;
    const auto fixed_snapshot=graph_core::control_snapshot_bytes(fixed);CHECK(fixed_snapshot);
    CHECK(*snapshot-*fixed_snapshot==2*metadata);
    CHECK(d.profile.control_bytes>=2*(d.slots_.size()+1)*metadata);
    CHECK(d.effective.runtime.resources.max_peak_bytes>=metadata);
    CHECK(d.profile.control_bytes<d.profile.memory_bytes);
    return 0;
}
static int heap_device_inline_alignment() {
    const auto check=[](const Device& value) {
        CHECK(reinterpret_cast<std::uintptr_t>(&value)%alignof(Device)==0);
        CHECK(reinterpret_cast<std::uintptr_t>(value.buffers.decoded.data())%8==0);
        return 0;
    };
    auto owned=std::make_unique<Device>();
    CHECK(check(*owned)==0);
    std::unique_ptr<Device> nothrow_owned{new(std::nothrow)Device};
    CHECK(nothrow_owned && check(*nothrow_owned)==0);
    return 0;
}
static int cold_workspace_lease_contract() {
    ColdWorkspace workspace;
    std::array<std::byte,1> previous{};
    std::span<std::byte> lease=previous;
    CHECK(workspace.acquire(1,lease)==Status::exhausted && lease.empty());
    constexpr auto requested=alignof(std::max_align_t)+3;
    CHECK(workspace.prepare(requested)==Status::ok);
    CHECK(workspace.bytes==requested && workspace.storage);
    CHECK(workspace.acquire(requested,lease)==Status::ok && lease.size()==requested);
    CHECK(reinterpret_cast<std::uintptr_t>(lease.data())%alignof(std::max_align_t)==0);
    CHECK(lease.data()==reinterpret_cast<std::byte*>(workspace.storage.get()));
    lease=previous;
    CHECK(workspace.acquire(1,lease)==Status::would_block && lease.empty());
    workspace.release();
    CHECK(workspace.acquire(requested+1,lease)==Status::exhausted && lease.empty());
    CHECK(!workspace.leased);
    CHECK(workspace.acquire(0,lease)==Status::ok && lease.empty() && workspace.leased);
    workspace.release();
    CHECK(workspace.prepare(2*requested)==Status::ok && workspace.bytes==2*requested);
    CHECK(workspace.acquire(2*requested,lease)==Status::ok && lease.size()==2*requested);
    CHECK(reinterpret_cast<std::uintptr_t>(lease.data())%alignof(std::max_align_t)==0);
    workspace.release();
    CHECK(workspace.prepare(std::numeric_limits<std::size_t>::max())==Status::exhausted);
    CHECK(!workspace.storage);
    CHECK(workspace.acquire(1,lease)==Status::exhausted && lease.empty() && !workspace.leased);
    CHECK(workspace.prepare(requested)==Status::ok);
    CHECK(workspace.acquire(requested,lease)==Status::ok);
    workspace.release();
    return 0;
}
static int raw_budget_preserves_acquisition_stack() {
    if constexpr(Spectral)return 0;
    Device d;
    d.profile.task_stack_bytes=96*1024;
    d.configure_runtime();
    const auto snapshot=d.reserve_control_snapshots(0);CHECK(snapshot);
    auto config=d.session_config();
    const auto storage=nc::Session::storage_requirements(config);CHECK(storage);
    auto cold=std::max(sizeof(Device::PersistenceBuffers),storage->external_staging_bytes);
    d.charge_control_storage(storage->persistent_bytes,cold,*snapshot);
    const auto fixed=d.profile.memory_bytes-d.effective.runtime.admission.max_owned_metadata_bytes;
    d.configure_runtime();
    Device::StockGraphBudget assessment;CHECK(d.stock_graph_budget(assessment));
    const auto replacement=assessment.detached_peak;
    d.profile.memory_bytes=fixed+replacement+4*GraphMetadataBytes;
    CHECK(d.prepare_control_budget(config,cold)==Status::ok);
    CHECK(graph_control_budget(d)==0);
    CHECK(!d.executor && !d.service && !d.control && !d.nvs_handle);
    CHECK(d.effective.runtime.resources.max_peak_bytes>=replacement);
    d.profile.memory_bytes=fixed+assessment.initial_peak+4*assessment.metadata_bytes-1;
    std::size_t cold_bytes=0;
    CHECK(d.prepare_control_budget(config,cold_bytes)==Status::exhausted);
    CHECK(!d.executor && !d.service && !d.control && !d.nvs_handle);
    return 0;
}
static int bounded_raw_replacement(Device& d,bool enabled) {
    auto graph=*d.state.applied_numeric;
    graph.graph_id=enabled?"bounded-normal":"bounded-disabled";
    const auto converter=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& node){return node.kind=="Converter";});
    CHECK(converter!=graph.nodes.end());converter->enabled=enabled;
    const auto before=d.state.graph_revision;
    graph_core::ProcessingDTO dto;dto.numeric=graph;
    auto reply=d.submit(graph_core::PrepareProcessing{&dto});
    CHECK(reply.accepted && reply.prepared_token && d.state.graph_revision==before);
    reply=d.submit(graph_core::ApplyProcessing{reply.prepared_token,graph.graph_id});
    CHECK(reply.accepted && d.state.graph_revision>before && d.executor->running());
    CHECK(d.state.applied_numeric && graph_core::same_numeric_processing_graph(*d.state.applied_numeric,graph));
    CHECK(writes==0);
    return 0;
}
static int bounded_raw_replacement_policy() {
    Device d;d.profile.task_stack_bytes=96*1024;d.configure_runtime();
    const auto snapshot=d.reserve_control_snapshots(0);CHECK(snapshot);
    auto config=d.session_config();const auto storage=nc::Session::storage_requirements(config);CHECK(storage);
    const auto cold=std::max(sizeof(Device::PersistenceBuffers),storage->external_staging_bytes);
    d.charge_control_storage(storage->persistent_bytes,cold,*snapshot);
    const auto fixed=d.profile.memory_bytes-d.effective.runtime.admission.max_owned_metadata_bytes;
    d.configure_runtime();Device::StockGraphBudget assessment;CHECK(d.stock_graph_budget(assessment));
    const auto replacement=assessment.detached_peak;
    // This host ABI uses measured fixed storage and a finite four-DTO allowance;
    // it does not model the ESP heap or execute on its 32KiB acquisition stack.
    d.profile.memory_bytes=fixed+replacement+4*GraphMetadataBytes;
    const auto status=d.prepare();if(status!=Status::ok){print_floor_assessment(d);print_prepare_refusal(d,status);}
    CHECK(status==Status::ok);
    CHECK(d.effective.runtime.resources.max_peak_bytes>=replacement);
    CHECK(graph_control_budget(d)==0);
    CHECK(bounded_raw_replacement(d,false)==0);
    CHECK(bounded_raw_replacement(d,true)==0);
    std::printf("bounded host RAW replacement: memory=%zu runtime_peak=%zu assessed_floor=%zu metadata=%zu disabled+normal PASS\n",
        d.profile.memory_bytes,d.effective.runtime.resources.max_peak_bytes,replacement,d.graph_metadata_ceiling);
    return 0;
}
static int uart_driver_threshold_contract() {
#ifdef CONFIG_STREAMER_UART
    Device d;WorkerConnection connection{d};
#ifdef CONFIG_STREAMER_UART_RX_FULL_THRESHOLD
    constexpr auto threshold=CONFIG_STREAMER_UART_RX_FULL_THRESHOLD;
#else
    constexpr auto threshold=120;
#endif
    uart_setup_calls.clear();connection.initialize_uart();
    CHECK(connection.events && uart_setup_calls==std::vector<int>({1,threshold}));
    connection.events=nullptr;uart_setup_calls.clear();
    CHECK(connection.ensure_uart_driver());
    CHECK(connection.events && uart_setup_calls==std::vector<int>({1,threshold}));
    connection.events=nullptr;uart_setup_calls.clear();fail_uart_install=true;
    CHECK(!connection.install_uart_driver() && !connection.events);
    CHECK(uart_setup_calls==std::vector<int>({1}));fail_uart_install=false;
    uart_setup_calls.clear();fail_uart_threshold=true;connection.initialize_uart();
    CHECK(!connection.events && uart_setup_calls==std::vector<int>({1,threshold,-1}));
    uart_setup_calls.clear();connection.reconnect_at=0;
    CHECK(!connection.ensure_uart_driver());
    CHECK(!connection.events && uart_setup_calls==std::vector<int>({1,threshold,-1}));
    fail_uart_threshold=false;uart_setup_calls.clear();connection.reconnect_at=0;
    CHECK(connection.ensure_uart_driver() && connection.events);
    CHECK(uart_setup_calls==std::vector<int>({1,threshold}));
#endif
    return 0;
}
static int bootstrap_initial(Device& d){
const auto status=prepare_host_bootstrap(d);std::fprintf(stderr,"host fixture bootstrap status=%d spectral=%d fft=%u\n",int(status),int(Spectral),unsigned(FftSize));
        if(status!=Status::ok)print_floor_assessment(d);
        std::fprintf(stderr,"host fixture budget memory=%zu control=%zu adapter=%zu pool=%zu runtime_peak=%zu replay=%zu cold=%zu device=%zu\n",
            d.profile.memory_bytes,d.profile.control_bytes,d.profile.adapter_bytes,d.profile.queue_frames*d.profile.max_frame_bytes,
            d.effective.runtime.resources.max_peak_bytes,d.caps.control.max_replay_bytes_per_session,d.cold.bytes,sizeof(Device));
        print_host_model(d);
        print_prepare_refusal(d,status);
        CHECK(status==Status::ok);
        CHECK(graph_control_budget(d)==0);
        CHECK(d.control->state()!=nc::SessionState::Failed);CHECK(d.state.applied_numeric);CHECK(d.state.run_requested);CHECK(writes==0);
        std::printf("memory=%zu control=%zu adapter=%zu pool=%zu runtime_peak=%zu replay=%zu cold=%zu device=%zu\n",
            d.profile.memory_bytes,d.profile.control_bytes,d.profile.adapter_bytes,d.profile.queue_frames*d.profile.max_frame_bytes,
            d.effective.runtime.resources.max_peak_bytes,d.caps.control.max_replay_bytes_per_session,d.cold.bytes,sizeof(Device));

 return 0;
}
static int bootstrap_persist_budget(Device& d){
        const auto footprint=nc::reply_envelope_fits(*d.state.applied_numeric,d.control_limits(),d.advertised);CHECK(footprint);
        std::printf("BOTH_reply wire=%zu scratch=%zu arena=%zu text=%zu\n",footprint.required_wire,footprint.required_scratch,footprint.required_arena,footprint.required_text);
        control::numeric::GraphProjection persisted;auto persist_limits=test_fixture::wire_limits(d.control_limits());persist_limits.wire_bytes=Device::PersistWire;persist_limits.arena_bytes=Device::PersistArena;
        CHECK(persisted.assign(*d.state.applied_numeric,persist_limits));wire_control::Command persist;persist.id=wire_control::CommandId::Prepare;persist.graph=persisted.wire();wire_control::Message persist_message;persist_message.body=persist;
        wire_control::CborCodec cbor;wire_control::ProtobufCodec protobuf;
        for(const wire_control::Codec* codec:{static_cast<const wire_control::Codec*>(&cbor),static_cast<const wire_control::Codec*>(&protobuf)}) {
            const auto measured=codec->measure(persist_message,persist_limits);CHECK(measured);
            std::printf("persist codec=%u wire=%zu scratch=%zu arena=%zu text=%zu\n",unsigned(codec->id()),measured.required_wire,measured.required_scratch,measured.required_arena,measured.required_text);
        }
        CHECK(control_state_both(d)==0);

 return 0;
}
static frames::Status process_queued_pcm(Device& device) noexcept {
    return device.source.tick_frame([](void* user,const frames::View& frame) {
        static_cast<Device*>(user)->process(frame);
    },&device);
}
static int cutover_preserves_external_pcm(Device& d) {
    unsigned reads=0;
    auto read=[&](frames::View*) {++reads;return frames::Status::would_block;};
    d.admission_closed=true;
    const auto closed=d.acquire_external_pcm(read);
    d.admission_closed=false;
    CHECK(!closed && reads==0);
    CHECK(d.acquire_external_pcm(read)==frames::Status::would_block && reads==1);
    return 0;
}
static int bootstrap_processing(Device& d){
        CHECK(cutover_preserves_external_pcm(d)==0);
        // No binding/network: the real Device processing entrypoint still advances.
        const auto before_processing=d.processed_frames.load();
        for(unsigned i=0;i<32;++i)CHECK(process_queued_pcm(d)==frames::Status::ok);
        CHECK(d.processed_frames.load()==before_processing+32);CHECK(d.executor->running());CHECK(!d.data);

 return 0;
}
static int find_bootstrap_terminal(const domain::NumericProcessingGraph& graph,domain::NodeId& terminal_id){
    const auto terminal=std::find_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& candidate){return candidate.kind=="NetworkOutput";});
    CHECK(terminal!=graph.nodes.end());
    CHECK(std::count_if(graph.nodes.begin(),graph.nodes.end(),[](const auto& candidate){return candidate.kind=="NetworkOutput";})==1);
    CHECK(terminal->inputs.size()==1&&terminal->inputs.front().id==0);
    terminal_id=terminal->id;
    return 0;
}
static int select_queue_terminal(Device& d,domain::NodeId& terminal_id){
    if(const int failure=find_bootstrap_terminal(*d.state.applied_numeric,terminal_id);failure)return failure;
    d.selected_endpoint.store((std::uint64_t(std::uint32_t(terminal_id))<<16)|0);
    return 0;
}
static int disable_bootstrap_terminal(domain::NumericProcessingGraph& graph){
    domain::NodeId terminal_id=-1;
    if(const int failure=find_bootstrap_terminal(graph,terminal_id);failure)return failure;
    for(auto& node:graph.nodes)if(node.id==terminal_id)node.enabled=false;
    return 0;
}
static bool bootstrap_terminal_enabled(const domain::NumericProcessingGraph& graph){
    return std::any_of(graph.nodes.begin(),graph.nodes.end(),[](const auto& node){return node.kind=="NetworkOutput"&&node.enabled;});
}
static int produce_queue_frames(Device& d){
    for(unsigned i=0;i<32;++i)CHECK(process_queued_pcm(d)==frames::Status::ok);
    return 0;
}
static int verify_queue_identity(Device& d,domain::NodeId terminal_id){
    frames::OwnedFrame owned;domain::NodeId node;domain::PortId port;frames::Delivery delivery;
    CHECK(d.output_queue.pop(owned,node,port,delivery));CHECK(node==terminal_id&&port==0);
    CHECK(delivery.epoch==d.state.epoch && delivery.graph_revision==d.state.graph_revision);
    CHECK(owned.view().stamp.producer_epoch==1 && owned.view().stamp.timestamp_ticks>0);
    CHECK(d.output_queue.dropped.load()>0);CHECK(d.processing_us.load()<=d.maximum_processing_us.load()*d.processed_frames.load());
    const auto first_stamp=owned.view().stamp;
    frames::OwnedFrame next;
    while(d.output_queue.pop(next,node,port,delivery)){}
    next={};
    CHECK(produce_queue_frames(d)==0);
    CHECK(d.output_queue.pop(next,node,port,delivery));
    CHECK(next.view().stamp.discontinuity && next.view().stamp.sequence>first_stamp.sequence);
    CHECK(owned.view().stamp.sequence==first_stamp.sequence);
    while(d.output_queue.pop(next,node,port,delivery)){}
    d.selected_endpoint.store(UINT64_MAX);
    return 0;
}
static int bootstrap_queue_identity(Device& d){
    // Queue delivery identity is independent of source epoch/revision=1.
    domain::NodeId terminal_id=-1;
    if(const int failure=select_queue_terminal(d,terminal_id);failure)return failure;
    if(const int failure=produce_queue_frames(d);failure)return failure;
    return verify_queue_identity(d,terminal_id);
}
static int bootstrap_executor_frames(Device& d){
        struct Run {Device* device;frames::Limits limits;std::size_t outputs=0;bool valid=true;};
        Run run{&d,d.data_limits.frame};
        for(unsigned i=0;i<128;++i)CHECK(d.source.tick_frame([](void* user,const frames::View& source) {
            auto& run=*static_cast<Run*>(user);auto& d=*run.device;
            const auto status=d.executor->process_frame(0,domain::processing_output,source,{d.state.graph_revision,d.state.epoch},
                {nullptr,[](void* user,const frames::PortFrame& frame) {
                    auto& run=*static_cast<Run*>(user);++run.outputs;
                    frames::RetentionRequirements requirements;
                    run.valid &= frame.status==frames::Status::ok &&
                        frames::retention_requirements(frame.frame,run.limits,requirements)==frames::Status::ok;
                },nullptr,&run});
            run.valid &= status==frames::Status::ok;
        },&run)==frames::Status::ok);
        CHECK(run.valid && run.outputs>0);

 return 0;
}
static int host_spectral_refusal_status(const Device& d,const auto& reply){
    CHECK(d.profile.memory_bytes==1024*1024);
    const auto& resources=d.effective.runtime.resources;
    const auto active=d.executor->pin_preparation_base();CHECK(active && active.plan);
    const auto memory=active.plan->memory_requirements();
    std::size_t working=memory.state_bytes;
    CHECK(dataflow_runtime::numeric_operation_add_bytes(working,memory.buffer_bytes));
    CHECK(dataflow_runtime::numeric_operation_add_bytes(working,memory.scratch_bytes));
    std::size_t snapshot_peak=resources.retained_working_bytes;
    CHECK(dataflow_runtime::numeric_operation_add_bytes(snapshot_peak,active.retained_bytes()));
    CHECK(dataflow_runtime::numeric_operation_add_bytes(snapshot_peak,working));
    CHECK(dataflow_runtime::numeric_operation_add_bytes(snapshot_peak,working));
    std::printf("host64 spectral%u replacement accepted=%d status=%d control=%d live_bytes=%zu clone_peak=%zu runtime_cap=%zu\n",
        unsigned(FftSize),int(reply.accepted),int(reply.status),int(reply.error),working,snapshot_peak,resources.max_peak_bytes);
    CHECK(working>0 && working<=resources.max_peak_bytes && snapshot_peak>resources.max_peak_bytes);
    CHECK(!reply.accepted&&reply.status==Status::exhausted);
    CHECK(!reply.prepared_token&&!reply.state.own_prepared_token);
    return 0;
}
static int verify_working_replacement(Device& d,const auto& before,const auto& working,const auto* working_plan){
    CHECK(d.state.revision==before.revision&&d.state.graph_revision==before.graph_revision&&d.state.epoch==before.epoch);
    CHECK(d.state.run_requested==before.run_requested&&d.executor->running());
    CHECK(d.executor->plan()==working_plan);
    CHECK(d.state.applied_numeric&&graph_core::same_numeric_processing_graph(working,*d.state.applied_numeric));
    return 0;
}
static int host_spectral_replacement_refusal(Device& d,domain::NumericProcessingGraph& saved,const auto& reply,
    const graph_core::ControlState& before,const domain::NumericProcessingGraph& working,const dataflow_runtime::PreparedGraph* working_plan){
    if(const int failure=host_spectral_refusal_status(d,reply);failure)return failure;
    if(const int failure=verify_working_replacement(d,before,working,working_plan);failure)return failure;
    saved=working;
    std::printf("host64 spectral%u: initial preparation positive; 1MiB detached replacement exhausted atomically, old graph retained\n",unsigned(FftSize));
    return 0;
}
#ifdef ORDINARY_PROFILE
static int ordinary_replacement_admission(Device& d,domain::NumericProcessingGraph& saved,const auto& reply){
    CHECK(d.profile.memory_bytes==320*1024);CHECK(Spectral && FftSize==2048);
    if(!reply.accepted) {
        CHECK(reply.status==Status::exhausted);CHECK(d.state.run_requested && bootstrap_terminal_enabled(*d.state.applied_numeric));
        saved=*d.state.applied_numeric;
        std::puts("ordinary atomic replacement: exhausted, working graph preserved");
    }
    return 0;
}
#endif
static int replacement_admission(Device& d,domain::NumericProcessingGraph& saved,const auto& reply,
    const graph_core::ControlState& before,const domain::NumericProcessingGraph& working,const dataflow_runtime::PreparedGraph* working_plan){
    if constexpr(sizeof(void*)==8&&Spectral&&MemoryBytes==1024*1024&&(FftSize==2048||FftSize==4096))
        return host_spectral_replacement_refusal(d,saved,reply,before,working,working_plan);
    static_cast<void>(before);static_cast<void>(working);static_cast<void>(working_plan);
#ifdef ORDINARY_PROFILE
    return ordinary_replacement_admission(d,saved,reply);
#else
    static_cast<void>(d);static_cast<void>(saved);
    CHECK(reply.accepted);
    return 0;
#endif
}
static int persist_replacement(Device& d){
        CHECK(writes==0);
        const auto reply=d.submit(graph_core::ExplicitPersist{d.state.graph_revision});CHECK(reply.accepted);CHECK(writes==1);
 return 0;
}
static int bootstrap_replacement(Device& d,domain::NumericProcessingGraph& saved){
        CHECK(!d.submit(graph_core::StopProcessing{}).accepted);CHECK(!d.submit(graph_core::StartProcessing{}).accepted);
        const auto before=d.state;
        const auto working=*d.state.applied_numeric;
        const auto* working_plan=d.executor->plan();
        saved=working;
        if(const int failure=disable_bootstrap_terminal(saved);failure)return failure;
        graph_core::ProcessingDTO dto;dto.numeric=saved;auto reply=d.submit(graph_core::PrepareProcessing{&dto});
        CHECK(replacement_admission(d,saved,reply,before,working,working_plan)==0);
        if(reply.accepted){reply=d.submit(graph_core::ApplyProcessing{reply.prepared_token,saved.graph_id});CHECK(reply.accepted);}
        CHECK(persist_replacement(d)==0);
 return 0;
}
static int bootstrap_reload(const domain::NumericProcessingGraph& saved){
    {Device d;CHECK(prepare_host_bootstrap(d)==Status::ok);CHECK(d.state.applied_numeric);CHECK(graph_core::same_numeric_processing_graph(saved,*d.state.applied_numeric));CHECK(writes==1);}

    return 0;
}
static int bootstrap_memory_refusal(){
    const auto prior_opens=opens;available_memory=64*1024;
    {Device d;CHECK(prepare_host_bootstrap(d)==Status::exhausted);CHECK(!d.service);CHECK(opens==prior_opens);CHECK(writes==1);}
    return 0;
}
static int ordinary_host_refusal_admission(Device& d){
    CHECK(d.profile.memory_bytes==320*1024&&Spectral&&FftSize==2048);
    const auto status=prepare_host_bootstrap(d);
    std::fprintf(stderr,"ordinary host resource admission status=%d memory=%zu runtime_peak=%zu\n",int(status),d.profile.memory_bytes,d.effective.runtime.resources.max_peak_bytes);
    CHECK(status==Status::exhausted);
    CHECK(!d.state.applied_numeric&&!d.state.run_requested);
    CHECK(!d.executor||!d.executor->running());
    return 0;
}
static int ordinary_host_refusal_side_effects(const Device& d,unsigned prior_opens,unsigned prior_writes){
    CHECK(!d.data&&!d.control&&!d.local.session);
    CHECK(d.processed_frames.load()==0);
    CHECK(writes==prior_writes&&records.empty());
    CHECK(opens>=prior_opens&&opens<=prior_opens+1);
    return 0;
}
static int ordinary_host_resource_refusal(){
    const auto prior_opens=opens,prior_writes=writes;
    {Device d;CHECK(ordinary_host_refusal_admission(d)==0);CHECK(ordinary_host_refusal_side_effects(d,prior_opens,prior_writes)==0);}
    CHECK(closes==opens&&writes==prior_writes);
    std::puts("ordinary 320KiB host64 budget: exhausted atomically; no write, binding, execution; restore read cleaned up");
    return 0;
}
static int measure_host_spectral_initial_floor(const Device& refused) {
    // Budget the identical stock graph in a separate host fixture. The
    // original Device has already refused under its configured limit.
    Device measurement;
    measurement.profile=refused.profile;
    measurement.effective=refused.effective;
    measurement.caps.control=refused.caps.control;
    auto allowance=refused.profile;
    allowance.memory_bytes=4*1024*1024;
    const auto expanded=embedded_support::device_profile(allowance).runtime.resources;
    auto& resources=measurement.effective.runtime.resources;
    resources.max_peak_bytes=expanded.max_peak_bytes;
    resources.maximum.plan_bytes=expanded.maximum.plan_bytes;
    resources.maximum.payload_bytes=expanded.maximum.payload_bytes;
    resources.maximum.scratch_bytes=expanded.maximum.scratch_bytes;
    domain::NumericProcessingGraph original,measured;
    CHECK(embedded_support::default_processing_graph(refused.profile,StreamId,original)==Status::ok);
    CHECK(embedded_support::default_processing_graph(measurement.profile,StreamId,measured)==Status::ok);
    original.graph_id.assign(refused.caps.control.max_graph_identity_bytes,'g');
    measured.graph_id.assign(measurement.caps.control.max_graph_identity_bytes,'g');
    CHECK(graph_core::same_numeric_processing_graph(original,measured));
    CHECK(refused.caps.control.max_graph_identity_bytes==measurement.caps.control.max_graph_identity_bytes);
    std::size_t original_dto=0;
    CHECK(domain::processing_graph_owned_bytes(original,refused.effective.runtime.admission,original_dto)==Status::ok);
    Device::StockGraphBudget assessed;const auto available=measurement.stock_graph_budget(assessed);
    const auto original_cap=refused.effective.runtime.resources.max_peak_bytes;
    const auto measurement_cap=measurement.effective.runtime.resources.max_peak_bytes;
    std::printf("host64 spectral%u stock measured=%d initial_peak=%zu dto_bytes=%zu original_cap=%zu measurement_cap=%zu\n",
        unsigned(FftSize),int(available),assessed.initial_peak,assessed.metadata_bytes,original_cap,measurement_cap);
    CHECK(available && assessed.initial_peak>0 && original_dto>0 && assessed.metadata_bytes==original_dto);
    CHECK(assessed.initial_peak+4*assessed.metadata_bytes>original_cap);
    CHECK(!measurement.executor && !measurement.service && !measurement.nvs_handle);
    return 0;
}
static int host_spectral_initial_refusal() {
    const auto prior_opens=opens,prior_writes=writes;
    {
        Device d;CHECK(prepare_host_bootstrap(d)==Status::exhausted);
        CHECK(d.profile.memory_bytes==1024*1024 && !d.executor && !d.service);
        CHECK(!d.state.applied_numeric && !d.state.run_requested && !d.nvs_handle);
        CHECK(!d.data && !d.pending_subscription && !d.control && !d.local.session);
        CHECK(measure_host_spectral_initial_floor(d)==0);
        CHECK(d.processed_frames.load()==0 && writes==prior_writes && records.empty());
    }
    CHECK(closes==opens && opens==prior_opens);
    std::puts("host64 spectral4096/1MiB: initial floor plus mandatory DTO owners refused before runtime/NVS; no execution/binding/persist");
    return 0;
}
static int rejected_uart_profile_releases_device() {
    const auto before_opens=opens,before_closes=closes,before_writes=writes;
    for(unsigned attempt=0;attempt<4;++attempt) {
        device=std::make_unique<Device>();
        device->profile.spectral=false;
        device->profile.link=embedded_support::Link::uart_8n1;
        device->profile.sample_rate=8000;
        device->profile.block_samples=256;
        device->profile.packet_payload_capacity=1024;
        device->profile.uart_baud=921600;
        const auto admission=embedded_support::admit(device->profile,9);
        CHECK(admission.status==Status::exhausted);
        CHECK(admission.required_bytes_per_second>admission.allowed_bytes_per_second);
        CHECK(device->prepare()==Status::exhausted);
        CHECK(!device->executor && !device->lifecycle && !device->service && !device->control);
        CHECK(!device->nvs_handle && !device->cold.storage);
        device.reset();
        CHECK(!device && !acquisition_stack && !task_stack);
    }
    CHECK(opens==before_opens && closes==before_closes && writes==before_writes);
    std::puts("921600-baud RAW admission refusal: repeated heap-owned Device cleanup completed before runtime/NVS/tasks");
    return 0;
}
static int control_task_startup_failure() {
    device=std::make_unique<Device>();
    CHECK(prepare_task_storage());
    fail_control_task=true;
    start_tasks();
    fail_control_task=false;
    CHECK(deleted_quiescent_producer && !device && !acquisition_stack && !task_stack);
#ifdef BARELIEF_STREAMER_READY_WORKER
    CHECK(startup.control_creation_failed && startup.completed_to_live_producer && startup.worker_deleted);
#endif
    acquisition_stopped.store(false);
    acquisition_stopping.store(false);
    return 0;
}
int main(){
 CHECK(uart_driver_threshold_contract()==0);
 CHECK(heap_device_inline_alignment()==0);
 CHECK(cold_workspace_lease_contract()==0);
 CHECK(raw_budget_preserves_acquisition_stack()==0);
#ifdef BOUNDED_RAW_REPLACEMENT_PROFILE
 return bounded_raw_replacement_policy();
#endif
 CHECK(rejected_uart_profile_releases_device()==0);
 CHECK(control_task_startup_failure()==0);
#ifdef BARELIEF_STREAMER_READY_WORKER
 return 0;
#else
#ifdef ORDINARY_PROFILE
 constexpr bool ordinary_host_budget_refusal=sizeof(void*)==8;
#else
 constexpr bool ordinary_host_budget_refusal=false;
#endif
 if(ordinary_host_budget_refusal)return ordinary_host_resource_refusal();
 if(sizeof(void*)==8 && Spectral && FftSize==4096 && MemoryBytes==1024*1024)return host_spectral_initial_refusal();
 domain::NumericProcessingGraph saved;
 {Device d;
  CHECK(bootstrap_initial(d)==0);CHECK(bootstrap_persist_budget(d)==0);
  CHECK(bootstrap_processing(d)==0);CHECK(bootstrap_queue_identity(d)==0);CHECK(bootstrap_executor_frames(d)==0);
  CHECK(subscription_replacement(d)==0);
  CHECK(bootstrap_replacement(d,saved)==0);
 }
    CHECK(bootstrap_reload(saved)==0);
    CHECK(bootstrap_memory_refusal()==0);
    return 0;
#endif
}
