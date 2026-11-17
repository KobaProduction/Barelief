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

#include "CQSpectrogram.h"

#include <iostream>
#include <stdexcept>

namespace mir_silvet_ports::cq {

using std::cerr;
using std::endl;

//#define DEBUG_CQSPECTROGRAM 1

CQSpectrogram::CQSpectrogram(CQParameters params,
                             Interpolation interpolation) :
    m_cq(params),
    m_interpolation(interpolation)
{
}

CQSpectrogram::~CQSpectrogram()
{
}

CQSpectrogram::RealBlock
CQSpectrogram::process(const RealSequence &td)
{
    return postProcess(m_cq.process(td), false);
}

CQSpectrogram::RealBlock
CQSpectrogram::getRemainingOutput()
{
    return postProcess(m_cq.getRemainingOutput(), true);
}

namespace {
using DenseGrid=CQBase::RealBlock;
using DenseColumn=CQBase::RealColumn;
DenseGrid magnitudes(const CQBase::ComplexBlock& input) {
    DenseGrid result;
    for (const auto& source:input) {
        DenseColumn column(source.size(),0);
        for (int j=0;j<int(source.size());++j) column[j]=abs(source[j]);
        result.push_back(column);
    }
    return result;
}
void pad_columns(DenseGrid& grid,int height) {
    for (auto& column:grid) for (int j=int(column.size());j<height;++j) column.push_back(0);
}
DenseColumn held_column(DenseColumn column,const DenseColumn& previous,int height) {
    int present=int(column.size()),prev=int(previous.size());
    for (int j=present;j<height;++j) column.push_back(j<prev?previous[j]:0.0);
    return column;
}
std::pair<int,int> full_height_positions(const DenseGrid& grid,int height) {
    int first=-1,second=-1;
    for (int i=0;i<int(grid.size());++i) {
        if (int(grid[i].size())!=height) continue;
        if (first==-1) first=i;
        else if (second==-1) {second=i;break;}
    }
    return {first,second};
}
void validate_interpolation(const DenseGrid& grid,int first,int last) {
    if (first>=last) throw std::logic_error("x0 >= x1");
    if (last>=int(grid.size())) throw std::logic_error("x1 >= g.size()");
    if (grid[first].size()!=grid[last].size()) throw std::logic_error("x0 and x1 are not the same height");
}
int row_spacing(const DenseGrid& grid,int first,int width,int y,int height) {
    for (int i=1;i<width;++i) {
        int present=int(grid[first+i].size());
        if (present>height) throw std::logic_error("First column not full-height");
        if (present>y) return i;
    }
    return width;
}
void interpolate_row(const DenseGrid& grid,DenseGrid& output,int first,int width,int y,int height) {
    int spacing=row_spacing(grid,first,width,y,height);
    if (spacing<2) return;
    for (int i=0;i+spacing<=width;i+=spacing) {
        for (int j=1;j<spacing;++j) {
            double proportion=double(j)/double(spacing);
            double value=grid[first+i][y]*(1.0-proportion)+grid[first+i+spacing][y]*proportion;
            output[i+j].push_back(value);
        }
    }
}
}

CQSpectrogram::RealBlock CQSpectrogram::postProcess(const ComplexBlock& cq,bool insist) {
    auto spectrum=magnitudes(cq);
    if (m_interpolation==InterpolateZeros) {pad_columns(spectrum,getTotalBins());return spectrum;}
    for (const auto& column:spectrum) m_buffer.push_back(column);
    return m_interpolation==InterpolateHold?fetchHold(insist):fetchLinear(insist);
}

CQSpectrogram::RealBlock CQSpectrogram::fetchHold(bool) {
    RealBlock output;
    for (const auto& source:m_buffer) {
        auto column=held_column(source,m_prevColumn,getTotalBins());
        m_prevColumn=column;output.push_back(column);
    }
    m_buffer.clear();return output;
}

CQSpectrogram::RealBlock CQSpectrogram::fetch_linear_prefix(int count,bool interpolate,bool insist) {
    auto output=interpolate?linearInterpolated(m_buffer,0,count):RealBlock(m_buffer.begin(),m_buffer.begin()+count);
    m_buffer=RealBlock(m_buffer.begin()+count,m_buffer.end());
    auto more=fetchLinear(insist);output.insert(output.end(),more.begin(),more.end());return output;
}

CQSpectrogram::RealBlock CQSpectrogram::fetchLinear(bool insist) {
    if (m_buffer.empty()) return {};
    auto [first,second]=full_height_positions(m_buffer,getTotalBins());
    if (first<0 || (first==0 && second<0)) return insist?fetchHold(true):RealBlock{};
    if (first>0) return fetch_linear_prefix(first,false,insist);
    return fetch_linear_prefix(second,true,insist);
}

CQSpectrogram::RealBlock CQSpectrogram::linearInterpolated(const RealBlock& grid,int first,int last) {
    validate_interpolation(grid,first,last);
    int height=int(grid[first].size()),width=last-first;
    RealBlock output(grid.begin()+first,grid.begin()+last);
    for (int y=0;y<height;++y) interpolate_row(grid,output,first,width,y,height);
    return output;
}


	

} // namespace mir_silvet_ports::cq
