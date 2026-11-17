// SPDX-License-Identifier: GPL-3.0-or-later
// aubio @ad5cf975aed08cc4562dd008cf9f83b12b82ffb8, Paul Brossier 2003-2015.
// C++ numerical component decomposition, Koba Production 2026.
#include "native_internal.h"
namespace mir_classical_ports::aubio::detail {
namespace {
class MedianPartition {
public:
    explicit MedianPartition(fvec_t* input):values(input->data),high(input->length-1),median(high/2){}
    float run() noexcept {
        for(;;){float result=0.;if(small(result))return result;prepare_pivot();partition();}
    }
private:
    bool small(float& result) noexcept {
        if(high<=low){result=values[median];return true;}
        if(high==low+1){if(values[low]>values[high])std::swap(values[low],values[high]);result=values[median];return true;}
        return false;
    }
    void prepare_pivot() noexcept {
        unsigned middle=(low+high)/2;
        if(values[middle]>values[high])std::swap(values[middle],values[high]);
        if(values[low]>values[high])std::swap(values[low],values[high]);
        if(values[middle]>values[low])std::swap(values[middle],values[low]);
        std::swap(values[middle],values[low+1]);
    }
    void partition() noexcept {
        unsigned left=low+1,right=high;
        for(;;){
            do ++left;while(values[low]>values[left]);
            do --right;while(values[right]>values[low]);
            if(right<left)break;std::swap(values[left],values[right]);
        }
        std::swap(values[low],values[right]);if(right<=median)low=left;if(right>=median)high=right-1;
    }
    float* values;unsigned low=0,high,median;
};
}
smpl_t fvec_median(fvec_t* input) {return MedianPartition(input).run();}

}
