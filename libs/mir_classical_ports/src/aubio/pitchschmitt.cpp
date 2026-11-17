// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_owners.h"
namespace mir_classical_ports::aubio::detail {
/*
  Copyright (C) 2004, 2005  Mario Lang <mlang@delysid.org>
  Copyright (C) 2003-2009 Paul Brossier <piem@aubio.org>

  This file is part of aubio.

  aubio is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  aubio is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with aubio.  If not, see <http://www.gnu.org/licenses/>.

*/


smpl_t aubio_schmittS16LE (aubio_pitchschmitt_t * p, uint_t nframes,
    signed short int *indata);

struct _aubio_pitchschmitt_t
{
  uint_t blockSize;
  uint_t rate;
  SourceArray<signed short int> schmittBuffer;
  signed short int *schmittPointer;
  SourceArray<signed short int> buf;
};

aubio_pitchschmitt_t *
new_aubio_pitchschmitt (uint_t size)
{
  auto owner=std::make_unique<aubio_pitchschmitt_t>();
  aubio_pitchschmitt_t* p=owner.get();
  p->blockSize = size;
  p->schmittBuffer = AUBIO_ARRAY (signed short int, p->blockSize+1);
  p->buf = AUBIO_ARRAY (signed short int, p->blockSize+1);
  p->schmittPointer = p->schmittBuffer;
  return owner.release();
}

void
aubio_pitchschmitt_do (aubio_pitchschmitt_t * p, const fvec_t * input,
    fvec_t * output)
{
  uint_t j;
  for (j = 0; j < input->length; j++) {
    p->buf[j] = input->data[j] * 32768.;
  }
  output->data[0] = aubio_schmittS16LE (p, input->length, p->buf);
}

namespace {
class SchmittBlock {
public:
    SchmittBlock(const signed short* samples,uint_t size):samples(samples),size(size){thresholds();}
    smpl_t period() noexcept {
        uint_t j=start();sint_t startpoint=j,endpoint=startpoint+1,count=0,triggered=0;
        for(;j<size;++j){
            if(!triggered)triggered=samples[j]>=upper;
            else if(samples[j]>=lower && samples[j+1]<lower){endpoint=j;++count;triggered=0;}
        }
        return endpoint>startpoint && count>0?smpl_t(endpoint-startpoint)/count:0.f;
    }
private:
    void thresholds() noexcept {
        sint_t a1=0,a2=0;smpl_t trigger=.6;
        for(uint_t j=0;j<size;++j){if(samples[j]>0 && a1<samples[j])a1=samples[j];if(samples[j]<0 && a2<-samples[j])a2=-samples[j];}
        upper=sint_t(a1*trigger+.5);lower=-sint_t(a2*trigger+.5);
    }
    uint_t start() const noexcept {
        uint_t j=1;for(;j<size && samples[j]<=upper;++j);
        for(;j<size-1 && !(samples[j]>=lower && samples[j+1]<lower);++j);return j;
    }
    const signed short* samples;uint_t size;sint_t upper=0,lower=0;
};
}
smpl_t aubio_schmittS16LE(aubio_pitchschmitt_t* p,uint_t nframes,signed short* input) {
    signed short* buffer=p->schmittBuffer;auto* pointer=p->schmittPointer;smpl_t period=0.;
    for(uint_t i=0;i<nframes;++i){
        *pointer++=input[i];
        if(pointer-buffer>=sint_t(p->blockSize)){pointer=buffer;period=SchmittBlock(buffer,p->blockSize).period();}
    }
    p->schmittBuffer=buffer;p->schmittPointer=pointer;return period;
}


void del_aubio_pitchschmitt(aubio_pitchschmitt_t* p) {delete p;}

namespace {
bool compatible_schmitt(const aubio_pitchschmitt_t* a,const aubio_pitchschmitt_t* b) noexcept {return a->schmittBuffer.compatible(b->schmittBuffer) && a->buf.compatible(b->buf);}
void controls_schmitt(aubio_pitchschmitt_t* a,const aubio_pitchschmitt_t* b) noexcept {a->blockSize=b->blockSize;a->rate=b->rate;}
void buffers_schmitt(aubio_pitchschmitt_t* a,const aubio_pitchschmitt_t* b) noexcept {a->schmittBuffer.copy_from(b->schmittBuffer);a->buf.copy_from(b->buf);}
}
aubio_pitchschmitt_t* clone_aubio_pitchschmitt_t(const aubio_pitchschmitt_t* source) {
    auto copy=std::make_unique<aubio_pitchschmitt_t>(*source);copy->schmittPointer=static_cast<signed short*>(copy->schmittBuffer)+(source->schmittPointer-static_cast<signed short*>(source->schmittBuffer));return copy.release();
}
bool copy_aubio_pitchschmitt_t(aubio_pitchschmitt_t* a,const aubio_pitchschmitt_t* b) noexcept {
    if(!compatible_schmitt(a,b))return false;controls_schmitt(a,b);buffers_schmitt(a,b);
    a->schmittPointer=static_cast<signed short*>(a->schmittBuffer)+(b->schmittPointer-static_cast<signed short*>(b->schmittBuffer));return true;
}
std::size_t bytes_aubio_pitchschmitt_t(const aubio_pitchschmitt_t* p) noexcept {std::size_t result=sizeof(*p)+p->schmittBuffer.bytes()+p->buf.bytes();return result;}
std::size_t required_aubio_pitchschmitt_t(uint_t n) noexcept {return sizeof(aubio_pitchschmitt_t)+2*(n+1)*sizeof(signed short);}

void reconstruct_aubio_pitchschmitt_t(aubio_pitchschmitt_t* p) noexcept {std::fill_n(static_cast<signed short*>(p->buf),p->blockSize+1,0);std::fill_n(static_cast<signed short*>(p->schmittBuffer),p->blockSize+1,0);p->schmittPointer=p->schmittBuffer;}

}
