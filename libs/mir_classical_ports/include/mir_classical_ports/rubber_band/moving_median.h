// SPDX-License-Identifier: GPL-2.0-or-later
// Rubber Band e4296ac8, Copyright 2007-2024 Particular Programs Ltd.
// C++ value-owned decomposition Copyright 2026 Koba Production.
#pragma once
#include <dsp_kernels/order_statistics.h>
#include <algorithm>
#include <span>
#include <vector>
#include <cstddef>
namespace mir_classical_ports::rubber_band {
// Lower median and warm-up population match source MovingMedian. NaN is zero.
template<class T> class MovingMedian {
public:
    explicit MovingMedian(int length):ring_(length),sorted_(length) {}
    void reset() noexcept {fill_=head_=0;std::fill(sorted_.begin(),sorted_.end(),T{});}
    int size() const noexcept {return int(ring_.size());}
    void push(T value) {
        if(value!=value)value=T{};
        if(fill_==size())drop();
        auto first=sorted_.begin();auto at=std::lower_bound(first,first+fill_,value);
        std::move_backward(at,first+fill_,first+fill_+1);*at=value;
        ring_[(head_+fill_)%ring_.size()]=value;++fill_;
    }
    void drop() noexcept {
        if(fill_==0)return;
        T old=ring_[head_];head_=(head_+1)%ring_.size();
        auto at=std::lower_bound(sorted_.begin(),sorted_.begin()+fill_,old);
        std::move(at+1,sorted_.begin()+fill_,at);--fill_;
    }
    T get() const noexcept {return sorted_[dsp_kernels::lower_median_index(std::size_t(fill_))];}
    void filter(std::span<T> values) {
        reset();int i=-(size()/2),j=0;
        while(i!=int(values.size())) {
            if(j<int(values.size()))push(values[j]);else if(j>=size())drop();
            if(i>=0)values[i]=get();++i;++j;
        }
    }
private:
    std::vector<T> ring_,sorted_;
    int fill_=0;
    std::size_t head_=0;
};
}
