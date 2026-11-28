// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once
#include <pipeline/audio_source.h>
#include <pipeline/owned_frame.h>
#include <domain/graph/processing_model.h>
#include <memory>

class QCoreApplication;
class ValueProbe;
namespace pipeline {class NumericEngine;}

class ProjectSyntheticInput {
public:
    struct Scope {unsigned packets;domain::NodeId frame_node;unsigned frames;};
    ProjectSyntheticInput(const domain::NumericProcessingGraph&,Scope);
    ~ProjectSyntheticInput();
    pipeline::AudioSourceFactory factory();
    int run(QCoreApplication&,pipeline::NumericEngine&,const ValueProbe&,const pipeline::DeliveryStamp& applied,int watchdog_ms);

private:
    struct State;
    std::unique_ptr<State> state_;
};
