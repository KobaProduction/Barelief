#pragma once

#include <graph_core/detail/frame_bridge.h>
#include <pipeline/numeric_delivery.h>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>

#include <memory>
#include <optional>
#include <utility>

namespace desktop_frame_fixture {
// Tests that construct SDK frames adapt them at the fixture boundary. The
// public desktop ingress only sees Core frames and preserves their ownership.
template<class Engine>
signal_contracts::Status feed(Engine& engine,std::int32_t node,const signal_contracts::DataFrameView& frame) {
    return signal_contracts::Status(engine.feed_frame(node,graph_core::frames::detail::own_view(frame)));
}

template<class Engine>
signal_contracts::Status feed_owned(Engine& engine,std::int32_t node,const graph_core::frames::OwnedFrame& frame,
    std::optional<std::uint64_t> ordinal={},std::shared_ptr<const void> owner={},std::optional<std::uint64_t> filled={},std::uint16_t port=0) {
    return signal_contracts::Status(engine.feed_owned_frame(node,frame,ordinal,std::move(owner),filled,port));
}

template<class Engine>
signal_contracts::Status feed_owned(Engine& engine,std::int32_t node,const signal_contracts::OwnedDataFrame& frame,
    std::optional<std::uint64_t> ordinal={},std::shared_ptr<const void> owner={},std::optional<std::uint64_t> filled={},std::uint16_t port=0) {
    const auto retained=graph_core::frames::InternalFrameAccess::own(frame);
    return signal_contracts::Status(engine.feed_owned_frame(node,retained,ordinal,std::move(owner),filled,port));
}

template<class Engine>
signal_contracts::Status query(Engine& engine,const pipeline::EndpointIdentity& endpoint,pipeline::DeliveredNumericFrame& frame,
    std::uint64_t* ordinal=nullptr,std::uint64_t* filled=nullptr) {
    return signal_contracts::Status(engine.query_numeric(endpoint,frame,ordinal,filled));
}
template<class Attempt>
signal_contracts::Status await_ready(Attempt&& attempt) {
    using signal_contracts::Status;
    QElapsedTimer timer;timer.start();
    for(;;){
        const auto status=attempt();
        if(status!=Status::would_block || timer.elapsed()>=3000)return status;
        QCoreApplication::processEvents();QThread::msleep(1);
    }
}
template<class Engine>
signal_contracts::Status query_until_ready(Engine& engine,const pipeline::EndpointIdentity& endpoint,pipeline::DeliveredNumericFrame& frame,
    std::uint64_t* ordinal=nullptr,std::uint64_t* filled=nullptr) {
    return await_ready([&]{return query(engine,endpoint,frame,ordinal,filled);});
}
}
