/* -*- c-basic-offset: 4 indent-tabs-mode: nil -*-  vi:set ts=8 sts=4 sw=4: */
/*
    Constant-Q library
    Copyright (c) 2013-2014 Queen Mary, University of London

    Permission is hereby granted, free of charge, to any person
    obtaining a copy of this software and associated documentation
    files (the "Software"), to deal in the Software without
    restriction, including without limitation the rights to use, copy,
    modify, merge, publish, distribute, sublicense, and/or sell copies
    of the Software, and to permit persons to whom the Software is
    furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be
    included in all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,
    EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF
    MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND
    NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY
    CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF
    CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION
    WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

    Except as contained in this notice, the names of the Centre for
    Digital Music; Queen Mary, University of London; and Chris Cannam
    shall not be used in advertising or otherwise to promote the sale,
    use or other dealings in this Software without prior written
    authorization.
*/

#include "ConstantQ.h"

#include "CQKernel.h"

#include "dsp/Resampler.h"
#include "dsp/MathUtilities.h"
#include "dsp/FFT.h"

#include <algorithm>
#include <iostream>
#include <stdexcept>

#include <cmath>

namespace mir_silvet_ports::cq {

using std::vector;
using std::cerr;
using std::endl;

//#define DEBUG_CQ 1

ConstantQ::ConstantQ(CQParameters params) :
    m_inparams(params),
    m_sampleRate(params.sampleRate),
    m_maxFrequency(params.maxFrequency),
    m_minFrequency(params.minFrequency),
    m_binsPerOctave(params.binsPerOctave),
    m_kernel(0),
    m_fft(0)
{
    if (m_minFrequency <= 0.0 || m_maxFrequency <= 0.0) {
        throw std::invalid_argument("Frequency extents must be positive");
    }

    initialise();
}

ConstantQ::~ConstantQ()
{
    delete m_fft;
    for (int i = 0; i < (int)m_decimators.size(); ++i) {
        delete m_decimators[i];
    }
    delete m_kernel;
}

double
ConstantQ::getMinFrequency() const
{
    return m_p.minFrequency / pow(2.0, m_octaves - 1);
}

double
ConstantQ::getBinFrequency(double bin) const
{
    // our bins are returned in high->low order
    bin = (getBinsPerOctave() * getOctaves()) - bin - 1;
    return getMinFrequency() * pow(2, (bin / getBinsPerOctave()));
}

Resampler* ConstantQ::make_decimator(int sourceRate,int factor) const {
    if (m_inparams.decimator==CQParameters::BetterDecimator) return new Resampler(sourceRate,sourceRate/factor,50,0.05);
    return new Resampler(sourceRate,sourceRate/factor,25,0.3);
}
vector<int> ConstantQ::initialize_decimators() {
    int sourceRate=pow(2,m_octaves);
    vector<int> latencies;latencies.push_back(0);m_decimators.push_back(0);
    for (int i=1;i<m_octaves;++i) {
        int factor=pow(2,i);auto* r=make_decimator(sourceRate,factor);
        latencies.push_back(r->getLatency()*factor);m_decimators.push_back(r);
    }
    return latencies;
}
vector<int> ConstantQ::alignment_drops() const {
    int emptyHops=m_p.firstCentre/m_p.atomSpacing;
    vector<int> drops;
    for (int i=0;i<m_octaves;++i) {
        int factor=pow(2,i);
        int dropHops=emptyHops*pow(2,m_octaves-i-1)-emptyHops;
        int drop=((dropHops*m_p.fftHop)*factor)/m_p.atomsPerFrame;
        drops.push_back(drop);
    }
    return drops;
}
namespace {
int maximum_latency_drop(const vector<int>& latencies,const vector<int>& drops) {
    int maximum=0;
    for (int i=0;i<int(latencies.size());++i) {
        int value=latencies[i]+drops[i];
        if (value>maximum) maximum=value;
    }
    return maximum;
}
}
int ConstantQ::total_latency(const vector<int>& latencies,const vector<int>& drops) const {
    int total=maximum_latency_drop(latencies,drops);
    int lat0=total-latencies[0]-drops[0];
    total=ceil(double(lat0/m_p.fftHop)*m_p.fftHop)+latencies[0]+drops[0];
    double finalOctLat=latencies[m_octaves-1],finalOctFact=pow(2,m_octaves-1);
    return int(finalOctLat+finalOctFact*ceil((total-finalOctLat)/finalOctFact)+.5);
}
void ConstantQ::initialize_buffers(const vector<int>& latencies,const vector<int>& drops,int total) {
    for (int i=0;i<m_octaves;++i) {
        double factor=pow(2,i);
        double octaveLatency=double(total-latencies[i]-drops[i]+m_bigBlockSize)/factor;
        m_buffers.push_back(RealSequence(int(octaveLatency+0.5),0.0));
    }
}
void ConstantQ::push_input(const RealSequence& input) {
    m_buffers[0].insert(m_buffers[0].end(),input.begin(),input.end());
    for (int i=1;i<m_octaves;++i) {
        RealSequence dec=m_decimators[i]->process(input.data(),input.size());
        m_buffers[i].insert(m_buffers[i].end(),dec.begin(),dec.end());
    }
}
bool ConstantQ::enough_input() const {
    for (int i=0;i<m_octaves;++i) {
        int required=m_p.fftSize*pow(2,m_octaves-i-1);
        if (int(m_buffers[i].size())<required) return false;
    }
    return true;
}
void ConstantQ::assign_column(ComplexColumn& target,const ComplexColumn& source,int octave) const {
    while (int(target.size())<m_p.binsPerOctave*(octave+1)) target.push_back(Complex());
    for (int i=0;i<m_p.binsPerOctave;++i) target[m_p.binsPerOctave*octave+i]=source[m_p.binsPerOctave-i-1];
}
void ConstantQ::append_octave(ComplexBlock& output,int octave,int base,int totalColumns) {
    int blocks=pow(2,m_octaves-octave-1);
    for (int b=0;b<blocks;++b) {
        auto block=processOctaveBlock(octave);
        for (int j=0;j<m_p.atomsPerFrame;++j) {
            int target=base+(b*(totalColumns/blocks)+j*((totalColumns/blocks)/m_p.atomsPerFrame));
            assign_column(output[target],block[j],octave);
        }
    }
}
void ConstantQ::append_big_block(ComplexBlock& output) {
    int base=int(output.size());
    int totalColumns=pow(2,m_octaves-1)*m_p.atomsPerFrame;
    for (int i=0;i<totalColumns;++i) output.push_back(ComplexColumn());
    for (int octave=0;octave<m_octaves;++octave) append_octave(output,octave,base,totalColumns);
}
ConstantQ::ComplexSequence ConstantQ::frequency_block(int octave) {
    RealSequence real(m_p.fftSize,0.0),imag(m_p.fftSize,0.0);
    m_fft->forward(m_buffers[octave].data(),real.data(),imag.data());
    m_buffers[octave]=RealSequence(m_buffers[octave].begin()+m_p.fftHop,m_buffers[octave].end());
    ComplexSequence result(m_p.fftSize);
    for (int i=0;i<m_p.fftSize;++i) result[i]=Complex(real[i],imag[i]);
    return result;
}
ConstantQ::ComplexBlock ConstantQ::reshape_kernel_output(const ComplexSequence& row) const {
    ComplexBlock block;
    for (int j=0;j<m_p.atomsPerFrame;++j) {
        block.push_back(ComplexColumn());
        for (int i=0;i<m_p.binsPerOctave;++i) block[j].push_back(row[i*m_p.atomsPerFrame+j]);
    }
    return block;
}

void ConstantQ::initialise() {
    m_octaves=int(ceil(log(m_maxFrequency/m_minFrequency)/log(2)));
    if (m_octaves<1) {m_kernel=0;return;}
    m_kernel=new CQKernel(m_inparams);m_p=m_kernel->getProperties();
    if (!m_kernel->isValid()) return;
    auto latencies=initialize_decimators();
    m_bigBlockSize=m_p.fftSize*pow(2,m_octaves-1);
    auto drops=alignment_drops();int latency=total_latency(latencies,drops);
    m_outputLatency=latency+m_bigBlockSize-m_p.firstCentre*pow(2,m_octaves-1);
    initialize_buffers(latencies,drops,latency);
    m_fft=new FFTReal(m_p.fftSize,m_inparams.fourier);
}

ConstantQ::ComplexBlock ConstantQ::process(const RealSequence& input) {
    push_input(input);ComplexBlock output;
    while (enough_input()) append_big_block(output);
    return output;
}

ConstantQ::ComplexBlock
ConstantQ::getRemainingOutput()
{
    // Same as padding added at start, though rounded up
    int pad = ceil(double(m_outputLatency) / m_bigBlockSize) * m_bigBlockSize;
    RealSequence zeros(pad, 0.0);
    return process(zeros);
}

ConstantQ::ComplexBlock ConstantQ::processOctaveBlock(int octave) {
    auto spectrum=frequency_block(octave);
    auto row=m_kernel->processForward(spectrum);
    return reshape_kernel_output(row);
}



} // namespace mir_silvet_ports::cq
