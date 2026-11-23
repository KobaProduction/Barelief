#include <embedded_support/synthetic_pipeline.h>
#include <graph_core/detail/frame_bridge.h>
#include <domain/numeric/contracts.h>
#include <domain/signal/contracts.h>
#include <cmath>
#include <numbers>
#include <limits>
namespace embedded_support {
using namespace signal_contracts;
namespace nd=graph_core::data_exchange;
namespace {
NumericContract source_contract(const Profile& p) noexcept {
    static constexpr std::array<std::uint32_t,2> channels{0,1};
    NumericContract pcm;pcm.dtype=DType::Float32;pcm.semantic=Semantic::PCM;pcm.quantity=Quantity::Amplitude;
    pcm.unit=NumericUnit::NormalizedAmplitude;pcm.channel_order=std::span(channels).first(p.channels);
    pcm.shape.rank=Rank::Vector;pcm.shape.axes={Axis::Sample,Axis::None};
    pcm.shape.extents={ExtentBounds{1,p.block_samples},ExtentBounds{1,1}};
    pcm.clock={"embedded-source",{1,p.sample_rate},p.sample_rate};return pcm;
}
Status append_window_length(domain::NumericProcessingGraph& graph,domain::OwnedProcessingContract& scalar) {
    domain::ConfiguredProcessingNode length;length.id=7;length.kind="ArrayLength";
    length.parameters=domain::TransformProcessingParameters{};
    length.inputs={{0,domain::PortDirection::Input,graph.nodes[1].outputs[0].contract}};
    auto status=domain::numeric_metadata_output_contract(std::get<NumericContract>(length.inputs[0].contract.view()),false,scalar);
    if(status!=Status::ok)return status;
    length.outputs={{0,domain::PortDirection::Output,scalar}};
    graph.nodes.push_back(std::move(length));graph.edges.push_back({1,7,0,0});
    return Status::ok;
}
void connect_window_product(domain::NumericProcessingGraph& graph,domain::OwnedProcessingContract values) {
    graph.nodes[2].inputs.push_back({1,domain::PortDirection::Input,values});
    graph.nodes[3].inputs.push_back({domain::window_coefficients_input,domain::PortDirection::Input,std::move(values)});
    graph.edges.push_back({8,2,0,1});
    graph.edges.push_back({8,3,0,domain::window_coefficients_input});
}
Status append_window_coefficients(domain::NumericProcessingGraph& graph,const Profile& profile) {
    domain::OwnedProcessingContract scalar;
    auto status=append_window_length(graph,scalar);if(status!=Status::ok)return status;
    domain::ConfiguredProcessingNode coefficients;coefficients.id=8;coefficients.kind="WindowFunction";
    coefficients.parameters=domain::TransformProcessingParameters{{{"size",NumericLiteral{std::uint64_t{profile.fft_size}}},{"function",std::string{"hann"}}}};
    coefficients.inputs={{0,domain::PortDirection::Input,scalar}};
    domain::OwnedProcessingContract values;
    status=domain::array_generator_output_contract(coefficients,std::get<NumericContract>(scalar.view()),values);
    if(status!=Status::ok)return status;
    coefficients.outputs={{0,domain::PortDirection::Output,values}};
    graph.nodes.push_back(std::move(coefficients));graph.edges.push_back({7,8,0,0});
    connect_window_product(graph,std::move(values));return Status::ok;
}
struct GraphComposition {
    const Profile& profile;
    domain::ProcessingAdmissionLimits limits;
    domain::NumericProcessingGraph graph;
    domain::ConfiguredProcessingNode fourier;
    Status port(domain::ConfiguredProcessingNode& node,domain::PortDirection direction,const NumericContract* contract) {
        if(!contract)return Status::ok;
        domain::OwnedProcessingContract owned;
        const auto status=domain::own_processing_contract(*contract,limits.frame,limits.max_owned_metadata_bytes,owned);
        if(status!=Status::ok)return status;
        auto& ports=direction==domain::PortDirection::Input?node.inputs:node.outputs;
        ports.push_back({0,direction,std::move(owned)});return Status::ok;
    }
    Status node(std::string kind,const NumericContract* input,const NumericContract* output,domain::ProcessingParameters parameters) {
        domain::ConfiguredProcessingNode value;
        value.id=graph.nodes.size();value.kind=std::move(kind);value.parameters=std::move(parameters);
        auto status=port(value,domain::PortDirection::Input,input);if(status!=Status::ok)return status;
        status=port(value,domain::PortDirection::Output,output);if(status!=Status::ok)return status;
        if(!graph.nodes.empty())graph.edges.push_back({value.id-1,value.id,0,0});
        graph.nodes.push_back(std::move(value));return Status::ok;
    }
    Status window(const NumericContract& pcm,NumericContract& output) {
        output=pcm;output.semantic=Semantic::Window;output.shape.extents[0]={profile.fft_size,profile.fft_size};
        auto status=node("Window",&pcm,&output,domain::TransformProcessingParameters{{
            {"size",NumericLiteral{std::uint64_t{profile.fft_size}}}}});
        if(status!=Status::ok)return status;
        return node("ArrayMultiply",&output,&output,domain::TransformProcessingParameters{});
    }
    Status prepare_fourier(const NumericContract& window) {
        fourier.id=9;fourier.kind="RealFourier";
        fourier.parameters=domain::TransformProcessingParameters{{{"fft_size",NumericLiteral{std::uint64_t{profile.fft_size}}}}};
        auto status=port(fourier,domain::PortDirection::Input,&window);if(status!=Status::ok)return status;
        std::vector<domain::OwnedProcessingContract> planes;
        status=domain::fourier_output_contracts(fourier,window,planes);if(status!=Status::ok)return status;
        for(std::size_t index=0;index<planes.size();++index)
            fourier.outputs.push_back({domain::PortId(index),domain::PortDirection::Output,std::move(planes[index])});
        return Status::ok;
    }
    Status amplitude_phase_node() {
        const auto status=node("AmplitudePhase",nullptr,nullptr,domain::TransformProcessingParameters{{
            {"fft_size",NumericLiteral{std::uint64_t{profile.fft_size}}},
            {"sample_rate",NumericLiteral{std::uint64_t{profile.sample_rate}}},
            {"representation",std::string{"peak_amplitude"}},{"normalize",true},{"positive_half",true}}});
        if(status!=Status::ok)return status;
        graph.edges.back()={9,3,0,0};graph.edges.push_back({9,3,1,1});
        auto& amplitude=graph.nodes.back();
        for(const auto& plane:fourier.outputs)amplitude.inputs.push_back({plane.id,domain::PortDirection::Input,plane.contract});
        return Status::ok;
    }
    Status prepare_amplitude_outputs(NumericContract& output) {
        auto& amplitude=graph.nodes.back();
        std::array<domain::OwnedProcessingContract,3> outputs;
        const auto real=std::get<NumericContract>(fourier.outputs[0].contract.view());
        auto status=domain::amplitude_phase_output_contracts(amplitude,real,outputs);if(status!=Status::ok)return status;
        for(std::size_t index=0;index<outputs.size();++index)
            amplitude.outputs.push_back({domain::PortId(index),domain::PortDirection::Output,std::move(outputs[index])});
        output=std::get<NumericContract>(amplitude.outputs[0].contract.view());
        return Status::ok;
    }

