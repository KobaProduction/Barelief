#include "numeric_operation_lifecycle_fixture.h"
#include <bit>
#include <cstring>
#include <limits>
#include <new>

namespace {
using namespace operation_lifecycle;
std::size_t allocations=0;
std::uint64_t golden_signature=1469598103934665603ull;
constexpr std::array<float,4> samples{1,2,3,4};
constexpr std::array<float,3> centers{100,200,400};
std::array<float,12> weights(float gain=1) {
    return {gain,-0.f,0,std::numeric_limits<float>::denorm_min(),0,0,1,0,0,.5f,0,.25f};
}
OwnedProcessingContract matrix_input_contract() {
    const auto source=contract(DType::Float32,4);auto value=std::get<NumericContract>(source.view());
    value.shape={Rank::Matrix,{Axis::Declared,Axis::Component},{{{0,2},{4,4}}}};
    OwnedProcessingContract result;require(own_processing_contract(value,profile().admission.frame,65536,result)==Status::ok,"own variable matrix input");
    return result;
}
ConfiguredProcessingNode projection_node(float gain=1,bool matrix=false) {
    ConfiguredProcessingNode node;node.id=10;node.kind="FilterMatrixProjection";
    node.inputs={{0,PortDirection::Input,matrix?matrix_input_contract():contract(DType::Float32,4)}};
    const auto matrix_weights=weights(gain);
    node.parameters=TransformProcessingParameters{{{"weights",NumericArray{std::vector<float>(matrix_weights.begin(),matrix_weights.end())}},
        {"centers_hz",NumericArray{std::vector<float>(centers.begin(),centers.end())}},{"compensated",false}}};
    std::vector<OwnedProcessingContract> outputs;
    require(common_operation_output_contracts(node,std::get<NumericContract>(node.inputs[0].contract.view()),outputs)==Status::ok,"derive projection contracts");
    for(std::size_t i=0;i<outputs.size();++i)node.outputs.push_back({PortId(i),PortDirection::Output,std::move(outputs[i])});
    return node;
}
struct ProjectionFixture:Operation {
    explicit ProjectionFixture(float gain=1,bool matrix=false):Operation(projection_node(gain,matrix)) {
        for(std::size_t port=0;port<node.outputs.size();++port){
            const auto& shape=output_contracts[port].shape;
            const auto columns=std::size_t(shape.extents[1].maximum);
            output_planes[port][0]={0,{sizeof(float)*columns,shape.rank==Rank::Matrix?sizeof(float):0}};
            output_storage[port].value.actual={std::size_t(shape.extents[0].maximum),columns};
        }
    }
    void matrix_layout(std::size_t offset,std::size_t row_stride,std::size_t column_stride,std::size_t oldest=0) {
        output_planes[1][0]={offset,{row_stride,column_stride}};
        output_storage[1].value.ring=oldest?RingRows{3,oldest,{}}:RingRows{};
    }
    void poison() {
        for(auto& buffer:buffers)buffer.bytes.fill(std::byte{0xa5});
    }
    NumericOperationInput frame() {return input(0,std::span<const float>(samples));}
    DataFrameView runtime_frame(std::uint64_t sequence) const {
        const FrameStamp stamp{sequence,4,2,5,6,3,123,"projection-test",true,true,11,4,8,true,{1,10},true};
        return {stamp,NumericView{&runtime_input,std::as_bytes(std::span(samples)),input_planes[0],{samples.size(),1}}};
    }
private:
    const NumericContract runtime_input=std::get<NumericContract>(node.inputs[0].contract.view());
};
template<class View> void equal_bits(const View& view,std::size_t row,std::size_t column,float expected) {
    float actual=0;require(load_element(view,{0,row,column},actual)==Status::ok,"read complete projection output");
    require(std::bit_cast<std::uint32_t>(actual)==std::bit_cast<std::uint32_t>(expected),"projection output preserves exact Float32 bits");
    golden_signature=(golden_signature^std::bit_cast<std::uint32_t>(actual))*1099511628211ull;
}
template<class View> void check_port_values(std::size_t port,const View& view,float gain=1) {
    require(view.actual==std::array<std::size_t,2>{3,port==1?4u:1u},"all projection output shapes preserved");
    if(port==1){
        const auto expected=weights(gain);
        for(std::size_t row=0;row<3;++row)for(std::size_t column=0;column<4;++column)equal_bits(view,row,column,expected[row*4+column]);
    }else{
        const auto expected=port==0?std::array<float,3>{gain,3,2}:centers;
        for(std::size_t row=0;row<3;++row)equal_bits(view,row,0,expected[row]);
    }
}
void check_port(std::size_t port,const NumericView& view,const FrameStamp& stamp,float gain=1) {
    require(stamp.available && stamp.epoch==2 && stamp.producer_epoch==3 && stamp.generation==4 &&
        stamp.graph_revision==5 && stamp.source_sequence==6,"all ports preserve producer lineage");
    check_port_values(port,view,gain);
    require(stamp.stream_id=="projection-test","all projection ports retain the input stream identity");
    if(port){
        require(view.contract->clock.domain.empty() && stamp.timestamp_ticks==0 && !stamp.has_sample_interval,
            "unclocked projection metadata carries no physical timestamp");
        return;
    }
    require(stamp.timestamp_ticks==123 && stamp.has_sample_interval && stamp.sample_begin==11 && stamp.sample_count==4,
        "projected values retain source timing");
    require(view.coordinates.axes[0].size()==24,"projection retains explicit frequency coordinates");
    for(std::size_t row=0;row<3;++row){
        std::uint64_t bits=0;for(std::size_t byte=0;byte<8;++byte)bits|=std::uint64_t(std::to_integer<unsigned char>(view.coordinates.axes[0][row*8+byte]))<<(8*byte);
        require(std::bit_cast<double>(bits)==centers[row],"explicit coordinates equal declared centers");
    }
}
void check_outputs(ProjectionFixture& fixture,float gain=1) {
    for(std::size_t port=0;port<3;++port){
        const auto& output=fixture.output_storage[port];require(output.status==Status::ok,"every projection port published");
        check_port_values(port,output.value.view(),gain);
    }
}
void process_checked(ProjectionFixture& fixture,PreparedNumericOperation& processor) {
    auto input=fixture.frame();const auto before=allocations;
    require(processor.process(std::span(&input,1),fixture.outputs(),{})==Status::ok,"process exact projection fixture");
    require(allocations==before,"projection processing performs no C++ heap allocation");
    for(const auto& output:fixture.outputs())require(output.status==Status::ok,"all ports published for this invocation");
}
void layouts_and_repeated_publication() {
    const std::array<std::array<std::size_t,4>,5> layouts{{{0,16,4,0},{16,16,4,0},{8,24,4,0},{16,40,8,0},{8,16,4,1}}};
    for(const auto& layout:layouts){
        ProjectionFixture fixture;fixture.matrix_layout(layout[0],layout[1],layout[2],layout[3]);
        for(std::uint64_t sequence=7;sequence<10;++sequence){
            fixture.poison();process_checked(fixture,*fixture.processor);check_outputs(fixture);
            for(std::size_t byte=0;byte<layout[0];++byte)require(fixture.buffers[1].bytes[byte]==std::byte{0xa5},"matrix copy preserves prefix guard bytes");
        }
    }
}
void clone_reset_and_new_storage() {
    ProjectionFixture original;process_checked(original,*original.processor);check_outputs(original);
    auto cloned=original.processor->clone();ProjectionFixture replacement;
    replacement.matrix_layout(32,16,4);replacement.poison();
    process_checked(replacement,*cloned);check_outputs(replacement);
    cloned->reset();replacement.matrix_layout(16,24,4);replacement.poison();
    process_checked(replacement,*cloned);check_outputs(replacement);
    original.poison();process_checked(original,*original.processor);check_outputs(original);
}
void rejection_and_recovery() {
    ProjectionFixture fixture;auto input=fixture.frame();
    fixture.output_storage[1].value.storage=std::span(fixture.buffers[1].bytes).first(47);
    require(fixture.processor->process(std::span(&input,1),fixture.outputs(),{})==Status::incompatible_contract,"short output storage rejected before writes");
    for(const auto& out:fixture.outputs())require(out.status==Status::unavailable,"failed call invalidates all ports");
    fixture.output_storage[1].value.storage=fixture.buffers[1].bytes;
    fixture.matrix_layout(0,8,4);
    require(fixture.processor->process(std::span(&input,1),fixture.outputs(),{})==Status::incompatible_contract,"overlapping matrix rows rejected");
    fixture.matrix_layout(0,16,4);auto invalid=samples;invalid[0]=std::numeric_limits<float>::quiet_NaN();
    input=fixture.input(0,std::span<const float>(invalid));
    require(fixture.processor->process(std::span(&input,1),fixture.outputs(),{})==Status::invalid_argument,"nonfinite input retains finite-domain rejection");
    input=fixture.frame();input.status=Status::unavailable;
    require(fixture.processor->process(std::span(&input,1),fixture.outputs(),{})==Status::unavailable,"unavailable source retains status");
    fixture.poison();process_checked(fixture,*fixture.processor);check_outputs(fixture);
}
void disabled_and_changed_configuration() {
    ProjectionFixture fixture;auto input=fixture.frame();
    require(fixture.processor->process(std::span(&input,1),fixture.outputs(),{NumericOperationEvent::Continue,false,false})==Status::ok,"disabled projection preserves typed zero outputs");
    for(const auto& output:fixture.outputs()){
        require(output.status==Status::ok,"disabled port still published");
        for(std::size_t row=0;row<output.value.actual[0];++row)for(std::size_t column=0;column<output.value.actual[1];++column)equal_bits(output.value.view(),row,column,0);
    }
    fixture.poison();process_checked(fixture,*fixture.processor);check_outputs(fixture);
    ProjectionFixture changed(2);changed.poison();process_checked(changed,*changed.processor);check_outputs(changed,2);
}
void zero_input_preserves_metadata() {
    ProjectionFixture fixture;std::array<float,4> zero{};auto input=fixture.input(0,std::span<const float>(zero));
    fixture.poison();const auto before=allocations;
    require(fixture.processor->process(std::span(&input,1),fixture.outputs(),{})==Status::ok,"zero source remains a valid projection frame");
    require(allocations==before,"zero projection does not allocate");
    for(std::size_t row=0;row<3;++row)equal_bits(fixture.output_storage[0].value.view(),row,0,0);
    for(std::size_t port=1;port<3;++port)check_port_values(port,fixture.output_storage[port].value.view());
    input.value.actual[0]=0;
    require(fixture.processor->process(std::span(&input,1),fixture.outputs(),{})==Status::invalid_argument,"empty fixed-width input is still rejected");
}
void matrix_rows_and_empty_extent() {
    ProjectionFixture fixture(1,true);const std::array<float,8> values{1,2,3,4,2,4,6,8};
    const PlaneLayout plane{0,{16,4}};auto input=fixture.frame();
    input.value={&fixture.input_contracts[0],std::as_bytes(std::span(values)),{&plane,1},{2,4}};
    const auto before=allocations;
    require(fixture.processor->process(std::span(&input,1),fixture.outputs(),{})==Status::ok,"matrix projection processes both logical rows");
    require(allocations==before,"matrix projection remains allocation-free");
    require(fixture.output_storage[0].value.actual==std::array<std::size_t,2>{2,3},"matrix output retains row and band extents");
    const std::array<float,6> expected{1,3,2,2,6,4};
    for(std::size_t row=0;row<2;++row)for(std::size_t column=0;column<3;++column)equal_bits(fixture.output_storage[0].value.view(),row,column,expected[row*3+column]);
    for(std::size_t port=1;port<3;++port)check_port_values(port,fixture.output_storage[port].value.view());
    input.value.actual[0]=0;fixture.poison();
    require(fixture.processor->process(std::span(&input,1),fixture.outputs(),{})==Status::ok,"empty variable matrix is available with metadata");
    require(fixture.output_storage[0].status==Status::ok && fixture.output_storage[0].value.actual[0]==0,"empty matrix output does not invent rows");
    for(std::size_t port=1;port<3;++port)check_port_values(port,fixture.output_storage[port].value.view());
}
struct RuntimeCapture {
    std::array<std::size_t,3> calls{};float gain=1;
    static void output(void* user,const NumericPortFrameView& event) {
        if(event.identity.node!=10)return;
        auto& capture=*static_cast<RuntimeCapture*>(user);
        require(event.identity.port<3 && event.status==Status::ok,"runtime publishes every typed projection output");
        check_port(event.identity.port,std::get<NumericView>(event.frame.payload),event.frame.stamp,capture.gain);
        ++capture.calls[event.identity.port];
    }
};
void push(GraphExecutor& executor,ProjectionFixture& fixture,RuntimeCapture& capture,std::uint64_t sequence) {
    const auto input=fixture.runtime_frame(sequence);const auto before=allocations;
    require(executor.process_numeric_ports(1,input,{},{RuntimeCapture::output,nullptr,nullptr,&capture})==Status::ok,"process runtime projection graph");
    require(allocations==before,"runtime projection publication performs no C++ heap allocation");
}
void real_apply_rebinds_outputs() {
    ProjectionFixture fixture;auto graph=graph_for(fixture.node);auto p=profile();GraphExecutor executor(p);RuntimeCapture capture;
    application::PreparedExecution first;require(executor.prepare_numeric(graph,{p.admission,p.resources},first)==Status::ok,"prepare real projection graph");
    require(executor.apply(std::move(first))==Status::ok,"apply real projection graph");push(executor,fixture,capture,7);
    application::PreparedExecution pending;require(executor.prepare_numeric(graph,{p.admission,p.resources},pending)==Status::ok,"prepare replacement while original lives");
    push(executor,fixture,capture,8);require(executor.apply(std::move(pending))==Status::ok,"real Apply replaces runtime output owners");push(executor,fixture,capture,9);
    graph=graph_for(projection_node(2));application::PreparedExecution changed;
    require(executor.prepare_numeric(graph,{p.admission,p.resources},changed)==Status::ok,"prepare changed explicit weights");
    require(executor.apply(std::move(changed))==Status::ok,"Apply changed projection configuration");capture.gain=2;push(executor,fixture,capture,10);
    require(capture.calls==std::array<std::size_t,3>{4,4,4},"all three ports publish on all frames across Apply");
}
}
void* operator new(std::size_t bytes) {++allocations;if(auto* pointer=std::malloc(bytes?bytes:1))return pointer;throw std::bad_alloc();}
void operator delete(void* pointer) noexcept {std::free(pointer);}
void operator delete(void* pointer,std::size_t) noexcept {std::free(pointer);}
void* operator new[](std::size_t bytes) {return ::operator new(bytes);}
void operator delete[](void* pointer) noexcept {::operator delete(pointer);}
void operator delete[](void* pointer,std::size_t) noexcept {::operator delete(pointer);}
int main() {
    layouts_and_repeated_publication();clone_reset_and_new_storage();rejection_and_recovery();
    disabled_and_changed_configuration();zero_input_preserves_metadata();matrix_rows_and_empty_extent();real_apply_rebinds_outputs();
    std::printf("projection transport: 7 scenarios PASS; exact three-port values, coordinates, lineage, lifecycle and no hot C++ allocation; golden=%016llx\n",static_cast<unsigned long long>(golden_signature));
}
