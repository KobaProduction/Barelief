#include "mir_test_cases.h"
// SPDX-License-Identifier: GPL-2.0-or-later
#include <mir_native_execution/reference_registry.h>
#include <native_kiss_backend.h>
#include "native_pocketfft_service.h"
#include "mir_chordino_ports/pipeline.h"
#include <mir_silvet_ports/native_stages.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
namespace {
namespace rt=mir_native_runtime;
void check(bool value,int line) {if (!value) {std::fprintf(stderr,"E binding check %d\n",line);std::exit(1);}}
#define CHECK(value) check(bool(value),__LINE__)
std::shared_ptr<const rt::Registry> create_registry() {
    std::shared_ptr<const rt::Registry> result;
    CHECK(mir_native_execution::make_reference_registry(mir_fourier::make_native_kiss_backend(1u<<20),
        mir_fourier::make_pocketfft_native_service(1u<<20),result).code==rt::Code::Ok);
    return result;
}
const std::shared_ptr<const rt::Registry>& registry() {
    static const auto existing=create_registry();
    return existing;
}
rt::Session open(std::string_view kind,const rt::Settings& settings={}) {
    rt::Session session;CHECK(registry()->open(kind,settings,{1u<<24,1u<<28,32},session).code==rt::Code::Ok);return session;
}
const rt::Value& value(const rt::Result& result,std::string_view name) {
    CHECK(result.error.code==rt::Code::Ok);
    for (const auto& output:result.outputs) if (output.name==name) return output.value;
    CHECK(false);std::abort();
}
rt::Result batch(std::string_view kind,const rt::Settings& settings,std::initializer_list<rt::NamedValue> inputs) {
    auto session=open(kind,settings);return session.execute(std::span(inputs.begin(),inputs.size()),rt::Event::EndOfStream);
}
std::array<rt::NamedValue,3> frame(bool pcm,float level=0) {
    return {rt::NamedValue{pcm?"pcm":"spectrum",rt::Float32Vector(pcm?1024:1026,level)},
        rt::NamedValue{"timestampSec",std::int32_t(-1)},rt::NamedValue{"timestampNsec",std::int32_t(-5)}};
}
rt::Settings geometry() {return {{"sampleRate",44100.f},{"block",std::int64_t(1024)},{"step",std::int64_t(2048)}};}
void native_pipelines() {
    auto silvet=open("mir.silvet.pipeline",{{"mode",0.f},{"block",std::int64_t(1024)}});
    auto first=silvet.execute(frame(true),rt::Event::Continue);
    const auto& models=std::get<rt::EventGroups>(value(first,"features")).at(6);CHECK(models.size()==968 && models[0].values.size()==109);
    auto eof=silvet.execute({},rt::Event::EndOfStream);CHECK(eof.error.code==rt::Code::Ok);CHECK(silvet.reset_native().code==rt::Code::Ok);
    for (auto kind:{"mir.nnls_chroma.pipeline","mir.nnls_chroma.chordino","mir.nnls_chroma.tuning"}) {
        auto session=open(kind,geometry());auto result=session.execute(frame(false),rt::Event::Continue);CHECK(result.error.code==rt::Code::Ok);
        auto tail=session.execute({},rt::Event::EndOfStream);CHECK(tail.error.code==rt::Code::Ok);
        const auto& groups=std::get<rt::EventGroups>(value(tail,"features"));
        if (std::string_view(kind)=="mir.nnls_chroma.chordino") CHECK(groups.at(0).size()==2 && !groups.contains(1));
        if (std::string_view(kind)=="mir.nnls_chroma.tuning") {const auto& event=groups.at(0)[0];CHECK(event.has_duration && event.duration.sec==-1 && event.duration.nsec==-5 && event.values[0]==440.f);}
    }
    for (auto kind:{"mir.nnls_chroma.pcm","mir.nnls_chroma.chordino_pcm","mir.nnls_chroma.tuning_pcm"}) {
        auto session=open(kind,geometry());CHECK(session.execute(frame(true),rt::Event::Continue).error.code==rt::Code::Ok);CHECK(session.execute({},rt::Event::EndOfStream).error.code==rt::Code::Ok);
    }
}
void source_parameter_semantics() {
    mir_chordino_ports::Pipeline pipeline(44100,mir_chordino_ports::EntryPoint::NnlsChroma);
    pipeline.set_parameter("useNNLS",0.7f);CHECK(pipeline.get_parameter("useNNLS")==0.f);
    pipeline.set_parameter("tuningmode",-0.5f);CHECK(pipeline.get_parameter("tuningmode")==1.f);
    pipeline.set_parameter("preset",2.f);CHECK(pipeline.get_parameter("preset")==0.f);
    rt::Session unused;auto status=registry()->open("mir.silvet.pipeline",{{"channels",std::int64_t(2)}},{1000,1000,32},unused);
    CHECK(status.code==rt::Code::SourceRejected && status.source_class=="Initialise");
    status=registry()->open("mir.silvet.pipeline",{{"instrument",-1.f}},{1000,1000,32},unused);CHECK(status.code==rt::Code::SourceRejected);
}
void native_math_and_decoder() {
    auto nnls=batch("mir.nnls_chroma.nnls",{},{{"matrix",rt::Float32Vector{1,0,0,0,1,0}},{"rows",std::int32_t(3)},{"columns",std::int32_t(2)},{"target",rt::Float32Vector{1,2,-1}}});
    CHECK(std::get<rt::Float32Vector>(value(nnls,"activation"))==rt::Float32Vector({1,2}));CHECK(std::get<float>(value(nnls,"residual"))==1.f);
    auto window=batch("mir.silvet.window",{},{{"samples",rt::Float64Vector{1,1,1.+1e-12,1}}});
    const auto& output=std::get<rt::Float64Vector>(value(window,"samples"));CHECK(output[0]==0 && output[2]==1.+1e-12 && std::abs(output[1]-.5)<1e-15);
    auto decoder=batch("mir.nnls_chroma.chord_decoder",{},{{"observation",rt::Float64Matrix{{.2,.8},{.9,.1},{.95,.05}}}});
    CHECK(std::get<rt::Int32Vector>(value(decoder,"path"))==rt::Int32Vector({1,0,0}));
    auto dict=batch("mir.nnls_chroma.chord_dictionary",{},{{"dictionary",std::string{}},{"boostNoChord",.1f},{"harteSyntax",0.f}});
    const auto& labels=std::get<rt::Utf8Vector>(value(dict,"labels"));CHECK(labels.size()==217 && labels.front()=="A" && labels.back()=="N");
    auto salience=batch("mir.nnls_chroma.chord_salience",{},{{"spectrum",rt::Float32Vector(24,0)}});
    const auto& probability=std::get<rt::Float64Vector>(value(salience,"probability"));CHECK(probability.size()==217 && probability[0]==1.0/217);
}
void native_spectral_stages() {
    auto log=open("mir.nnls_chroma.log_spectrum",{{"block",std::int64_t(1024)}});
    const std::array input{rt::NamedValue{"spectrum",rt::Float32Vector(1026,0)}};
    auto spectrum=log.execute(input,rt::Event::Continue);CHECK(std::get<rt::Float32Vector>(value(spectrum,"spectrum")).size()==256);CHECK(log.reset_native().code==rt::Code::Ok);
    auto whiten=batch("mir.nnls_chroma.tune_whiten",{},{{"spectrum",rt::Float32Vector(256,1)},{"normalizedTuning",0.f}});CHECK(std::get<rt::Float32Vector>(value(whiten,"spectrum")).size()==256);
    auto chroma=batch("mir.nnls_chroma.chroma",{},{{"spectrum",rt::Float32Vector(256,0)}});CHECK(std::get<rt::Float32Vector>(value(chroma,"both"))==rt::Float32Vector(24,0));
    auto cqt=open("mir.silvet.cqt",{{"mode",0.f}});const std::array samples{rt::NamedValue{"samples",rt::Float64Vector(1024,0)}};
    CHECK(cqt.execute(samples,rt::Event::Continue).error.code==rt::Code::Ok);CHECK(cqt.execute({},rt::Event::EndOfStream).error.code==rt::Code::Ok);CHECK(cqt.reset_native().code==rt::Code::InvalidArgument);
}
void native_models_em_and_dynamics() {
    auto templates=batch("mir.silvet.templates",{{"mode",0.f},{"instrument",1.f}},{{"request",rt::None{}}});CHECK(std::get<rt::Float32Matrix>(value(templates,"models")).size()==88);
    auto em=batch("mir.silvet.em",{{"mode",0.f},{"instrument",1.f}},{{"column",rt::Float64Vector(109,1)}});CHECK(std::holds_alternative<rt::None>(value(em,"shifts")));CHECK(std::get<rt::Float32Vector>(value(em,"pitches")).size()==88);
    auto intensive=batch("mir.silvet.em",{},{{"column",rt::Float64Vector(545,1)}});CHECK(std::get<rt::Float32Matrix>(value(intensive,"shifts")).size()==5);
    auto resampler=open("mir.silvet.resampler",{{"sourceRate",std::int64_t(44100)},{"targetRate",std::int64_t(22050)}});
    const std::array input{rt::NamedValue{"samples",rt::Float64Vector(1024,0)}};auto resampled=resampler.execute(input,rt::Event::Continue);
    CHECK(std::get<rt::Float64Vector>(value(resampled,"samples")).size()<=512);CHECK(std::get<std::int32_t>(value(resampled,"latency"))>0);CHECK(resampler.reset_native().code==rt::Code::InvalidArgument);
}
void chordino_admission() {
    auto methods=registry();
    constexpr std::array kinds{"mir.nnls_chroma.pipeline","mir.nnls_chroma.chordino","mir.nnls_chroma.tuning",
        "mir.nnls_chroma.pcm","mir.nnls_chroma.chordino_pcm","mir.nnls_chroma.tuning_pcm","mir.nnls_chroma.log_spectrum"};
    const rt::Settings bad_rate{{"sampleRate",std::numeric_limits<float>::quiet_NaN()}};
    const rt::Settings bad_block{{"block",std::int64_t(INT32_MAX/80)+1}};
    for(const auto* kind:kinds) {
        rt::Session session;
        CHECK(methods->open(kind,bad_rate,{4096,16384,32},session).code==rt::Code::SourceRejected);
        CHECK(methods->open(kind,bad_block,{4096,16384,32},session).code==rt::Code::SourceRejected);
    }
}
void standalone_stage_admission() {
    auto methods=registry();
    rt::Session session;
    const rt::Limits limits{4096,16384,32};
    const rt::Settings history_overflow{{"sampleRate",std::int64_t(1)<<29}};
    auto result=methods->open("mir.silvet.compressor",history_overflow,limits,session);
    CHECK(result.code==rt::Code::SourceRejected && result.source_class=="SourceUndefinedDomain");
    const rt::Settings infinite_length{{"bandwidth",0.0}};
    result=methods->open("mir.silvet.resampler",infinite_length,limits,session);
    CHECK(result.code==rt::Code::SourceRejected && result.source_class=="SourceUndefinedDomain");
    const rt::Settings one_tap{{"snr",20.0},{"bandwidth",-0.65}};
    CHECK(methods->open("mir.silvet.resampler",one_tap,limits,session).code==rt::Code::Ok);
}
void compressor_overlap() {
    mir_silvet_ports::SourceCompressor stage(20);
    std::array<float,5> samples{.1f,.2f,.3f,.4f,.5f};
    const auto original=samples;
    float gain=-123.f;
    CHECK(!stage.process_into(std::span(samples).first(4),std::span(samples).last(4),gain));
    CHECK(gain==-123.f && samples==original);
    std::array<float,5> output{};
    CHECK(!stage.process_into(samples,output,samples[0]) && samples==original);
    CHECK(!stage.process_into(samples,output,output[0]) && output[0]==0.f);
    CHECK(stage.process_into(samples,samples,gain) && gain==1.f);
}
void standalone_compressor() {
    auto session=open("mir.silvet.compressor",{{"sampleRate",std::int64_t(20)}});
    const std::array packet{rt::NamedValue{"samples",rt::Float32Vector(8,1)}};
    const auto first=session.execute(packet,rt::Event::Continue);
    CHECK(std::get<float>(value(first,"gain"))==1.f);
    const auto second=session.execute(packet,rt::Event::Continue);
    CHECK(std::get<float>(value(second,"gain"))<1.f);
    CHECK(session.reset_native().code==rt::Code::Ok);
    const auto reset=session.execute(packet,rt::Event::Continue);
    CHECK(std::get<float>(value(reset,"gain"))==1.f);
    const auto end=session.execute({},rt::Event::EndOfStream);
    CHECK(end.error.code==rt::Code::Ok && end.outputs.empty());
}
void pipeline_admission() {
    auto methods=registry();
    rt::Session session;
    CHECK(methods->open("mir.silvet.pipeline",{{"sampleRate",std::numeric_limits<float>::quiet_NaN()}}, {4096,16384,32},session).code==rt::Code::SourceRejected);
    const rt::Settings empty_geometry{{"block",std::int64_t(0)},{"step",std::int64_t(0)}};
    CHECK(methods->open("mir.silvet.pipeline",empty_geometry,{4096,16384,32},session).code==rt::Code::Ok);
    const std::array empty_packet{rt::NamedValue{"pcm",rt::Float32Vector{}},rt::NamedValue{"timestampSec",std::int32_t(0)},
                                 rt::NamedValue{"timestampNsec",std::int32_t(0)}};
    CHECK(session.execute(empty_packet,rt::Event::Continue).error.code==rt::Code::SourceRejected);
}
}
int main(int argc, char** argv) {
    return mir_test_cases::run(argc, argv, {
        {"--timestamped-pipeline-eof", [] { native_pipelines(); }},
        {"--source-parameter-domain", [] { source_parameter_semantics(); chordino_admission(); pipeline_admission(); }},
        {"--nnls-window-and-decoder", [] { native_math_and_decoder(); native_spectral_stages(); }},
        {"--optional-model-shifts-and-resampler", [] { native_models_em_and_dynamics(); }},
        {"--compressor-overlap-and-typed-stream", [] { standalone_stage_admission(); compressor_overlap(); standalone_compressor(); }}
    });
}
