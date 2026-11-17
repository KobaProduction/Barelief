// SPDX-License-Identifier: Zlib
// LibXtract scalar.c @92721a48382c7d46418ae284b618e8b52aed2e61, Copyright Jamie Bullock 2006.
// Local C++ component; arithmetic/status order retained.
#include "spectral_accumulators.h"
namespace mir_classical_ports::libxtract {
namespace {
bool hps_harmonic_count(double r) noexcept {return r>=XTRACT_HPS_HARMONICS_MIN && r<=XTRACT_HPS_HARMONICS_MAX && r==floor(r);}
class HpsAnalysis {
public:
    HpsAnalysis(const double* values,int n,int r):data(values),frequencies(values+n/2),m(n/2),harmonics(r){}
    int analyse(double* result) noexcept {
        if(!audible())return detail::zero_result(result,XTRACT_NO_RESULT);if(!grid())return detail::zero_result(result,XTRACT_ARGUMENT_ERROR);
        if(!has_candidates())return detail::zero_result(result,XTRACT_NO_RESULT);select_product_peak();if(!has_fundamental())return detail::zero_result(result,XTRACT_NO_RESULT);
        select_lower_octave();*result=frequency();interpolate(*result);return XTRACT_SUCCESS;
    }
    bool audible() const noexcept {for(int i=0;i<m;++i)if(data[i]>0.)return true;return false;}
    bool grid() noexcept {
        q=frequencies[1]-frequencies[0];if(q<=0.)return false;
        off=xtract_argv_int(floor(frequencies[0]/q+.5));if(off<0 || off>1)return false;
        first=off?0:1;count=(m+off)/harmonics-off;
        for(int i=2;i<m;++i)if(fabs(frequencies[i]-(frequencies[0]+i*q))>1.e-9*q)return false;
        return true;
    }
    bool has_candidates() const noexcept {return count-first>1;}
    void select_product_peak() noexcept {
        peak=first;double best=hps_score(data,first,off,harmonics);
        for(int i=first+1;i<count;++i){double score=hps_score(data,i,off,harmonics);if(score>best){best=score;peak=i;}}
    }
    bool has_fundamental() const noexcept {return !(data[peak]<=0.);}
    void select_lower_octave() noexcept {
        double largest=0.;int position=first;
        for(int i=first;i<m;++i)if(data[i]>largest && i!=peak){largest=data[i];position=i;}
        double ratio=data[position]/data[peak];
        if(position+off>(peak+off)*.4 && position+off<(peak+off)*.6 && ratio>.1)peak=position;
    }
    double frequency() const noexcept {return frequencies[peak];}
    void interpolate(double& result) const noexcept {
        if(peak<=first || peak+1>=m)return;
        double below=data[peak-1],above=data[peak+1];
        double delta=0.;if(data[peak]>=below && data[peak]>=above && offset(below,data[peak],above,delta))result+=delta*q;
    }
private:
    static bool offset(double below,double center,double above,double& delta) noexcept {
        below=log(below<XTRACT_LOG_LIMIT?XTRACT_LOG_LIMIT:below);
        above=log(above<XTRACT_LOG_LIMIT?XTRACT_LOG_LIMIT:above);double score=log(center);
        double denominator=below-2.*score+above;if(denominator==0.)return false;
        delta=.5*(below-above)/denominator;if(delta<-.5)delta=-.5;if(delta>.5)delta=.5;return true;
    }
    const double* data;const double* frequencies;
    int m,harmonics,off=0,first=0,count=0,peak=0;double q=0.;
};
}
int xtract_hps(const double* data,int N,const void* argv,double* result) {
    if(N<4 || (N&1))return detail::zero_result(result,XTRACT_ARGUMENT_ERROR);
    double r=argv?*static_cast<const double*>(argv):XTRACT_HPS_HARMONICS_DEF;
    if(!hps_harmonic_count(r))return detail::zero_result(result,XTRACT_ARGUMENT_ERROR);
    HpsAnalysis analysis(data,N,int(r));
    return analysis.analyse(result);
}

}