    Status spectrum(const NumericContract& window,NumericContract& output) {
        auto status=prepare_fourier(window);if(status!=Status::ok)return status;
        status=amplitude_phase_node();if(status!=Status::ok)return status;
        return prepare_amplitude_outputs(output);
    }
    Status mel(const NumericContract& spectrum,NumericContract& output) {
        output=spectrum;output.semantic=Semantic::MelEnergy;output.quantity=Quantity::MelEnergy;
        output.shape.axes[0]=Axis::Band;output.shape.extents[0]={profile.mel_bands,profile.mel_bands};output.coordinates[0]={};
        const auto created=node("Mel",&spectrum,&output,domain::TransformProcessingParameters{{
            {"bands",NumericLiteral{std::uint64_t{profile.mel_bands}}},
            {"sample_rate",NumericLiteral{std::uint64_t{profile.sample_rate}}},
            {"bin_hz",NumericLiteral{double(profile.sample_rate)/profile.fft_size}},
            {"first_bin",NumericLiteral{std::uint64_t{1}}},
            {"frequencies_hz",domain::NumericArray{}}}});
        if(created!=Status::ok)return created;
        domain::OwnedProcessingContract derived;
        const auto status=domain::mel_output_contract(graph.nodes.back(),spectrum,derived);
        if(status!=Status::ok)return status;
        graph.nodes.back().outputs[0].contract=std::move(derived);
        output=std::get<NumericContract>(graph.nodes.back().outputs[0].contract.view());return Status::ok;
    }
    Status analysis(const NumericContract& pcm,NumericContract& output) {
        if(!profile.spectral){output=pcm;return Status::ok;}
        NumericContract windowed,frequency;
        auto status=window(pcm,windowed);if(status!=Status::ok)return status;
        status=spectrum(windowed,frequency);if(status!=Status::ok)return status;
        return mel(frequency,output);
    }
    Status output(const NumericContract& input) {
        auto wire=input;wire.representation.encoding=StorageEncoding::FixedLittleEndian;
        const auto status=node("Converter",&input,&wire,domain::ConverterProcessingParameters{});
        if(status!=Status::ok)return status;
        return node("NetworkOutput",&wire,nullptr,domain::EndpointProcessingParameters{});
    }
    Status finish_spectral_graph() {
        if(!profile.spectral)return Status::ok;
        const auto status=append_window_coefficients(graph,profile);if(status!=Status::ok)return status;
        graph.edges.push_back({2,9,0,0});graph.nodes.push_back(std::move(fourier));
        return Status::ok;
    }
    Status compose() {
        graph.graph_id="embedded-synthetic";graph.execution_interval=profile.execution_interval;
        const auto pcm=source_contract(profile);
        auto status=source(pcm);
        if(status!=Status::ok)return status;
        NumericContract result;status=analysis(pcm,result);if(status!=Status::ok)return status;
        status=output(result);if(status!=Status::ok)return status;
        return finish_spectral_graph();
    }
    Status source(const NumericContract& pcm) {
        return node("AudioSource",nullptr,&pcm,domain::EndpointProcessingParameters{{{"sample_rate",NumericLiteral{std::uint64_t{profile.sample_rate}}}}});
    }
};
struct StagedSyntheticPlan {
    const Profile& profile;
    domain::NumericProcessingGraph graph{};
    dataflow_runtime::NumericRuntimeProfile runtime{};
    domain::OwnedProcessingContract input{},output{};
    std::shared_ptr<const dataflow_runtime::PreparedGraph> plan{};
    std::unique_ptr<dataflow_runtime::RuntimeContext> context{};
    domain::NodeId sink() const noexcept {return profile.spectral?6:2;}
    Status budget(const graph_core::MemoryRequirements& old,std::size_t id_bytes) {
        const auto source_bytes=std::size_t(profile.channels)*profile.block_samples*sizeof(float);
        if(!old.fits(runtime.resources.max_peak_bytes) || source_bytes>runtime.resources.max_peak_bytes)return Status::exhausted;
        runtime.resources.retained_working_bytes=old.state_bytes+old.buffer_bytes+old.scratch_bytes;
        runtime.resources.max_peak_bytes-=source_bytes;
        const auto metadata=input.owned_bytes()+output.owned_bytes()+id_bytes;
        if(metadata>runtime.resources.max_peak_bytes)return Status::exhausted;
        runtime.resources.max_peak_bytes-=metadata;return Status::ok;
    }
    Status admit_and_prepare() {
        auto device=device_profile(profile);device.runtime=runtime;
        const graph_core::NumericRuntimeLimits limits{runtime.admission,runtime.resources,runtime.preparation_values};
        graph_core::ProcessingPreparationDefinition definition;
        const auto resolved=graph_core::resolve_processing_graph(graph,limits,definition);
        if(!resolved)return resolved.numeric_validation.error==domain::ProcessingError::Limit?Status::exhausted:Status::incompatible_contract;
        const auto admitted=graph_core::validate_processing_graph(definition,limits,numeric_capabilities(device));
        if(!admitted)return admitted.status==Status::exhausted?Status::exhausted:Status::incompatible_contract;
        return dataflow_runtime::PreparedGraph::prepare_resolved(definition,runtime,plan,context);
    }
    Status prepare(std::string_view id,const graph_core::MemoryRequirements& old) {
        auto status=default_processing_graph(profile,id,graph);if(status!=Status::ok)return status;
        runtime=numeric_runtime_profile(profile);
        input=graph.nodes.front().outputs.front().contract;output=graph.nodes[sink()].inputs.front().contract;
        status=budget(old,id.size());if(status!=Status::ok)return status;
        return admit_and_prepare();
    }
};
Status source_reservation(const Profile& profile,std::size_t id_bytes,const domain::OwnedProcessingContract& input,const graph_core::MemoryRequirements& old) {
    const auto runtime=numeric_runtime_profile(profile);
    const auto source_bytes=std::size_t(profile.channels)*profile.block_samples*sizeof(float);
    const auto metadata=input.owned_bytes()+id_bytes;
    if(source_bytes>runtime.resources.max_peak_bytes || metadata>runtime.resources.max_peak_bytes-source_bytes || !old.fits(runtime.resources.max_peak_bytes-source_bytes-metadata))return Status::exhausted;
    return Status::ok;
}
std::array<double,2> source_sample(const Profile& profile,double time,std::span<double> phases) noexcept {
    constexpr double tau=2*std::numbers::pi;
    std::array<double,2> result{};
    for(std::size_t tone=0;tone<phases.size();++tone) {
        const double frequency=(.02+.04*tone)*profile.sample_rate*(1+.12*std::sin(time*.7+tone));
        phases[tone]=std::fmod(phases[tone]+tau*frequency/profile.sample_rate,tau);
        result[0]+=std::sin(phases[tone]);result[1]+=std::sin(phases[tone]+.25*tone);
    }
    return result;
}
struct OutputDelivery {
    domain::NodeId node;std::string_view id;NumericFrameHandler handler;void* user;
    nd::Message message(const dataflow_runtime::NumericPortFrameView& output) const noexcept {
        nd::Message result;result.endpoint={output.graph_id,output.identity.node,nd::Direction::Input,output.identity.port};
        result.contract=output.contract;result.stamp=output.frame.stamp;result.stamp.stream_id=id;
        result.kind=result.stamp.available?nd::Kind::Frame:nd::Kind::Unavailable;
        result.envelope.delivery_generation=result.stamp.generation;
        if(result.stamp.available) {
            const auto& view=std::get<NumericView>(output.frame.payload);
            result.numeric={view.storage,view.planes,view.actual,view.ring,view.coordinates,view.semantic_silence};
        }
        return result;
    }
    void emit(const dataflow_runtime::NumericPortFrameView& output) const noexcept {
        if(output.identity.node!=node || !handler)return;
        handler(user,message(output));
    }
};
void deliver_output(void* context,const dataflow_runtime::NumericPortFrameView& output) {
    static_cast<OutputDelivery*>(context)->emit(output);
}
}
Status default_processing_graph(const Profile& profile,std::string_view id,domain::NumericProcessingGraph& out) {
    const auto admitted=admit(profile,id.size());if(admitted.status!=Status::ok)return admitted.status;
    GraphComposition composition{profile,numeric_runtime_profile(profile).admission,{},{}};
    const auto status=composition.compose();if(status!=Status::ok)return status;
    out=std::move(composition.graph);return Status::ok;
}
domain::NumericProcessingGraph default_processing_graph(const Profile& p,std::string_view id) {
    domain::NumericProcessingGraph graph;
    (void)default_processing_graph(p,id,graph);return graph;
}
Status SyntheticPipeline::prepare(const Profile& p,std::string_view id) {
    StagedSyntheticPlan candidate{p};
    const auto status=candidate.prepare(id,memory_requirements());if(status!=Status::ok)return status;
    // Stage source storage and ID before publishing the candidate bundle.
    std::vector<float> pcm_storage(std::size_t(p.channels)*p.block_samples);std::string stream(id);
    publish_source(p,std::move(stream),std::move(pcm_storage),std::move(candidate.input));
    plan_=std::move(candidate.plan);context_=std::move(candidate.context);
    output_contract_=std::move(candidate.output);output_=candidate.sink();return Status::ok;
}
void SyntheticPipeline::publish_source(const Profile& profile,std::string id,std::vector<float> storage,domain::OwnedProcessingContract input) {
    profile_=profile;id_=std::move(id);input_=std::move(input);pcm_=std::move(storage);
    for(std::size_t channel=0;channel<profile.channels;++channel)planes_[channel]={channel*profile.block_samples*sizeof(float),{sizeof(float),0}};
    phase_.fill(0);samples_=sequence_=0;
}
Status SyntheticPipeline::prepare_source(const Profile& p,std::string_view id) {
    const auto admitted=admit(p,id.size());if(admitted.status!=Status::ok)return admitted.status;
    const auto runtime=numeric_runtime_profile(p);
    domain::OwnedProcessingContract input;
    auto status=domain::own_processing_contract(source_contract(p),runtime.admission.frame,
        runtime.admission.max_owned_metadata_bytes,input);
    if(status!=Status::ok)return status;
    // Account for the retained bundle while cold preparation stages replacements.
    status=source_reservation(p,id.size(),input,memory_requirements());if(status!=Status::ok)return status;
    std::vector<float> storage(std::size_t(p.channels)*p.block_samples);std::string stream(id);
    clear_processing();
    publish_source(p,std::move(stream),std::move(storage),std::move(input));return Status::ok;
}
void SyntheticPipeline::clear_processing() noexcept {
    plan_.reset();context_.reset();output_contract_={};output_=0;
}
graph_core::MemoryRequirements SyntheticPipeline::memory_requirements() const noexcept {
    auto memory=plan_?plan_->memory_requirements():graph_core::MemoryRequirements{};
    memory.buffer_bytes+=pcm_.capacity()*sizeof(float)+input_.owned_bytes()+output_contract_.owned_bytes()+id_.capacity();return memory;
}
nd::Binding SyntheticPipeline::output_binding() const noexcept {
    return {{1,1},{"embedded-synthetic",output_,nd::Direction::Input,0},id_,output_contract_.view(),{},ValueDomain::FiniteOnly};
}
Status SyntheticPipeline::tick(NumericFrameHandler handler,void* user) noexcept {
    if(!plan_)return Status::unavailable;
    struct Delivery {SyntheticPipeline* pipeline;NumericFrameHandler handler;void* user;Status status=Status::ok;}
        delivery{this,handler,user};
    const auto status=tick_source([](void* ctx,const nd::Message& message) {
        auto& d=*static_cast<Delivery*>(ctx);
        const auto& numeric=std::get<NumericContract>(message.contract);
        DataFrameView frame{message.stamp,NumericView{&numeric,message.numeric.storage,message.numeric.planes,
            message.numeric.actual,message.numeric.ring,message.numeric.coordinates,message.numeric.semantic_silence}};
        d.status=d.pipeline->process_pcm(frame,d.handler,d.user);
    },&delivery);
    return status==Status::ok?delivery.status:status;
}
Status SyntheticPipeline::tick_source(NumericFrameHandler handler,void* user) noexcept {
    if(pcm_.empty())return Status::unavailable;
    if(sequence_==UINT64_MAX || samples_>std::uint64_t(INT64_MAX)-profile_.block_samples)return Status::exhausted;
    fill_source_samples();
    const auto contract=input_.view();
    nd::Message message;message.endpoint={"embedded-synthetic",0,nd::Direction::Output,0};
    message.contract=contract;message.stamp=source_stamp();message.kind=nd::Kind::Frame;
    message.numeric={std::as_bytes(std::span(pcm_)),std::span(planes_).first(profile_.channels),{profile_.block_samples,1},{},{},false};
    if(handler)handler(user,message);
    samples_+=profile_.block_samples;return Status::ok;
}
graph_core::frames::Status SyntheticPipeline::tick_frame(SourceFrameHandler handler,void* user) noexcept {
    struct Delivery {SourceFrameHandler callback;void* user;};
    Delivery delivery{handler,user};
    const auto status=tick_source([](void* raw,const nd::Message& message) {
        const auto& target=*static_cast<Delivery*>(raw);
        if(target.callback)target.callback(target.user,graph_core::frames::detail::own_view(message.frame_view()));
    },&delivery);
    return graph_core::frames::Status(status);
}
void SyntheticPipeline::fill_source_samples() noexcept {
    for(std::size_t sample=0;sample<profile_.block_samples;++sample) {
        const auto value=source_sample(profile_,double(samples_+sample)/profile_.sample_rate,phase_);
        pcm_[sample]=float(value[0]*.05);
        if(profile_.channels==2)pcm_[profile_.block_samples+sample]=float(value[1]*.05);
    }
}
FrameStamp SyntheticPipeline::source_stamp() noexcept {
    FrameStamp stamp;stamp.sequence=stamp.source_sequence=++sequence_;
    stamp.generation=stamp.producer_epoch=stamp.epoch=1;
    stamp.graph_revision=1;stamp.timestamp_ticks=samples_;stamp.stream_id=id_;
    stamp.sample_begin=std::int64_t(samples_);stamp.sample_count=profile_.block_samples;stamp.has_sample_interval=true;
    return stamp;
}
Status SyntheticPipeline::process_pcm(const DataFrameView& input,NumericFrameHandler handler,void* user) noexcept {
    if(!plan_)return Status::unavailable;
    OutputDelivery delivery{output_,id_,handler,user};
    return plan_->process_numeric_ports(0,input,*context_,{1,1},{nullptr,deliver_output,nullptr,&delivery});
}
}
