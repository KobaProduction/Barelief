// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <graph_core/test_signal_generator.h>
#include <pipeline/numeric_engine.h>
#include <QJsonDocument>
#include <QTimer>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>
#ifdef Q_OS_WIN
#include <QtCore/qt_windows.h>
#endif

namespace rhythm_capture_fixture {
using EngineRef=std::shared_ptr<std::atomic<pipeline::NumericEngine*>>;
using PacketBudget=std::shared_ptr<std::atomic_uint>;
enum class StreamPace {Realtime,Held,Warmup,Bounded};
using StreamClock=std::chrono::steady_clock;

inline std::uint64_t wall_ns(StreamClock::time_point time) noexcept {
    return std::uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(time.time_since_epoch()).count());
}

enum class DeadlineWait {AlreadyDue,HighResolution,Standard,Count};

class MatchedDeadlineWait {
public:
    MatchedDeadlineWait() {
#ifdef Q_OS_WIN
        timer_=CreateWaitableTimerExW(nullptr,nullptr,CREATE_WAITABLE_TIMER_HIGH_RESOLUTION,TIMER_MODIFY_STATE|SYNCHRONIZE);
#endif
    }
    MatchedDeadlineWait(const MatchedDeadlineWait&)=delete;
    MatchedDeadlineWait& operator=(const MatchedDeadlineWait&)=delete;
    ~MatchedDeadlineWait() {
#ifdef Q_OS_WIN
        if(timer_)CloseHandle(timer_);
#endif
    }
    DeadlineWait until(StreamClock::time_point deadline) const {
        const auto now=StreamClock::now();
        if(now>=deadline)return DeadlineWait::AlreadyDue;
#ifdef Q_OS_WIN
        if(wait_high_resolution(std::chrono::ceil<std::chrono::nanoseconds>(deadline-now)) &&
           StreamClock::now()>=deadline)return DeadlineWait::HighResolution;
#endif
        std::this_thread::sleep_until(deadline);
        return DeadlineWait::Standard;
    }

private:
#ifdef Q_OS_WIN
    bool wait_high_resolution(std::chrono::nanoseconds remaining) const {
        if(!timer_)return false;
        LARGE_INTEGER due{};
        due.QuadPart=-((remaining.count()-1)/100+1);
        return SetWaitableTimer(timer_,&due,0,nullptr,nullptr,FALSE) &&
            WaitForSingleObject(timer_,INFINITE)==WAIT_OBJECT_0;
    }
    HANDLE timer_=nullptr;
#endif
};

struct PaceWake {
    StreamClock::time_point due,resumed;
    DeadlineWait backend=DeadlineWait::AlreadyDue;
    bool after_callback=false;
};

struct PaceDeadline {
    StreamClock::time_point due;
    std::uint64_t skipped=0;
    bool started_after_miss=false;
};

inline PaceDeadline anchored_deadline(StreamClock::time_point due,StreamClock::time_point started,
                                      StreamClock::time_point finished,StreamClock::duration period) noexcept {
    const auto next=due+period;
    if(finished<=next)return {next};
    // At least the next nominal opportunity passed during the wake or callback.
    // Resume at the earliest time that leaves one period between starts.
    const auto rebased=std::max(started+period,finished);
    const auto elapsed=finished-due;
    const bool reuses_deadline=rebased==finished && elapsed%period==StreamClock::duration::zero();
    return {rebased,std::uint64_t(elapsed/period)-std::uint64_t(reuses_deadline),started>=next};
}

struct PaceCallback {
    StreamClock::time_point started,finished;
    StreamClock::duration period;
    PaceWake wake;
    PaceDeadline next;
};

struct PaceDistribution {
    static constexpr std::array<std::uint64_t,12> upper_us{100,250,500,1000,2000,5000,9000,10000,11000,15000,17000,25000};
    std::array<std::uint64_t,upper_us.size()+1> counts{};
    std::uint64_t total_ns=0,max_ns=0;

    void add(std::uint64_t ns) noexcept {
        const auto bucket=std::lower_bound(upper_us.begin(),upper_us.end(),ns,
            [](auto upper,auto duration_ns){return upper*1000<duration_ns;});
        ++counts[std::size_t(bucket-upper_us.begin())];
        total_ns+=ns;
        max_ns=std::max(max_ns,ns);
    }
};

struct PaceTiming {
    PaceDistribution start_gaps,wake_lateness,wake_to_start,deadline_lateness,callback_work;
    std::array<std::uint64_t,std::size_t(DeadlineWait::Count)> waits{};
    std::uint64_t last_start_ns=0;
    std::uint64_t skipped_deadlines=0,late_start_rebases=0,callback_rebases=0,callback_overruns=0;

