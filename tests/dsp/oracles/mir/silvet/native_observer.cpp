// SPDX-License-Identifier: GPL-2.0-or-later
// Whole native E observer: common F transport; no upstream runtime link.
#include "mir_silvet_ports/pipeline.h"
#include "mir_chordino_ports/pipeline.h"
#include "mir_chordino_ports/spectrum_input.h"
#include "native_pocketfft_service.h"
#include "typed_observer_io.h"
#include "event_columns.h"
#include "observer_case.h"
#include <algorithm>
#include <iostream>
namespace {
using namespace mir_e_test;
int silvet(const Request& r) {
    mir_silvet_ports::Pipeline pipeline(r.rate,mir_fourier::make_pocketfft_native_service(1u<<20));
    pipeline.setParameter("mode",r.variant=="live"?0.f:1.f);
    if (!pipeline.initialise(1,r.block,r.block)) return 20;
    std::vector<mir_e_test::EventColumns> events(7);
    int calls=feed(r,r.block,[&](auto& frame,auto time,int call) {const float* input=frame.data();mir_e_test::append(events,pipeline.process(&input,time),call);});
    mir_e_test::append(events,pipeline.getRemainingFeatures(),-1);
    write(r,metadata(r,pipeline.source_column_hop()),events,calls,int(r.block));return 0;
}
int chordino(const Request& r) {
    auto entry=r.variant=="chordino"?mir_chordino_ports::EntryPoint::Chordino:mir_chordino_ports::EntryPoint::NnlsChroma;
    mir_chordino_ports::Pipeline pipeline(r.rate,entry);
    if (!pipeline.initialize(1,2048,r.block)) return 20;
    mir_chordino_ports::SpectrumInput input(r.rate,r.block,mir_fourier::make_pocketfft_native_service(1u<<20));
    std::vector<mir_e_test::EventColumns> events(r.variant=="chordino"?4:6);
    int calls=feed(r,2048,[&](auto& frame,auto time,int call) {mir_e_test::append(events,pipeline.process(input.spectrum(frame),input.timestamp(time)),call);});
    mir_e_test::append(events,pipeline.remaining_features(),-1);
    write(r,metadata(r),events,calls,2048);return 0;
}
}
int main(int argc,char** argv) {
    try {auto r=request(argc,argv);return r.variant=="live" || r.variant=="hq"?silvet(r):chordino(r);}
    catch (const std::exception& error) {std::cerr<<error.what()<<'\n';return 21;}
}
