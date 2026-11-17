/* dywapitchtrack.c
 
 Dynamic Wavelet Algorithm Pitch Tracking library
 Released under the MIT open source licence
  
 Copyright (c) 2010 Antoine Schmitt
 
 Permission is hereby granted, free of charge, to any person obtaining a copy
 of this software and associated documentation files (the "Software"), to deal
 in the Software without restriction, including without limitation the rights
 to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
 copies of the Software, and to permit persons to whom the Software is
 furnished to do so, subject to the following conditions:
 
 The above copyright notice and this permission notice shall be included in
 all copies or substantial portions of the Software.
 
 THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
 AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
 LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
 OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
 THE SOFTWARE.
*/

#include <mir_classical_ports/libxtract/wavelet.h>
#include <mir_classical_ports/libxtract/wavelet_workspace.h>
#include <vector>
#include <algorithm>
#include <math.h>
#include <stdlib.h>
#include <string.h> // for memset


namespace mir_classical_ports::libxtract {
//**********************
//       Utils
//**********************



// returns 1 if power of 2
int _power2p(int value) {
	if (value == 0) return 1;
	if (value == 2) return 1;
	if (value & 0x1) return 0;
	return (_power2p(value >> 1));
}

// count number of bits
int _bitcount(int value) {
	if (value == 0) return 0;
	if (value == 1) return 1;
	if (value == 2) return 2;
	return _bitcount(value >> 1) + 1;
}

// closest power of 2 above or equal
int _ceil_power2(int value) {
	if (_power2p(value)) return value;
	
	if (value == 1) return 2;
	int j, i = _bitcount(value);
	int res = 1;
	for (j = 0; j < i; j++) res <<= 1;
	return res;
}

// closest power of 2 below or equal
int _floor_power2(int value) {
	if (_power2p(value)) return value;
	return _ceil_power2(value)/2;
}

// abs value
int _iabs(int x) {
	if (x >= 0) return x;
	return -x;
}

// 2 power
int _2power(int i) {
	int res = 1, j;
	for (j = 0; j < i; j++) res <<= 1;
	return res;
}

//******************************
// the Wavelet algorithm itself
//******************************

int dywapitch_neededsamplecount(int minFreq) {
	int nbSam = 3*44100/minFreq; // 1017. for 130 Hz
	nbSam = _ceil_power2(nbSam); // 1024
	return nbSam;
}

typedef struct _minmax {
	int index;
	struct _minmax *next;
} minmax;

namespace {
struct WaveletExtrema {
    int minima_count=0,maxima_count=0,last_minimum=-1000000,last_maximum=-1000000;
    int find_minimum=0,find_maximum=0;double previous_difference=-1000.;
    void minimum(double sample,double difference,int i,int delta,double threshold,int* minima) noexcept {
        if(find_minimum && previous_difference<0 && difference>=0 && fabs(sample)>=threshold && i>last_minimum+delta){
            minima[minima_count++]=i;last_minimum=i;find_minimum=0;
        }
    }
    void maximum(double sample,double difference,int i,int delta,double threshold,int* maxima) noexcept {
        if(find_maximum && previous_difference>0 && difference<=0 && fabs(sample)>=threshold && i>last_maximum+delta){
            maxima[maxima_count++]=i;last_maximum=i;find_maximum=0;
        }
    }
    void advance(double sample,double previous,int i,int delta,double threshold,int* minima,int* maxima) noexcept {
        if(previous<=0 && sample>0)find_maximum=1;if(previous>=0 && sample<0)find_minimum=1;
        double difference=sample-previous;
        if(previous_difference>-1000.){minimum(sample,difference,i,delta,threshold,minima);maximum(sample,difference,i,delta,threshold,maxima);}
        previous_difference=difference;
    }
};
struct DistanceChoice {
    int distance=-1,value=-1;
    void consider(int i,int sum) noexcept {
        if(sum==value){if(i==2*distance)distance=i;}else if(sum>value){value=sum;distance=i;}
    }
};
class WaveletAnalysis {
public:
    WaveletAnalysis(const double* input,int start,int count,WaveletWorkspace& workspace):sample_count(_floor_power2(count)),current_count(sample_count),
        samples(workspace.samples),distances(workspace.distances),minima(workspace.minima),maxima(workspace.maxima){workspace.prepare(sample_count);std::copy_n(input+start,sample_count,samples.data());amplitude_threshold();}
    double run() noexcept {
        double previous_mode=-1.;
        for(int level=0;level<6;++level){
            auto mode=analyse_level(level);if(!mode.valid)return 0.;double average=mode.average;int delta=mode.delta;
            if(previous_mode>-1. && fabs(average*2-previous_mode)<=2*delta)return 44100./(_2power(level-1)*previous_mode);
            previous_mode=average;if(level==5)return 0.;downsample();
        }
        return 0.;
    }
private:
    struct LevelMode {bool valid;int delta;double average;};
    LevelMode analyse_level(int level) noexcept {
        int delta=44100./(_2power(level)*3000.);if(current_count<2)return {false,delta,0.};
        auto extrema=scan_extrema(delta);if(extrema.minima_count==0 && extrema.maxima_count==0)return {false,delta,0.};
        histogram(extrema);return {true,delta,average_distance(best_distance(delta),delta)};
    }
    void amplitude_threshold() noexcept {
        double maximum=0.,minimum=0.;
        for(double sample:samples){dc=dc+sample;if(sample>maximum)maximum=sample;if(sample<minimum)minimum=sample;}
        dc=dc/sample_count;maximum=maximum-dc;minimum=minimum-dc;
        double amplitude=maximum>-minimum?maximum:-minimum;threshold=amplitude*.75;
    }
    WaveletExtrema scan_extrema(int delta) noexcept {
        WaveletExtrema state;
        for(int i=2;i<current_count;++i)state.advance(samples[i]-dc,samples[i-1]-dc,i,delta,threshold,minima.data(),maxima.data());
        return state;
    }
    void add_distances(const std::vector<int>& extrema,int count) noexcept {
        for(int i=0;i<count;++i)for(int j=1;j<3;++j)if(i+j<count){int d=_iabs(extrema[i]-extrema[i+j]);distances[d]=distances[d]+1;}
    }
    void histogram(WaveletExtrema extrema) noexcept {
        std::fill(distances.begin(),distances.end(),0);add_distances(minima,extrema.minima_count);add_distances(maxima,extrema.maxima_count);
    }
    int summed_distance(int i,int delta) const noexcept {
        int sum=0;for(int j=-delta;j<=delta;++j)if(i+j>=0 && i+j<current_count)sum+=distances[i+j];return sum;
    }
    int best_distance(int delta) const noexcept {
        DistanceChoice best;for(int i=0;i<current_count;++i)best.consider(i,summed_distance(i,delta));return best.distance;
    }
    double average_distance(int best,int delta) const noexcept {
        double average=0.,count=0.;
        for(int j=-delta;j<=delta;++j){
            if(best+j>=0 && best+j<sample_count){int n=distances[best+j];if(n>0){count+=n;average+=double(best+j)*n;}}
        }
        average/=count;return average;
    }
    void downsample() noexcept {for(int i=0;i<current_count/2;++i)samples[i]=(samples[2*i]+samples[2*i+1])/2.;current_count/=2;}
    int sample_count,current_count;std::vector<double>& samples;std::vector<int>& distances;std::vector<int>& minima;std::vector<int>& maxima;
    double dc=0.,threshold=0.;
};
class DynamicPitch {
public:
    explicit DynamicPitch(dywapitchtracker& tracker):state(tracker){}
    double process(double pitch) noexcept {
        if(pitch==0.)pitch=-1.;double estimated=-1.;
        if(pitch!=-1.)estimated=voiced(pitch);else if(state._prevPitch!=-1.)estimated=unvoiced();
        pitch=state._pitchConfidence>=1?estimated:-1.;if(pitch==-1.)pitch=0.;return pitch;
    }
private:
    double accept(double pitch) noexcept {state._prevPitch=pitch;state._pitchConfidence=1;return pitch;}
    double previous() noexcept {double pitch=state._prevPitch;state._pitchConfidence=std::max(0,state._pitchConfidence-1);return pitch;}
    bool similar(double pitch) const noexcept {return fabs(state._prevPitch-pitch)/pitch<double(.2f);}
    double voiced(double pitch) noexcept {
        if(state._prevPitch==-1.)return accept(pitch);
        if(similar(pitch)){state._prevPitch=pitch;state._pitchConfidence=std::min(5,state._pitchConfidence+1);return pitch;}
        if(state._pitchConfidence>=3 && similar(2.*pitch)){state._prevPitch=2.*pitch;return state._prevPitch;}
        if(state._pitchConfidence>=3 && similar(.5*pitch)){state._prevPitch=.5*pitch;return state._prevPitch;}
        return state._pitchConfidence>=1?previous():accept(pitch);
    }
    double unvoiced() noexcept {
        if(state._pitchConfidence>=1)return previous();
        state._prevPitch=-1.;state._pitchConfidence=0;return -1.;
    }
    dywapitchtracker& state;
};
}

double _dywapitch_computeWaveletPitch(const double* samples,int start,int count) {WaveletWorkspace workspace;return WaveletAnalysis(samples,start,count,workspace).run();}

// ***********************************
// the dynamic postprocess
// ***********************************

/***
It states: 
 - a pitch cannot change much all of a sudden (20%) (impossible humanly,
 so if such a situation happens, consider that it is a mistake and drop it. 
 - a pitch cannot double or be divided by 2 all of a sudden : it is an
 algorithm side-effect : divide it or double it by 2. 
 - a lonely voiced pitch cannot happen, nor can a sudden drop in the middle
 of a voiced segment. Smooth the plot. 
***/

double _dywapitch_dynamicprocess(dywapitchtracker* tracker,double pitch) {return DynamicPitch(*tracker).process(pitch);}
double dywapitch_computepitch_workspace(dywapitchtracker* tracker,const double* samples,int start,int count,WaveletWorkspace& workspace){return DynamicPitch(*tracker).process(WaveletAnalysis(samples,start,count,workspace).run());}


// ************************************
// the API main entry points
// ************************************

void dywapitch_inittracking(dywapitchtracker *pitchtracker) {
	pitchtracker->_prevPitch = -1.;
	pitchtracker->_pitchConfidence = -1;
}

double dywapitch_computepitch(dywapitchtracker *pitchtracker, const double * samples, int startsample, int samplecount) {
	double raw_pitch = _dywapitch_computeWaveletPitch(samples, startsample, samplecount);
	return _dywapitch_dynamicprocess(pitchtracker, raw_pitch);
}




}