    void note(const PaceCallback& callback) noexcept {
        const auto started=wall_ns(callback.started),finished=wall_ns(callback.finished);
        callback_work.add(finished-started);
        if(callback.finished-callback.started>callback.period)++callback_overruns;
        if(callback.next.skipped)note_rebase(callback.next);
        if(last_start_ns)start_gaps.add(started-last_start_ns);
        // The first callback of each phase comes out of a held gate. Its
        // wake-up says nothing about the steady callback cadence.
        if(last_start_ns && callback.wake.after_callback)note_wake(started,callback.wake);
        last_start_ns=started;
    }

private:
    void note_rebase(const PaceDeadline& next) noexcept {
        skipped_deadlines+=next.skipped;
        if(next.started_after_miss)++late_start_rebases;
        else ++callback_rebases;
    }
    void note_wake(std::uint64_t started,const PaceWake& wake) noexcept {
        const auto deadline=wall_ns(wake.due),resumed=wall_ns(wake.resumed);
        wake_lateness.add(resumed>deadline?resumed-deadline:0);
        wake_to_start.add(started-resumed);
        deadline_lateness.add(started>deadline?started-deadline:0);
        ++waits[std::size_t(wake.backend)];
    }
};
struct IngressRange {
    // Both ranges are zero-based and half-open, within one capture instance.
    std::uint64_t source=0,first_callback=0,next_callback=0,first_sample=0,next_sample=0;
    std::uint64_t started_ns=0,finished_ns=0;
    std::size_t sample_rate=0;
    PaceTiming pacing;
};
class StreamSchedule {
    struct Phase {
        StreamPace pace=StreamPace::Realtime;
        std::uint64_t limit=0,id=0;

        bool permits(const pipeline::AudioFrame& frame) const noexcept {
            if(pace==StreamPace::Held)return false;
            return (pace==StreamPace::Realtime && !limit) || (frame.sample_position<=limit &&
                frame.frame_count<=limit-frame.sample_position);
        }
    };
public:
    void start(StreamPace pace,std::uint64_t limit=0) {
        std::unique_lock lock(mutex);
        close_phase(lock);
        ranges.clear();
        phase_={pace,limit,phase_.id+1};
    }
    bool reached_limit(std::size_t sources=1) const {
        std::lock_guard lock(mutex);
        return ranges.size()==sources && std::all_of(ranges.begin(),ranges.end(),[this](const auto& range){
            return range.next_sample==phase_.limit;
        });
    }
    std::vector<IngressRange> hold() {
        std::unique_lock lock(mutex);
        close_phase(lock);
        return ranges;
    }
    std::uint64_t allocate_source() noexcept {return ++source_count_;}

private:
    friend class Capture;
    class CaptureReservation {
    public:
        CaptureReservation(StreamSchedule& schedule,const pipeline::AudioFrame& frame):schedule_(schedule) {
            std::lock_guard lock(schedule_.mutex);
            if(!schedule_.phase_.permits(frame))return;
            if(schedule_.phase_.pace==StreamPace::Warmup && schedule_.in_flight_)return;
            phase_=schedule_.phase_;
            ++schedule_.in_flight_;
        }
        CaptureReservation(const CaptureReservation&)=delete;
        CaptureReservation& operator=(const CaptureReservation&)=delete;
        ~CaptureReservation() {
            if(!*this)return;
            std::lock_guard lock(schedule_.mutex);
            if(!--schedule_.in_flight_)schedule_.settled_.notify_all();
        }
        explicit operator bool() const noexcept {return phase_.pace!=StreamPace::Held;}
        const Phase& phase() const noexcept {return phase_;}
        void note(std::uint64_t source,const pipeline::AudioFrame& frame,const PaceCallback& callback) {
            std::lock_guard lock(schedule_.mutex);
            schedule_.note(source,frame,callback);
        }
    private:
        StreamSchedule& schedule_;
        Phase phase_{StreamPace::Held};
    };
    void close_phase(std::unique_lock<std::mutex>& lock) {
        // The GUI is the only phase controller. Successful callbacks record
        // their ranges in the old phase before acknowledging completion.
        phase_.pace=StreamPace::Held;
        settled_.wait(lock,[this]{return !in_flight_;});
    }
    void note(std::uint64_t source,const pipeline::AudioFrame& frame,const PaceCallback& callback) {
        const auto start=wall_ns(callback.started),end=wall_ns(callback.finished);
        const auto found=std::find_if(ranges.begin(),ranges.end(),[source](const auto& range){return range.source==source;});
        if(found==ranges.end()) {
            ranges.push_back({source,frame.sequence-1,frame.sequence,frame.sample_position-frame.frame_count,
                frame.sample_position,start,end,frame.sample_rate,{}});
            ranges.back().pacing.note(callback);
            return;
        }
        found->next_callback=frame.sequence;
        found->next_sample=frame.sample_position;
        found->finished_ns=end;
        found->pacing.note(callback);
    }
    mutable std::mutex mutex;
    std::vector<IngressRange> ranges;
    std::atomic_uint64_t source_count_{0};
    std::condition_variable settled_;
    Phase phase_;
    std::size_t in_flight_=0;
};
struct StreamProgress {
    std::shared_ptr<StreamSchedule> schedule;
    std::atomic_uint64_t packets{0},late_callbacks{0},long_callbacks{0},max_callback_ns{0};
    std::uint64_t load() const noexcept {return packets.load(std::memory_order_relaxed);}
    void note(std::chrono::nanoseconds late,std::chrono::nanoseconds elapsed,std::chrono::nanoseconds period) noexcept {
        if(late>period)late_callbacks.fetch_add(1,std::memory_order_relaxed);
        if(elapsed>period)long_callbacks.fetch_add(1,std::memory_order_relaxed);
        const auto duration=std::uint64_t(elapsed.count());
        auto longest=max_callback_ns.load(std::memory_order_relaxed);
        while(duration>longest && !max_callback_ns.compare_exchange_weak(longest,duration,std::memory_order_relaxed)){}
        packets.fetch_add(1,std::memory_order_relaxed);
    }
};
using StreamPackets=std::shared_ptr<StreamProgress>;

