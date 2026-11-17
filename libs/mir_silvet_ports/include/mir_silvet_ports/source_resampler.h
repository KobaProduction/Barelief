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

// SPDX-License-Identifier: MIT
// Source adapter for the Constant-Q library resampler, QMUL 2013-2014.
#pragma once
#include <memory>
#include <vector>

namespace dsp_kernels {class ResamplerBackendFactory;}
namespace mir_silvet_ports::cq {
// Optional source Double profile; retain its factory while a prepared plan exists.
std::unique_ptr<const dsp_kernels::ResamplerBackendFactory> source_resampler_factory(double snr,double bandwidth);
class Resampler {
public:
    Resampler(int sourceRate,int targetRate);
    Resampler(int sourceRate,int targetRate,double snr,double bandwidth);
    ~Resampler();
    Resampler(const Resampler&)=delete;
    Resampler& operator=(const Resampler&)=delete;
    std::vector<double> process(const double* source,int count);
    int getLatency() const;
    static std::vector<double> resample(int sourceRate,int targetRate,const double* input,int count);
private:
    int process(const double* source,double* output,int count);
    struct State;
    std::unique_ptr<State> state_;
};
}
