#include "../support/desktop_frame_fixture.h"
#include "../support/frame_access.h"
#include <pipeline/graph_editor_access.h>
#include <control/numeric_desktop_host.h>
#include <pipeline/test_signal.h>
#include <graph_core/test_signal_generator.h>
#include <core_app/numeric_default_graph.h>
#include <desktop/numeric_project_document.h>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJsonDocument>
#include <QThread>
#include <cstdio>
#include <cmath>
#include <array>
#include <algorithm>
#include <atomic>
#include <stdexcept>
#include <numbers>
static void require(bool b,const char* text){if(!b)throw std::runtime_error(text);}
static bool wait(std::function<bool()> f){QElapsedTimer t;t.start();while(!f()&&t.elapsed()<2000){QCoreApplication::processEvents();QThread::msleep(1);}return f();}
static void sample_clock_oracles(){
    for(const std::uint32_t rate:{8000u,48000u,192000u}) {
        const std::uint64_t samples=std::uint64_t(rate)*86400*7;
        std::int64_t timestamp=0,next=0;
        require(pipeline::test_signal_sample_time_ns(samples,rate,17,timestamp) && timestamp==604800000000017LL,"seven-day sample clock overflow");
        require(pipeline::test_signal_sample_time_ns(samples+rate,rate,17,next) && next-timestamp==1000000000LL,"long-run sample clock is not monotonic");
    }
    std::int64_t refused=71;require(!pipeline::test_signal_sample_time_ns(UINT64_MAX,48000,0,refused)&&refused==71,"exhausted clock published partial timestamp");
}
static void live_amplitude_preserves_phase() {
    graph_core::TestSignalSweep sweep{5,48000,80,1280,0,6,0};
    graph_core::TestSignalGenerator generator;
    constexpr std::size_t block_samples=240;
    std::array<float,block_samples> pcm{};
    using graph_core::frames::Status;
    require(generator.render(sweep,pcm)==Status::ok && std::all_of(pcm.begin(),pcm.end(),[](float x){return x==0;}),
        "zero amplitude produces exact silence");
    sweep.amplitude=1;
    require(generator.render(sweep,pcm)==Status::ok,"apply live amplitude");
    const auto elapsed=double(block_samples)/sweep.sample_rate;
    double expected=0;
    for(unsigned tone=0;tone<5;++tone) {
        const auto frequency=80u<<tone;
        const auto modulation=2*std::numbers::pi*(tone+1)*elapsed/6;
        expected+=(0.65+0.35*std::sin(modulation+tone))*std::sin(2*std::numbers::pi*frequency*elapsed)/5;
    }
    require(std::abs(pcm.front()-expected)<1e-6,"live edit keeps the oscillators at the current sample phase");
    const auto retained=pcm;
    sweep.sample_rate=44100;
    require(generator.render(sweep,pcm)==Status::invalid_argument && pcm==retained,
        "live sample-rate change leaves the caller's block intact");
}
static void cancellation_oracles(){
    // Stress early cancellation and cancellation after delivery; each restart
    // owns fresh timer/stop resources. OS scheduling determines the exact phase.
    {
        auto source=pipeline::make_test_signal_source();
        std::atomic<unsigned> frames=0;std::atomic<bool> invalid=false;
        std::uint64_t position=0,sequence=0;std::int64_t timestamp=0;
        source->set_audio_handler([&](const pipeline::AudioFrame& frame){
            if(frame.channel_count!=1||frame.frame_count!=240||frame.sample_rate!=48000)invalid=true;
            if(!sequence&&(frame.sequence!=1||frame.sample_position!=0||!frame.discontinuity||frame.timestamp_ns<=0))invalid=true;
            if(sequence&&(frame.sequence!=sequence+1||frame.sample_position!=position+240||frame.timestamp_ns-timestamp!=5000000))invalid=true;
            position=frame.sample_position;sequence=frame.sequence;timestamp=frame.timestamp_ns;
            ++frames;
        });
        for(unsigned run=0;run<12;++run) {
            frames=0;position=sequence=0;timestamp=0;
            source->start();
            if(run%2)require(wait([&]{return frames.load()>=2;}),"restarted producer failed to deliver");
            QElapsedTimer stopping;stopping.start();source->stop();
            require(stopping.elapsed()<500&&!source->is_running(),"producer cancellation stalled");
            const auto stopped=frames.load();QThread::msleep(6);
            require(frames.load()==stopped&&!invalid.load(),"producer delivered after Stop or changed sample clock");
        }
    }
}
struct NumericHandlerReset {
    pipeline::EnginePort& engine;
    ~NumericHandlerReset(){engine.set_numeric_frame_handler({});}
};
static bool silent_pcm(const signal_contracts::NumericView& view) {
    for(std::size_t index=0;index<view.actual[0];++index){
        float sample=0;
        require(signal_contracts::load_element(view,{0,index,0},sample)==signal_contracts::Status::ok,"read reconfigured PCM block");
        if(sample!=0)return false;
    }
    return view.actual[0]!=0;
}
static void verify_live_silence(pipeline::NumericDesktopHost& engine,auto amplitude,std::size_t& received,const auto& apply) {
    std::size_t silent=0;
    std::int64_t last_ticks=-1;
    std::uint64_t last_sequence=0;
    amplitude->value=signal_contracts::NumericLiteral{0.0};
    engine.set_numeric_frame_handler([&](auto owned){
        if(!owned.frame)return;
        const auto frame=pipeline::frame_view(owned.frame);
        if(!frame.stamp.available)return;
        require(frame.stamp.timestamp_ticks>last_ticks && frame.stamp.source_sequence>last_sequence,"source sample clock did not advance");
        last_ticks=frame.stamp.timestamp_ticks;last_sequence=frame.stamp.source_sequence;
        const auto* pcm=std::get_if<signal_contracts::NumericView>(&frame.payload);if(!pcm)return;
        const bool silence=silent_pcm(*pcm);
        if(silent)require(silence,"old settings replayed after reconfigured silent PCM");
        if(silence)++silent;
        ++received;
    });
    apply();require(wait([&]{return silent>=4;}),"reconfigured source must complete four actual silent blocks after the retained head");
    engine.set_numeric_frame_handler([&received](auto owned){if(owned.frame && owned.frame.stamp().available)++received;});
}
static void live_source_edits(pipeline::NumericDesktopHost& engine,const pipeline::EndpointIdentity& history,pipeline::DeliveredNumericFrame& before,pipeline::DeliveredNumericFrame& after,std::uint64_t& filled,std::uint64_t& after_filled,auto amplitude,std::size_t& received,const auto& apply,domain::NumericProcessingGraph& graph){
    std::uint64_t old_ordinal=0;require(desktop_frame_fixture::query_until_ready(engine,history,before,&old_ordinal,&filled)==signal_contracts::Status::ok,"history before live edit");const auto old_stamp=pipeline::frame_view(before.frame).stamp;std::array<float,50> oldest{};const auto old_view=std::get<signal_contracts::NumericView>(pipeline::frame_view(before.frame).payload);for(std::size_t band=0;band<50;++band)require(signal_contracts::load_element(old_view,{0,old_view.actual[0]-filled,band},oldest[band])==signal_contracts::Status::ok,"read live edit old row");before={};
    NumericHandlerReset reset{engine};
    verify_live_silence(engine,amplitude,received,apply);
    QThread::msleep(120);std::uint64_t edited_ordinal=0;require(desktop_frame_fixture::query_until_ready(engine,history,after,&edited_ordinal,&after_filled)==signal_contracts::Status::ok,"history after live edit");const auto edited_stamp=pipeline::frame_view(after.frame).stamp;require(edited_ordinal>old_ordinal && edited_stamp.producer_epoch==old_stamp.producer_epoch,"live parameter edit restarted source clock/history");const auto edited_view=std::get<signal_contracts::NumericView>(pipeline::frame_view(after.frame).payload);for(std::size_t band=0;band<50;++band){float value=0;require(signal_contracts::load_element(edited_view,{0,edited_view.actual[0]-after_filled,band},value)==signal_contracts::Status::ok && value==oldest[band],"live parameter edit discarded historical rows");}after={};
    graph.nodes[0].enabled=false;const auto muted_before=received;apply();
    require(wait([&]{return received>muted_before+3;}),"disabled source clock stopped");
    require(engine.snapshot().statuses.value("capture").state==pipeline::State::Running,"disabled source stopped physical producer");
}
static void source_setting_refusals(){
    pipeline::TestSignalSettings settings;QString error;
    for(const auto& invalid:{QJsonObject{{"tones",4}},QJsonObject{{"tones",8.5}},QJsonObject{{"amplitude",1.1}},QJsonObject{{"maximum_hz",30000}},QJsonObject{{"period_seconds",0}}})require(!pipeline::TestSignalSettings::parse(invalid,settings,error),"invalid source settings accepted");
}
static void observe_source_frames(pipeline::EnginePort& engine,std::size_t& received,bool& bad,bool& nonzero,bool& mono){
    engine.set_numeric_frame_handler([&received,&bad,&nonzero,&mono](auto owned){if(!owned.frame)return;const auto frame=pipeline::frame_view(owned.frame);if(!frame.stamp.available)return;const auto* numeric=std::get_if<signal_contracts::NumericView>(&frame.payload);if(!numeric)return;
        bad|=numeric->actual[0]!=256 || numeric->planes.size()!=1 || numeric->contract->clock.sample_rate!=48000;
        mono|=numeric->planes.size()==1;
        for(std::size_t i=0;i<numeric->actual[0];++i){float value=0;
            if(signal_contracts::load_element(*numeric,{0,i,0},value)!=signal_contracts::Status::ok){bad=true;continue;}
            bad|=!std::isfinite(value)||std::abs(value)>.12501;nonzero|=std::abs(value)>1e-6;
        }++received;});
}
int main(int argc,char** argv){QCoreApplication app(argc,argv);try{
    sample_clock_oracles();
    live_amplitude_preserves_phase();
    cancellation_oracles();
    source_setting_refusals();
    auto graph=numeric_test_graph();
    auto& params=std::get<domain::EndpointProcessingParameters>(graph.nodes[0].parameters);
    auto amplitude=std::find_if(params.values.begin(),params.values.end(),[](const auto& field){return field.key=="amplitude";});
    require(amplitude!=params.values.end(),"canonical TestSignal declares amplitude");amplitude->value=signal_contracts::NumericLiteral{.125};
    pipeline::NumericDesktopHost engine([](auto){return pipeline::make_test_signal_source();});bool accepted=false,rejected=false;
    engine.set_reply_handler([&](const auto& reply){accepted=reply.accepted;rejected=!reply.accepted;});
    const pipeline::EndpointIdentity pcm{"main",9,pipeline::PortDirection::Input,0},history{"main",7,pipeline::PortDirection::Output,0};
    require(engine.subscribe_numeric_frames({pcm}),"subscribe PCM");std::size_t received=0;bool bad=false,nonzero=false,mono=false;
    observe_source_frames(engine,received,bad,nonzero,mono);
    auto apply=[&]{pipeline::EngineCommand command;command.kind=pipeline::EngineCommand::ApplyGraph;command.processing=pipeline::make_graph_submission(graph);accepted=rejected=false;engine.submit(command);require(wait([&]{return accepted||rejected;})&&accepted,"same application Apply rejected");};
    apply();require(wait([&]{return received>=10;}),"silent source delivery");require(!bad&&nonzero&&mono,"actual configured mono signal/clock/amplitude");
    // Producer and executor advance while the GUI event loop is not serviced.
    pipeline::DeliveredNumericFrame before,after;std::uint64_t filled=0,after_filled=0;require(desktop_frame_fixture::query_until_ready(engine,history,before,nullptr,&filled)==signal_contracts::Status::ok,"cold history before");require(std::get<signal_contracts::NumericView>(pipeline::frame_view(before.frame).payload).actual[0]==400,"cold History capacity");
    QThread::msleep(400);require(desktop_frame_fixture::query_until_ready(engine,history,after,nullptr,&after_filled)==signal_contracts::Status::ok,"cold history after");require(std::get<signal_contracts::NumericView>(pipeline::frame_view(after.frame).payload).actual[0]==400 && after_filled>filled+10,"processing depends on GUI event delivery");
    live_source_edits(engine,history,before,after,filled,after_filled,amplitude,received,apply,graph);
    return 0;
}catch(const std::exception& e){std::fprintf(stderr,"%s\n",e.what());return 1;}}