inline std::uint64_t counter(const QJsonObject& diagnostics,const char* name) {
    return diagnostics.value(QLatin1String(name)).toString().toULongLong();
}

// Keep the real capture, prepared graph and GUI delivery boundary. Pace the
// producer using owned PCM backlog so this receipt fixture supplies
// contiguous PCM under load while the live overflow tests exercise drops.
class Capture final:public pipeline::IAudioSource {
public:
    Capture(pipeline::AudioSourceKind kind,EngineRef engine,std::size_t block,PacketBudget budget,StreamPackets stream)
        :kind_(kind),engine_(std::move(engine)),budget_(std::move(budget)),stream_(std::move(stream)) {
        if(stream_ && stream_->schedule)stream_source_=stream_->schedule->allocate_source();
        timer_.setInterval(5);
        QObject::connect(&timer_,&QTimer::timeout,&timer_,[this]{produce();});
        frame_.channel_count=1;frame_.frame_count=block;frame_.generation=1;
        frame_.samples.resize(frame_.frame_count);
    }
    ~Capture() override {stop();}
    void configure(const QJsonObject& settings) override {
        sweep_.sample_rate=std::uint32_t(settings.value("sample_rate").toInt(48000));
        frame_.sample_rate=sweep_.sample_rate;
    }
    void start() override {
        if(is_running())return;
        if(stream_)producer_=std::jthread([this](std::stop_token stop){run_stream(stop);});
        else timer_.start();
        if(status_)status_(true,{});
    }
    void stop() override {
        timer_.stop();
        if(producer_.joinable()){producer_.request_stop();producer_.join();}
    }
    bool is_running() const override {return producer_.joinable() || timer_.isActive();}
    pipeline::AudioSourceKind source() const override {return kind_;}
    void set_audio_handler(AudioHandler handler) override {audio_=std::move(handler);}
    void set_status_handler(StatusHandler handler) override {status_=std::move(handler);}
    void set_lifecycle_handler(LifecycleHandler) override {}
private:
    static bool ready(pipeline::NumericEngine& engine) {
        const auto scheduler=engine.scheduler_diagnostics();
        return !scheduler.value("admission_closed").toBool() && !counter(scheduler,"pcm_pending_packets");
    }
    bool ready_to_warm() const {
        auto* engine=engine_->load();
        return engine && ready(*engine);
    }
    bool consume_budget() const noexcept {
        if(!budget_)return true;
        auto remaining=budget_->load();
        return remaining && budget_->compare_exchange_strong(remaining,remaining-1);
    }
    void produce() {
        auto* const engine=engine_->load();
        if(!engine || !audio_ || (budget_ && !budget_->load()) || !ready(*engine) || !consume_budget())return;
        if(!publish()){
            stop();if(status_)status_(false,QStringLiteral("Synthetic rhythm capture rendering failed"));return;
        }
    }
    bool publish() {
        if(!audio_ || generator_.render(sweep_,frame_.samples)!=graph_core::frames::Status::ok)return false;
        frame_.discontinuity=frame_.sequence++==0;
        frame_.timestamp_ns=std::int64_t(frame_.sample_position*1000000000/frame_.sample_rate);
        audio_(frame_);frame_.sample_position+=frame_.frame_count;
        return true;
    }
    void run_stream(std::stop_token stop) {
        if(stream_->schedule){run_scheduled_stream(stop);return;}
        using Clock=std::chrono::steady_clock;
        const auto period=std::chrono::nanoseconds(frame_.frame_count*1000000000ULL/frame_.sample_rate);
        auto next=Clock::now();
        while(!stop.stop_requested()){
            const auto started=Clock::now();
            if(!publish())return;
            stream_->note(std::chrono::duration_cast<std::chrono::nanoseconds>(started-next),
                          std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-started),period);
            next+=period;
            std::this_thread::sleep_until(next);
        }
    }
    enum class ScheduledCapture {Held,Sent,Failed};
    PaceDeadline next_capture_deadline(const StreamSchedule::Phase& phase,const PaceCallback& callback) const noexcept {
        if(phase.pace!=StreamPace::Bounded || !phase.permits(frame_))return {callback.started+callback.period};
        const auto nominal=callback.wake.after_callback?callback.wake.due:callback.started;
        return anchored_deadline(nominal,callback.started,callback.finished,callback.period);
    }
    ScheduledCapture scheduled_capture(StreamClock::time_point& due,std::chrono::nanoseconds period,PaceWake wake) {
        try {
            StreamSchedule::CaptureReservation reserved(*stream_->schedule,frame_);
            if(!reserved || (reserved.phase().pace==StreamPace::Warmup && !ready_to_warm()))return ScheduledCapture::Held;
            return publish_scheduled(reserved,due,period,wake);
        } catch(...) {
            return ScheduledCapture::Failed;
        }
    }
    ScheduledCapture publish_scheduled(StreamSchedule::CaptureReservation& reserved,StreamClock::time_point& due,
                                       std::chrono::nanoseconds period,PaceWake wake) {
        const auto& phase=reserved.phase();
        const auto previous_phase=std::exchange(scheduled_phase_,phase.id);
        wake.after_callback=wake.after_callback && previous_phase==phase.id;
        const auto started=StreamClock::now();
        if(!publish())return ScheduledCapture::Failed;
        const auto finished=StreamClock::now();
        PaceCallback callback{started,finished,period,wake,{}};
        callback.next=next_capture_deadline(phase,callback);
        reserved.note(stream_source_,frame_,callback);
        stream_->note(started-due,finished-started,period);
        due=callback.next.due;
        return ScheduledCapture::Sent;
    }
    void run_scheduled_stream(std::stop_token stop) {
        const auto period=std::chrono::nanoseconds(frame_.frame_count*1000000000ULL/frame_.sample_rate);
        const MatchedDeadlineWait wait;
        auto due=StreamClock::now();
        PaceWake wake{due,due};
        while(!stop.stop_requested()) {
            const auto captured=scheduled_capture(due,period,wake);
            if(captured==ScheduledCapture::Failed)return;
            if(captured==ScheduledCapture::Held){
                due=StreamClock::now()+std::chrono::milliseconds(1);
                std::this_thread::sleep_until(due);
                wake.after_callback=false;
                continue;
            }
            const auto backend=wait.until(due);
            wake={due,StreamClock::now(),backend,true};
        }
    }
    pipeline::AudioSourceKind kind_;
    EngineRef engine_;
    PacketBudget budget_;
    StreamPackets stream_;
    std::uint64_t stream_source_=0,scheduled_phase_=0;
    QTimer timer_;
    graph_core::TestSignalGenerator generator_;
    graph_core::TestSignalSweep sweep_;
    pipeline::AudioFrame frame_;
    AudioHandler audio_;
    StatusHandler status_;
    std::jthread producer_;
};

inline pipeline::AudioSourceFactory factory(const EngineRef& engine,std::size_t block=512,PacketBudget budget={},StreamPackets stream={}) {
    return [engine,block,budget=std::move(budget),stream=std::move(stream)](pipeline::AudioSourceKind kind){
        return std::make_unique<Capture>(kind,engine,block,budget,stream);
    };
}

inline void report_delivery(const pipeline::NumericEngine& engine) {
    const auto diagnostic=engine.snapshot().diagnostics;
    const QJsonObject receipt{{"scheduler",engine.scheduler_diagnostics()},{"pcm",diagnostic.value("pcm_packet_queues")},
        {"delivery",diagnostic.value("queues")},{"ready_tasks",diagnostic.value("ready_tasks")}};
    std::fprintf(stderr,"Rhythm GUI delivery diagnostics: %s\n",QJsonDocument(receipt).toJson(QJsonDocument::Compact).constData());
}
}
