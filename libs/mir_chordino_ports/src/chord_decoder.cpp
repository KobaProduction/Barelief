// SPDX-License-Identifier: GPL-2.0-or-later
// Adapted from Chordino.cpp/viterbi.cpp, Mauch/QMUL, 2008-2010.
#include "mir_chordino_ports/chord_stages.h"
#include <cmath>
#include <dsp_kernels/sparse_markov.h>
namespace mir_chordino_ports {
namespace {
void initial_frame(DecodedChords& out,const std::vector<double>& observation) {
    int states=static_cast<int>(observation.size());
    double sum=0;
    for (int i=0;i<states;++i) {out.delta[i]=(i==states-1?1.0:0.0)*observation[i];sum+=out.delta[i];}
    for (int i=0;i<states;++i) out.delta[i]/=sum;
    out.scale.push_back(1.0/sum);
}
std::pair<int,double> best_transition(const DecodedChords& out,int frame,int destination,int states) {
    using Predecessor=dsp_kernels::ViterbiPredecessor<double,int>;
    const auto candidate=[&](std::size_t position) {
        const auto state=static_cast<int>(position);
        const double probability=state==destination?0.99:(1-0.99)/(states-1);
        return Predecessor{out.delta[(frame-1)*states+state]*probability,state};
    };
    const auto best=dsp_kernels::viterbi_transition_max(0,states,Predecessor{0.,states-1},candidate);
    return {best.index,best.score};
}
void normalize_delta(DecodedChords& out,int frame,int states,double sum) {
    for (int state=0;state<states;++state) out.delta[frame*states+state]=sum>0?out.delta[frame*states+state]/sum:1.0/states;
    out.scale.push_back(sum>0?1.0/sum:1.0);
}
void forward_frame(DecodedChords& out,std::vector<std::vector<int>>& predecessors,int frame,
                   const std::vector<double>& observation) {
    int states=static_cast<int>(observation.size());
    double sum=0;
    for (int destination=0;destination<states;++destination) {
        int state=states-1;double best=0;
        if (observation[destination]>0) {
            auto transition=best_transition(out,frame,destination,states);
            state=transition.first;best=transition.second;
        }
        out.delta[frame*states+destination]=best*observation[destination];
        sum+=out.delta[frame*states+destination];predecessors[frame][destination]=state;
    }
    normalize_delta(out,frame,states,sum);
}
void backward(DecodedChords& out,const std::vector<std::vector<int>>& predecessors,int states,int frames) {
    using Predecessor=dsp_kernels::ViterbiPredecessor<double,int>;
    const auto candidate=[&](std::size_t state) {
        return Predecessor{out.delta[(frames-1)*states+state],static_cast<int>(state)};
    };
    const auto best=dsp_kernels::viterbi_transition_max(0,states,Predecessor{0.,out.path[frames-1]},candidate);
    out.path[frames-1]=best.index;
    for (int frame=frames-2;frame>=0;--frame) out.path[frame]=predecessors[frame+1][out.path[frame+1]];
}
void change_and_likelihood(DecodedChords& out,int states,int frames) {
    out.change.assign(frames,0);
    for (int frame=1;frame<frames;++frame) {
        for (int state=0;state<states;++state) {
            double numerator=out.delta[(frame-1)*states+state],denominator=out.delta[frame*states+state];
            double epsilon=1e-7;
            if (denominator<epsilon) denominator=epsilon;
            out.change[frame-1]+=numerator*std::log(numerator/denominator+epsilon);
        }
    }
    for (double scale:out.scale) out.log_likelihood.push_back(-std::log(scale));
}
}
namespace {
double chord_value(std::span<const float> chroma,const ChordDictionary& dictionary,std::size_t chord) {
    double value=0;
    for (int bin=0;bin<24;++bin) value+=dictionary.profiles[24*chord+bin]*chroma[bin];
    if (chord+1==dictionary.labels.size()) value*=.7;
    if (value<0) value=0;
    if (value>200) value=200;
    return std::pow(1.3,value);
}
}
std::vector<double> chord_salience(std::span<const float> chroma,const ChordDictionary& dictionary) {
    std::vector<double> result;
    double sum=0;
    for (std::size_t chord=0;chord<dictionary.labels.size();++chord) {
        double value=chord_value(chroma,dictionary,chord);sum+=value;result.push_back(value);
    }
    if (sum>0) for (double& value:result) value/=sum;
    else result.back()=1;
    return result;
}
DecodedChords decode_chords(const std::vector<std::vector<double>>& observation) {
    DecodedChords result;
    if (observation.empty()) return result;
    int frames=static_cast<int>(observation.size()),states=static_cast<int>(observation[0].size());
    result.delta.resize(frames*states);result.path.assign(frames,states-1);
    std::vector<std::vector<int>> predecessors(frames,std::vector<int>(states,0));
    initial_frame(result,observation[0]);
    for (int frame=1;frame<frames;++frame) forward_frame(result,predecessors,frame,observation[frame]);
    backward(result,predecessors,states,frames);
    change_and_likelihood(result,states,frames);
    return result;
}
}
