// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "typed_observer_writer.h"
#include "call_groups.h"
#include <mir_source_time/source_feature.h>
namespace mir_e_test {
struct EventColumns {
    std::vector<std::vector<float>> values;
    std::vector<std::string> labels;
    std::vector<std::int32_t> call,has_time,sec,nsec,has_duration,dsec,dnsec;
    std::vector<std::int32_t> observed_calls,present;
    void observe(int call,bool exists) {observed_calls.push_back(call);present.push_back(exists);}
    template<class Feature> void append(const Feature& f,int c) {
        values.push_back(f.values);labels.push_back(f.label);call.push_back(c);
        has_time.push_back(f.has_timestamp);sec.push_back(f.timestamp.sec);nsec.push_back(f.timestamp.nsec);
        has_duration.push_back(f.has_duration);dsec.push_back(f.duration.sec);dnsec.push_back(f.duration.nsec);
    }
    void write(mir_observer_v2::Writer& writer,const std::string& prefix) const {
        writer.write(prefix+"_observedCall",observed_calls);writer.write(prefix+"_present",present);
        writer.write(prefix+"_values",values);writer.write(prefix+"_labels",labels);writer.write(prefix+"_call",call);
        writer.write(prefix+"_hasTime",has_time);writer.write(prefix+"_sec",sec);writer.write(prefix+"_nsec",nsec);
        writer.write(prefix+"_hasDuration",has_duration);writer.write(prefix+"_durationSec",dsec);writer.write(prefix+"_durationNsec",dnsec);
    }
};
template<class Features> void append(std::vector<EventColumns>& columns,const Features& features,int call,CallGroups* groups=nullptr) {
    if (groups) groups->append(features,call);
    for (std::size_t i=0;i<columns.size();++i) columns[i].observe(call,features.find(int(i))!=features.end());
    for (const auto& [group,events]:features) for (const auto& event:events) columns.at(group).append(event,call);
}
}
