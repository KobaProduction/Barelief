// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <graph_core/test_signal_generator.h>
#include <pipeline/numeric_engine.h>
#include <QJsonDocument>
#include <QTimer>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <utility>

namespace rhythm_capture_fixture {
using EngineRef=std::shared_ptr<std::atomic<pipeline::NumericEngine*>>;
using PacketBudget=std::shared_ptr<std::atomic_uint>;

inline std::uint64_t counter(const QJsonObject& diagnostics,const char* name) {
    return diagnostics.value(QLatin1String(name)).toString().toULongLong();
}

// Keep the real capture, prepared graph and GUI delivery boundary. Pace the
// producer using owned PCM backlog so this receipt fixture supplies
// contiguous PCM under load while the live overflow tests exercise drops.
class Capture final:public pipeline::IAudioSource {
public:
    Capture(pipeline::AudioSourceKind kind,EngineRef engine,std::size_t block,PacketBudget budget)
        :kind_(kind),engine_(std::move(engine)),budget_(std::move(budget)) {
        timer_.setInterval(5);
        QObject::connect(&timer_,&QTimer::timeout,&timer_,[this]{produce();});
        frame_.channel_count=1;frame_.frame_count=block;frame_.generation=1;
        frame_.samples.resize(frame_.frame_count);
    }
    void configure(const QJsonObject& settings) override {
        sweep_.sample_rate=std::uint32_t(settings.value("sample_rate").toInt(48000));
        frame_.sample_rate=sweep_.sample_rate;
    }
    void start() override {timer_.start();if(status_)status_(true,{});}
    void stop() override {timer_.stop();}
    bool is_running() const override {return timer_.isActive();}
    pipeline::AudioSourceKind source() const override {return kind_;}
    void set_audio_handler(AudioHandler handler) override {audio_=std::move(handler);}
    void set_status_handler(StatusHandler handler) override {status_=std::move(handler);}
    void set_lifecycle_handler(LifecycleHandler) override {}
private:
    static bool ready(pipeline::NumericEngine& engine) {
        const auto scheduler=engine.scheduler_diagnostics();
        return !scheduler.value("admission_closed").toBool() && !counter(scheduler,"pcm_pending_packets");
    }
    bool consume_budget() const noexcept {
        if(!budget_)return true;
        auto remaining=budget_->load();
        return remaining && budget_->compare_exchange_strong(remaining,remaining-1);
    }
    void produce() {
        auto* const engine=engine_->load();
        if(!engine || !audio_ || (budget_ && !budget_->load()) || !ready(*engine) || !consume_budget())return;
        if(generator_.render(sweep_,frame_.samples)!=graph_core::frames::Status::ok){
            stop();if(status_)status_(false,QStringLiteral("Synthetic rhythm capture rendering failed"));return;
        }
        frame_.discontinuity=frame_.sequence++==0;
        frame_.timestamp_ns=std::int64_t(frame_.sample_position*1000000000/frame_.sample_rate);
        audio_(frame_);frame_.sample_position+=frame_.frame_count;
    }
    pipeline::AudioSourceKind kind_;
    EngineRef engine_;
    PacketBudget budget_;
    QTimer timer_;
    graph_core::TestSignalGenerator generator_;
    graph_core::TestSignalSweep sweep_;
    pipeline::AudioFrame frame_;
    AudioHandler audio_;
    StatusHandler status_;
};

inline pipeline::AudioSourceFactory factory(const EngineRef& engine,std::size_t block=512,PacketBudget budget={}) {
    return [engine,block,budget=std::move(budget)](pipeline::AudioSourceKind kind){return std::make_unique<Capture>(kind,engine,block,budget);};
}

inline void report_delivery(const pipeline::NumericEngine& engine) {
    const auto diagnostic=engine.snapshot().diagnostics;
    const QJsonObject receipt{{"scheduler",engine.scheduler_diagnostics()},{"pcm",diagnostic.value("pcm_packet_queues")},
        {"delivery",diagnostic.value("queues")},{"ready_tasks",diagnostic.value("ready_tasks")}};
    std::fprintf(stderr,"Rhythm GUI delivery diagnostics: %s\n",QJsonDocument(receipt).toJson(QJsonDocument::Compact).constData());
}
}
