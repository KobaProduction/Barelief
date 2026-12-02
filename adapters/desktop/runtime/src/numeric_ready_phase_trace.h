#pragma once
#include <dataflow_runtime/ready_tasks.h>
#include <core/performance.h>
#include <QDebug>
#include <QDir>
#include <QTemporaryFile>
#include <QTextStream>
#include <qt_windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <utility>

namespace pipeline::numeric_engine_detail {
// Installed only for a Windows developer run with an evidence directory.
// The engine destroys this adapter after the owner context and worker threads.
class NumericReadyPhaseTrace final : public dataflow_runtime::ReadyTaskExecutor {
    using Event=dataflow_runtime::ReadyTaskEvent;
    using Identity=dataflow_runtime::ReadyTaskIdentity;
public:
    static std::unique_ptr<NumericReadyPhaseTrace> prepare(ReadyTaskExecutor& workers) {
        auto directory=qEnvironmentVariable("BARELIEF_READY_PHASE_TRACE_DIR");
        if(directory.isEmpty())return {};
        bool valid=false;
        const auto node=qEnvironmentVariableIntValue("BARELIEF_READY_PHASE_TRACE_NODE",&valid);
        const auto selected=valid && node>=0?std::optional<qint32>{node}:std::nullopt;
        return std::make_unique<NumericReadyPhaseTrace>(workers,std::move(directory),selected);
    }
    NumericReadyPhaseTrace(ReadyTaskExecutor& workers,QString directory,std::optional<qint32> selected)
        : workers_(workers),directory_(std::move(directory)),selected_node_(selected) {}
    ~NumericReadyPhaseTrace() override {write_csv();}
    void ready(dataflow_runtime::ReadyTaskQueue& queue) noexcept override {workers_.ready(queue);}
    void completed() noexcept override {workers_.completed();}
    void trace(Event event,const Identity& identity) noexcept override {
        if(selected_node_?identity.node!=*selected_node_:identity.node!=21070 && identity.node!=12014)return;
        if(event!=Event::Ready && event!=Event::Start && event!=Event::Finish &&
           (!selected_node_ || event!=Event::Commit))return;
        const auto index=count_.fetch_add(1,std::memory_order_relaxed);
        if(index<samples_.size())samples_[index]=sample(event,identity);
    }
private:
    struct ThreadTime {quint64 ticks=0;bool valid=false;};
    struct Sample {
        Event phase;
        qint32 node;
        quint64 epoch,revision,ticket,slot_generation,causal_ticket,source_sequence,wall_ns;
        qint64 timestamp_ticks;
        quint32 thread;
        ThreadTime cpu;
    };
    static quint64 file_time(FILETIME time) noexcept {
        return (quint64(time.dwHighDateTime)<<32)|quint64(time.dwLowDateTime);
    }
    static ThreadTime thread_time() noexcept {
        FILETIME created{},exited{},kernel{},user{};
        if(!GetThreadTimes(GetCurrentThread(),&created,&exited,&kernel,&user))return {};
        return {file_time(kernel)+file_time(user),true};
    }
    static Sample sample(Event event,const Identity& id) noexcept {
        const auto wall=core::perf::now();
        return {event,id.node,id.delivery_epoch,id.delivery_revision,id.ticket,id.slot_generation,
            id.causal_ticket,id.causal_frame.source_sequence,wall,id.stamp.timestamp_ticks,
            GetCurrentThreadId(),event==Event::Start || event==Event::Finish?thread_time():ThreadTime{}};
    }
    static const char* phase_name(Event event) noexcept {
        if(event==Event::Ready)return "ready";
        if(event==Event::Start)return "start";
        if(event==Event::Commit)return "queue_release";
        return "finish";
    }
    static void write_sample(QTextStream& stream,const Sample& value) {
        stream<<phase_name(value.phase)<<','<<value.node<<','<<value.epoch<<','<<value.revision<<','
            <<value.ticket<<','<<value.slot_generation<<','<<value.causal_ticket<<','<<value.source_sequence
            <<','<<value.wall_ns<<','<<value.timestamp_ticks<<','<<value.thread<<',';
        if(value.cpu.valid)stream<<value.cpu.ticks;
        stream<<'\n';
    }
    std::pair<quint64,quint64> write_csv_samples(QTextStream& stream) const {
        stream<<"phase,node,epoch,revision,ticket,slot_generation,causal_ticket,source_sequence,"
            "wall_ns,timestamp_ticks,thread,thread_cpu_100ns\n";
        // Every slot has one writer. No writer remains after the engine joins.
        const auto total=count_.load(std::memory_order_relaxed);
        const auto retained=std::min(total,quint64(samples_.size()));
        for(quint64 index=0;index<retained;++index)write_sample(stream,samples_[index]);
        return {total,retained};
    }
    void write_csv() const {
        QTemporaryFile output(QDir(directory_).filePath("ready-phases-XXXXXX.csv"));
        if(!output.open()){qWarning()<<"Could not open ready-phase trace:"<<output.errorString();return;}
        QTextStream stream(&output);
        const auto [total,retained]=write_csv_samples(stream);
        stream.flush();
        if(stream.status()!=QTextStream::Ok || !output.flush()){
            qWarning()<<"Could not write ready-phase trace:"<<output.errorString();
            return;
        }
        output.setAutoRemove(false);
        qInfo()<<"Ready-phase trace:"<<output.fileName()<<"events:"<<retained<<"dropped:"<<total-retained;
    }
    ReadyTaskExecutor& workers_;
    const QString directory_;
    const std::optional<qint32> selected_node_;
    std::array<Sample,32768> samples_{};
    std::atomic<quint64> count_{0};
};
}
