#pragma once
#include <QMetaObject>
#include <QObject>
#include <QSemaphore>
#include <QPointer>
#include <QThread>
#include <functional>
#include <stdexcept>
#include "numeric_thread_environment.h"

namespace pipeline::numeric_engine_detail {
// One cold slot, never a second DSP pool. Graph preparation needs quiescence.
// A History copy only pins the scheduler strands backing its borrowed view.
class NumericColdThread final {
    QThread thread_;
    QPointer<QObject> receiver_=new QObject;
    QSemaphore started_;
    bool initialized_=false;
public:
    NumericColdThread() {
        receiver_->moveToThread(&thread_);
        QObject::connect(&thread_,&QThread::finished,receiver_,&QObject::deleteLater);
        QObject::connect(&thread_,&QThread::started,receiver_,[this]{initialized_=initialize_numeric_thread();started_.release();},Qt::DirectConnection);
        thread_.setStackSize(2*1024*1024);thread_.start();
        if(!started_.tryAcquire(1,5000) || !initialized_){stop();if(receiver_)delete receiver_.data();throw std::runtime_error("Cold preparation worker startup failed");}
    }
    ~NumericColdThread(){stop();}
    bool post(std::function<void()> work) {
        return QMetaObject::invokeMethod(receiver_,std::move(work),Qt::QueuedConnection);
    }
    bool synchronize(std::function<void()> work) {
        return QMetaObject::invokeMethod(receiver_,std::move(work),Qt::BlockingQueuedConnection);
    }
    void stop() noexcept {thread_.quit();thread_.wait();}
};
}
