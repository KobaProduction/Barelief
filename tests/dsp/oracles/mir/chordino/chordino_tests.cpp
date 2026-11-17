// SPDX-License-Identifier: GPL-2.0-or-later
#include "mir_chordino_ports/pipeline.h"
#include "mir_nnls_math/nnls.h"
#include "nnls_mutation.h"
#include <cmath>
#include <iostream>
namespace {
int failures=0;
void check(bool condition,const char* label) {if (!condition) {++failures;std::cerr<<label<<'\n';}}
void solver_case(int rows,int columns,int kind) {
    mir_nnls_test::State original(rows,columns,rows,kind);
    original.residual=0;
    const auto native=mir_nnls_math::solve_nnls(original.a,rows,columns,original.b);
    mir_nnls_test::run_original(original,rows,columns,rows);
    check(native.mode==original.mode,"NNLS mode");
    check(native.residual==original.residual,"NNLS residual");
    for (int i=0;i<columns;++i) {
        check(native.activation[i]==original.x[i],"NNLS activation");
        check(native.dual[i]==original.w[i],"NNLS dual");
    }
}
void pipeline_case() {
    using namespace mir_chordino_ports;
    Pipeline pipeline(44100,EntryPoint::NnlsChroma);
    check(pipeline.initialize(1,2048,1024),"initialize native geometry");
    std::vector<float> input(1026,0);
    auto initial=pipeline.process(input,{0,-500});
    auto remaining=pipeline.remaining_features();
    check(initial.at(0)[0].timestamp==SourceRealTime(0,-500),"negative input timestamp");
    check(remaining.size()==5,"NNLS all EOF groups");
    check(remaining.at(2)[0].values.size()==84,"NNLS semitone shape");
    pipeline.reset();check(pipeline.remaining_features().empty(),"native reset clears history");
    Pipeline chord(44100,EntryPoint::Chordino);chord.initialize(1,2048,1024);
    chord.process(input,{1,0});auto events=chord.remaining_features();
    check(events.at(0).size()==2,"Chordino EOF final N retained");
    check(events.at(0).front().label=="N" && events.at(0).back().label=="N","Chordino labels");
    check(!events.contains(1),"absent native note group retained as absent");
}
}
int main() {
    for (int kind=0;kind<5;++kind) {solver_case(32,12,kind);solver_case(256,48,kind);}
    solver_case(4,7,1);solver_case(1,4,1);solver_case(256,0,1);
    for (int kind=0;kind<5;++kind) {
        failures+=mir_nnls_test::mutation(32,12,kind);
        failures+=mir_nnls_test::mutation(256,48,kind);
    }
    failures+=mir_nnls_test::mutation(4,7,1);failures+=mir_nnls_test::mutation(1,4,1);
    failures+=mir_nnls_test::mutation(256,0,1);
    pipeline_case();return failures?1:0;
}
