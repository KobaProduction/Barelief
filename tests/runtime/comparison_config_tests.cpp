// SPDX-License-Identifier: AGPL-3.0-or-later
#include "comparison_config.h"
#include <QCoreApplication>
#include <QJsonArray>
#include <QTemporaryFile>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

namespace {
void check(bool value,const char* message) {
    if(!value){std::fprintf(stderr,"FAIL comparison configuration: %s\n",message);std::exit(1);}
}
void apply(const QByteArray& bytes,full_comparison::Config& config) {
    QTemporaryFile file;check(file.open(),"create temporary cold config");
    check(file.write(bytes)==bytes.size() && file.flush(),"write exact config bytes");
    file.close();apply_comparison_config(file.fileName(),config);
}
void rejected(const QByteArray& bytes) {
    full_comparison::Config config;const auto original=comparison_librosa_configuration(config.librosa);bool failed=false;
    try{apply(bytes,config);}catch(const std::invalid_argument&){failed=true;}
    check(failed,"malformed/unsupported configuration rejected");
    check(comparison_librosa_configuration(config.librosa)==original,"failed parse preserves complete original configuration");
}
void actual_detrended_group_configuration() {
    full_comparison::Config config;
    apply(R"({"schema":"rhythm-comparison-config.v1","librosa":{"mel_bands":4,"groups":[[0,1],[2,3]],"selected_group":1,"detrend":true,"onset_center":true,"lag":2,"frequency_maximum":3,"acf_evidence":"auto","onset_aggregation":2,"tempo_aggregation":0,"ratio_factors":[0.5,1,2],"peak_settings":{"wait":1,"delta":0.05,"normalize":true,"selection":0}}})",config);
    const auto actual=comparison_librosa_configuration(config.librosa);
    check(config.librosa.detrend && config.librosa.onset_center && config.librosa.selected_group==1,"explicit controls reach accepted typed configuration");
    check(actual.value("selected_acf_evidence")=="complex_magnitude","signed detrend selects supported complex-magnitude evidence");
    check(actual.value("groups").toArray().size()==2 && actual.value("ratio_factors").toArray().size()==3,"full groups and ratio factors preserved");
    check(actual.value("peak_settings").toObject().value("wait").toInt()==1,"exact accepted peak settings preserved");
    check(actual.value("history_seconds").toInt()==12 && actual.value("tempogram_seconds").toInt()==8,"unspecified actual defaults exported");
}
void atomic_rejections() {
    rejected("{");
    rejected(R"({"schema":"rhythm-comparison-config.v2","librosa":{}})");
    rejected(R"({"schema":"rhythm-comparison-config.v1","unknown":true,"librosa":{}})");
    rejected(R"({"schema":"rhythm-comparison-config.v1","librosa":{"detrend":"true"}})");
    rejected(R"({"schema":"rhythm-comparison-config.v1","librosa":{"lag":1.5}})");
    rejected(R"({"schema":"rhythm-comparison-config.v1","librosa":{"detrend":true,"acf_evidence":"real"}})");
    rejected(R"({"schema":"rhythm-comparison-config.v1","librosa":{"groups":[[128]]}})");
    rejected(R"({"schema":"rhythm-comparison-config.v1","librosa":{"ratio_factors":[0]}})");
    rejected(R"({"schema":"rhythm-comparison-config.v1","librosa":{"log_prior":{"node":1,"port":0}}})");
    rejected(R"({"schema":"rhythm-comparison-config.v1","librosa":{"peak_settings":{"sample_rate":48000}}})");
    rejected(R"({"schema":"rhythm-comparison-config.v1","librosa":{"peak_settings":{"post_max":0}}})");
}
}
int main(int argc,char** argv) {
    QCoreApplication app(argc,argv);actual_detrended_group_configuration();atomic_rejections();
    std::puts("comparison configuration tests passed");return 0;
}
