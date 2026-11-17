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

#include "CQKernel.h"

#include "dsp/MathUtilities.h"
#include "dsp/FFT.h"
#include "dsp/Window.h"

#include <cmath>
#include <cassert>
#include <vector>
#include <iostream>
#include <algorithm>

#include <cmath>

namespace mir_silvet_ports::cq {

using std::vector;
using std::complex;
using std::cerr;
using std::endl;

typedef std::complex<double> C;

//#define DEBUG_CQ_KERNEL 1

CQKernel::CQKernel(CQParameters params) :
    m_inparams(params),
    m_valid(false),
    m_fft(0)
{
    m_p.sampleRate = params.sampleRate;
    m_p.maxFrequency = params.maxFrequency;
    m_p.binsPerOctave = params.binsPerOctave;
    m_valid = generateKernel();
}

CQKernel::~CQKernel()
{
    delete m_fft;
}

namespace {
WindowType kernel_window_type(CQParameters::WindowType type) {
    switch(type) {
    case CQParameters::SqrtBlackmanHarris:case CQParameters::BlackmanHarris:return BlackmanHarrisWindow;
    case CQParameters::SqrtBlackman:case CQParameters::Blackman:return BlackmanWindow;
    case CQParameters::SqrtHann:case CQParameters::Hann:return HanningWindow;
    }
    return BlackmanHarrisWindow;
}
void normalize_kernel_window(vector<double>& window,int len,CQParameters::WindowType type) {
    switch(type) {
    case CQParameters::SqrtBlackmanHarris:case CQParameters::SqrtBlackman:case CQParameters::SqrtHann:
        for (double& value:window) value=sqrt(value)/len;
        break;
    case CQParameters::BlackmanHarris:case CQParameters::Blackman:case CQParameters::Hann:
        for (double& value:window) value=value/len;
        break;
    }
}
}

vector<double> CQKernel::makeWindow(int len) const {
    Window<double> source(kernel_window_type(m_inparams.window),len-1);
    auto result=source.getWindowData();result.push_back(result[0]);
    normalize_kernel_window(result,len,m_inparams.window);
    return result;
}

bool CQKernel::generateKernel() {
    if (!configure_geometry()) return false;
    m_fft=new FFT(m_p.fftSize,m_inparams.fourier);
    for (int k=1;k<=m_p.binsPerOctave;++k) append_bin_atoms(k);
    assert(int(m_kernel.data.size())==m_p.binsPerOctave*m_p.atomsPerFrame);
    assert(int(m_kernel.data[0].size())==m_p.fftSize);
    finaliseKernel();return true;
}

static bool ccomparator(const C &c1, const C &c2)
{
    return abs(c1) < abs(c2);
}

static int maxidx(const vector<C> &v)
{
    return std::max_element(v.begin(), v.end(), ccomparator) - v.begin();
}

void CQKernel::clear_geometry() {
    m_p.atomSpacing=0;m_p.firstCentre=0;m_p.fftSize=0;
    m_p.atomsPerFrame=0;m_p.lastCentre=0;m_p.fftHop=0;
}
void CQKernel::configure_fft_geometry(double minNK,double maxNK) {
    m_p.atomSpacing=int(minNK*m_inparams.atomHopFactor+0.5);
    m_p.firstCentre=m_p.atomSpacing*ceil(ceil(maxNK/2.0)/m_p.atomSpacing);
    m_p.fftSize=MathUtilities::nextPowerOfTwo(m_p.firstCentre+ceil(maxNK/2.0));
    m_p.atomsPerFrame=floor(1.0+(m_p.fftSize-ceil(maxNK/2.0)-m_p.firstCentre)/m_p.atomSpacing);
    m_p.lastCentre=m_p.firstCentre+(m_p.atomsPerFrame-1)*m_p.atomSpacing;
    m_p.fftHop=(m_p.lastCentre+m_p.atomSpacing)-m_p.firstCentre;
}
bool CQKernel::configure_geometry() {
    double bpo=m_p.binsPerOctave;
    m_p.minFrequency=(m_p.maxFrequency/2)*pow(2,1.0/bpo);
    m_p.Q=m_inparams.q/(pow(2,1.0/bpo)-1.0);
    double maxNK=int(m_p.Q*m_p.sampleRate/m_p.minFrequency+0.5);
    double minNK=int(m_p.Q*m_p.sampleRate/(m_p.minFrequency*pow(2,(bpo-1.0)/bpo))+0.5);
    if (minNK==0 || maxNK==0) {clear_geometry();return false;}
    configure_fft_geometry(minNK,maxNK);return true;
}
vector<C> CQKernel::threshold_atom(const vector<double>& real,const vector<double>& imag) const {
    vector<C> row;
    for (int j=0;j<m_p.fftSize;++j) {
        if (sqrt(real[j]*real[j]+imag[j]*imag[j])<m_inparams.threshold) row.push_back(C(0,0));
        else row.push_back(C(real[j]/m_p.fftSize,imag[j]/m_p.fftSize));
    }
    return row;
}
void CQKernel::append_atom(const vector<double>& real,const vector<double>& imag,int shift) {
    vector<double> rin(m_p.fftSize,0.0),iin(m_p.fftSize,0.0);
    for (int j=0;j<int(real.size());++j) {rin[j+shift]=real[j];iin[j+shift]=imag[j];}
    vector<double> rout(m_p.fftSize,0.0),iout(m_p.fftSize,0.0);
    m_fft->process(false,rin.data(),iin.data(),rout.data(),iout.data());
    m_kernel.origin.push_back(0);m_kernel.data.push_back(threshold_atom(rout,iout));
}
void CQKernel::append_bin_atoms(int k) {
    double bpo=m_p.binsPerOctave;
    int nk=int(m_p.Q*m_p.sampleRate/(m_p.minFrequency*pow(2,((k-1.0)/bpo)))+0.5);
    auto win=makeWindow(nk);
    double fk=m_p.minFrequency*pow(2,((k-1.0)/bpo));
    vector<double> real,imag;
    for (int i=0;i<nk;++i) {
        double arg=(2.0*M_PI*fk*i)/m_p.sampleRate;
        real.push_back(win[i]*cos(arg));imag.push_back(win[i]*sin(arg));
    }
    int offset=m_p.firstCentre-int(ceil(nk/2.0));
    for (int i=0;i<m_p.atomsPerFrame;++i) append_atom(real,imag,offset+i*m_p.atomSpacing);
}
namespace {
C gram_cell(const vector<vector<C>>& subset,int i,int j) {
    C value(0,0);
    for (int k=0;k<int(subset.size());++k) value+=subset[k][i]*conj(subset[k][j]);
    return value;
}
vector<vector<C>> gram_matrix(const vector<vector<C>>& subset) {
    int columns=int(subset[0].size());
    vector<vector<C>> square(columns);
    for (const auto& row:subset) assert(int(row.size())==columns);
    for (int j=0;j<columns;++j)
        for (int i=0;i<columns;++i) square[i].push_back(gram_cell(subset,i,j));
    return square;
}
vector<double> diagonal_weights(const vector<vector<C>>& square,double q) {
    vector<double> weights;
    int ncols=int(square.size());
    for (int i=int(1.0/q+0.5);i<ncols-int(1.0/q+0.5)-2;++i) weights.push_back(abs(square[i][i]));
    return weights;
}
int last_nonzero(const vector<C>& row) {
    for (int j=int(row.size())-1;j>=0;--j) if (abs(row[j])!=0.0) return j;
    return 0;
}
vector<C> weighted_sparse_row(const vector<C>& row,double weight,int& origin) {
    vector<C> result;
    int end=last_nonzero(row);bool have=false;
    for (int j=0;j<=end;++j) {
        if (have || abs(row[j])!=0.0) {
            if (!have) origin=j;
            have=true;result.push_back(conj(row[j])*weight);
        }
    }
    return result;
}
}
vector<vector<C>> CQKernel::kernel_subset() const {
    int first=maxidx(m_kernel.data[0]);
    int last=maxidx(m_kernel.data[m_kernel.data.size()-1]);
    vector<vector<C>> subset(m_kernel.data.size());
    for (int j=first;j<=last;++j)
        for (int i=0;i<int(m_kernel.data.size());++i) subset[i].push_back(m_kernel.data[i][j]);
    return subset;
}
double CQKernel::normalisation_weight() const {
    auto square=gram_matrix(kernel_subset());
    auto weights=diagonal_weights(square,m_inparams.q);
    double weight=double(m_p.fftHop)/m_p.fftSize;
    if (!weights.empty()) weight/=MathUtilities::mean(weights.data(),weights.size());
    return sqrt(weight);
}

void CQKernel::finaliseKernel() {
    double weight=normalisation_weight();
    KernelMatrix sparse;
    for (const auto& row:m_kernel.data) {
        int origin=0;
        auto data=weighted_sparse_row(row,weight,origin);
        sparse.origin.push_back(origin);sparse.data.push_back(data);
    }
    m_kernel=sparse;
}

vector<C>
CQKernel::processForward(const vector<C> &cv)
{
    // straightforward matrix multiply (taking into account m_kernel's
    // slightly-sparse representation)

    if (m_kernel.data.empty()) return vector<C>();

    int nrows = m_p.binsPerOctave * m_p.atomsPerFrame;

    vector<C> rv(nrows, C());

    for (int i = 0; i < nrows; ++i) {
        int len = m_kernel.data[i].size();
        for (int j = 0; j < len; ++j) {
            rv[i] += cv[j + m_kernel.origin[i]] * m_kernel.data[i][j];
        }
    }

    return rv;
}

vector<C>
CQKernel::processInverse(const vector<C> &cv)
{
    // matrix multiply by conjugate transpose of m_kernel. This is
    // actually the original kernel as calculated, we just stored the
    // conjugate-transpose of the kernel because we expect to be doing
    // more forward transforms than inverse ones.

    if (m_kernel.data.empty()) return vector<C>();

    int ncols = m_p.binsPerOctave * m_p.atomsPerFrame;
    int nrows = m_p.fftSize;

    vector<C> rv(nrows, C());

    for (int j = 0; j < ncols; ++j) {
        int i0 = m_kernel.origin[j];
        int i1 = i0 + m_kernel.data[j].size();
        for (int i = i0; i < i1; ++i) {
            rv[i] += cv[j] * conj(m_kernel.data[j][i - i0]);
        }
    }

    return rv;
}



} // namespace mir_silvet_ports::cq
