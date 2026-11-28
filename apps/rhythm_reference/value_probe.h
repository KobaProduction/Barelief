// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <pipeline/numeric_engine.h>
#include <QJsonObject>
#include <memory>

class ValueProbe {
public:
    struct Lineage {
        std::uint64_t count=0;
        pipeline::DeliveryStamp fence;
        pipeline::SessionFrameStamp first,last;
        std::uint64_t sample_step=0;
        bool continuous=true;
        QJsonObject report() const;
        void observe(const pipeline::DeliveredNumericFrame&) noexcept;
    };
    ValueProbe(pipeline::NumericEngine&,const domain::NumericProcessingGraph&,const QString& endpoint,bool capture_lineage=false);
    ValueProbe(pipeline::NumericEngine&,pipeline::EndpointIdentity,bool capture_lineage);
    ~ValueProbe();
    bool satisfied() const;
    domain::NodeId node() const;
    Lineage lineage() const;
    QJsonObject report(bool with_lineage=false) const;
private:
    struct State;
    pipeline::NumericEngine& engine_;
    std::shared_ptr<State> state_;
    std::uint64_t token_=0;
};
